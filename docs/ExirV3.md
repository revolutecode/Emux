# Exir v3.1 — Especificação Oficial da Representação Intermediária

A **Exir v3.1** (Emux Intermediate Representation versão 3.1) é a representação intermediária do compilador Emux.

Ela substituiu a Exir v2, eliminando instruções ad-hoc, serialização/parsing de
strings intermediárias e coerções de tipos implícitas. O formato em memória é a
fonte de verdade (guardado nos `.emo`); o sidecar `.exir` é apenas uma
representação textual de inspeção.

A Exir tem tipos próprios (`void`, `uN`, `iN`, `fN`, `qN.s`, `T*`) e não
conhece tipos nominais, arrays nem blocos `bN`/`BN`. Uma struct, array ou buffer
do frontend é uma **região de memória**: chega ao IR como um endereço
(`u8*`/`T*`) e os tamanhos vivem nos operandos das instruções (`memcpy`,
`memset`, `gep`), nos slots/globais e nas assinaturas ABI. Structs, arrays,
buffers e escalares largos em parâmetros/retornos viajam por ponteiro oculto
(*byval*/*sret*), pelo que a assinatura IR do callee usa `u8*` e retorno
`void` quando aplicável.

---

## 1. Princípios de Design

1. **Tipagem Estrita (Zero Coerções Ocultas)**:
   - Toda operação binária exige que ambos os operandos sejam estritamente do mesmo tipo (`Type(LHS) == Type(RHS)`).
   - Conversões de largura (`trunc`, `zext`, `sext`), representação (`bitcast`) ou de classe numérica (`conv`) são **sempre explícitas**.
   - Ponteiro e inteiro do mesmo tamanho reinterpretam-se como bits: `ptrtoint`/`inttoptr` não existem, usa-se `bitcast`.
2. **Grafo de Controle de Fluxo Fechado (CFG com Blocos Básicos)**:
   - Funções são compostas exclusivamente por **Blocos Básicos** (`BasicBlock`).
   - Um bloco básico é uma sequência linear de instruções que termina obrigatoriamente com **uma única instrução terminadora** (`br`, `cbr`, `switch`, `ret` ou `unreachable`).
   - Não há *fallthrough* acidental ou saltos para o meio de blocos.
3. **Estrutura de Dados Nativa em Memória**:
   - A IR vive como estruturas C++ com IDs numéricos (inteiros para temporários e ponteiros). O texto `.exir` é apenas uma ferramenta de depuração/inspeção visual.
4. **Rastreabilidade de Código-Fonte**:
   - Cada instrução reserva `SourceLine`/`SourceCol`, e o printer do sidecar mostra `; !dbg line N` quando o campo está preenchido.

---

## 2. Catálogo de Instruções

### 2.1 Memória e Ponteiros

Em Exir v3.1, **variáveis locais e globais são apenas endereços de memória**. Não existem instruções redundantes como `StoreVar` ou `Zero`.

#### `addr`
- **Sintaxe**:
  - `%dst = addr <T*> @simbolo` (para função ou global)
  - `%dst = addr <T*> %local_N` (para variável local no frame da stack)
- **O que faz**: Obtém o endereço base (ponteiro) de uma variável global, local de pilha ou função. Para funções, o símbolo resolvido vive em `Extra->Text` e o resultado é `void*` (ponteiro opaco); para globais o sidecar usa `@global_N`/`@external_N`.
- **Exemplo**:
  ```text
  %x_ptr = addr i32* @global_0
  %local_ptr = addr i32* %local_0
  %fn_ptr = addr void* @Main::println$b592
  ```

#### `alloca`
- **Sintaxe**: `%dst = alloca <T*> %bytes`
- **O que faz**: Aloca `%bytes` na pilha em tempo de execução e devolve o endereço (usado para VLA, ex.: `local a : T[n]`). Exige frame pointer; o otimizador pode promover `alloca` de tamanho constante para um slot estático ou eliminar `alloca` morto.
- **Exemplo**: `%buf = alloca u8* %n`

#### `gep`
- **Sintaxe**: `%dst = gep <T*> %base, %index, %elem_bytes`
- **O que faz**: Calcula o endereço base somado a um deslocamento escalado: `%base + %index * %elem_bytes`. O tipo impresso é o do ponteiro resultante (ex.: `i32*`, `void**`, `u8*`); o índice suporta valores negativos em complemento para dois e a escala é em bytes.
- **Por que usar**: Substitui adições e multiplicações cruas em aritmética de ponteiros (`p + i`, `p - i`, `p += i`, `p -= i`), indexação de buffers e ponteiros (`b[i]`, `p[i]`), e cálculo de endereços de campos de structs.
- **Exemplo**:
  ```text
  %elem_ptr = gep i32* %base_ptr, %idx, 4
  ```

#### `load`
- **Sintaxe**: `%dst = load [volatile] <T>, %ptr`
- **O que faz**: Lê um valor do tipo `<T>` contido no endereço `%ptr`. O qualificador textual `volatile` corresponde a `Extra->IsVolatile` e é reconhecido pelo printer, otimizador e backends; o lowering actual não o define: `[[volatile]]` marca antes o `LocalSlot::IsVolatile` (o otimizador protege esses slots contra forwarding, coalescing e eliminação).
- **Por que usar**: Acesso explícito de desreferenciação de ponteiro ou leitura de variáveis.
- **Exemplo**:
  ```text
  %val = load i32, %x_ptr
  ```

#### `store`
- **Sintaxe**: `store [volatile] <T> %val, %ptr`
- **O que faz**: Grava o valor `%val` (do tipo `<T>`) no endereço `%ptr`. Tal como em `load`, `Extra->IsVolatile` imprime o qualificador `volatile` e impede optimizações sobre a instrução; a semântica de `[[volatile]]` do frontend vive no slot local (`LocalSlot::IsVolatile`).
- **Por que usar**: Para modificar o conteúdo da memória, variáveis locais ou globais.
- **Exemplo**:
  ```text
  store i32 42, %x_ptr
  ```

#### `memcpy`
- **Sintaxe**: `memcpy %dst_ptr, %src_ptr, %bytes`
- **O que faz**: Copia `%bytes` contíguos da origem para o destino.
- **Por que usar**: Atribuições de regiões de memória (structs, arrays e buffers), inicialização de blocos grandes e passagem/retorno por valor.
- **Exemplo**:
  ```text
  memcpy %dest_ptr, %origem_ptr, 64
  ```

#### `memset`
- **Sintaxe**: `memset %dst_ptr, u8 %val, %bytes`
- **O que faz**: Preenche `%bytes` no destino com o byte `%val`.
- **Por que usar**: Inicialização de memória zerada e limpeza de buffers locais.
- **Exemplo**:
  ```text
  memset %slot_ptr, 0, 32
  ```

#### `memcmp`
- **Sintaxe**: `%dst = memcmp %ptr1, %ptr2, %bytes`
- **O que faz**: Compara lexicograficamente `%bytes` entre dois ponteiros de memória. Devolve um `i32` (`< 0`, `0`, ou `> 0`).
- **Por que usar**: Comparações de buffers, strings e fatias de memória de forma universal.
- **Exemplo**:
  ```text
  %cmp = memcmp %ptr_a, %ptr_b, 16
  ```

---

### 2.2 Operações Aritméticas e Lógicas

Todas as operações binárias exigem que ambos os operandos sejam **estritamente do mesmo tipo** `<T>`, e o valor resultante é também do tipo `<T>`.

| Instrução | Sintaxe | O que faz | Quando usar |
|---|---|---|---|
| **`add`**  | `%d = add <T> %a, %b`  | Soma com wrap | Adição aritmética |
| **`sub`**  | `%d = sub <T> %a, %b`  | Subtração | Diferença aritmética |
| **`mul`**  | `%d = mul <T> %a, %b`  | Multiplicação | Multiplicação inteira |
| **`udiv`** | `%d = udiv <T> %a, %b` | Divisão sem sinal | Operações em `u8`, `u16`, `u32`, `u64` |
| **`sdiv`** | `%d = sdiv <T> %a, %b` | Divisão com sinal | Operações em `i8`, `i16`, `i32`, `i64` |
| **`urem`** | `%d = urem <T> %a, %b` | Resto sem sinal (módulo) | Resto unsigned |
| **`srem`** | `%d = srem <T> %a, %b` | Resto com sinal | Resto signed |
| **`and`**  | `%d = and <T> %a, %b`  | Bitwise AND | Máscaras de bits |
| **`or`**   | `%d = or <T> %a, %b`   | Bitwise OR | Junção de flags |
| **`xor`**  | `%d = xor <T> %a, %b`  | Bitwise XOR | Inversão/combinação de bits |
| **`shl`**  | `%d = shl <T> %a, %shift` | Shift lógico à esquerda | Deslocamento de bits para esquerda |
| **`lshr`** | `%d = lshr <T> %a, %shift`| Shift lógico à direita (zero-fill)| Deslocamento unsigned |
| **`ashr`** | `%d = ashr <T> %a, %shift`| Shift aritmético à direita (sign-fill)| Deslocamento preservando sinal |
| **`neg`**  | `%d = neg <T> %a`      | Negação de complemento para dois | Operador `-x` |
| **`not`**  | `%d = not <T> %a`      | Inversão bitwise (`~x`) | Operador `~x` |

Operações sobre inteiros acima de 64 bits e sobre `float`/`fixed` usam rotinas
multi-limb/chamadas de runtime geradas pelo backend (`__emux_w*`, `__emux_f_*`,
`__emux_q_*`), preservando a tipagem estrita da IR.

---

### 2.3 Comparações Relacionais (`cmp`)

- **Sintaxe**: `%dst = cmp <predicado> <TRet> %a, %b` (o predicado faz parte do
  mnemónico impresso, ex.: `cmp ne u8 %t5, 10`).
- **Tipo de Retorno**: `<TRet>` é o tipo booleano do resultado; o lowering
  actual usa `u8` (com `0`/`1`) e o IR admite `u1`. Os operandos `%a`/`%b` têm
  o mesmo tipo entre si.
- **Predicados Suportados**:
  - `eq` (igual)
  - `ne` (diferente)
  - `ult` / `slt` (menor que: unsigned / signed)
  - `ule` / `sle` (menor ou igual: unsigned / signed)
  - `ugt` / `sgt` (maior que: unsigned / signed)
  - `uge` / `sge` (maior ou igual: unsigned / signed)
- **Exemplo**:
  ```text
  %cond = cmp slt i32 %count, 10
  ```

Comparações de agregados (buffers/arrays/structs) são lowered para `memcmp`
quando aplicável.

---

### 2.4 Conversões de Tipos (Casts Explícitos)

A forma textual abaixo é a do sidecar `.exir` que o compilador escreve ao lado do executável (debug/inspecção — não existe parser para esta sintaxe). Todas as conversões levam primeiro o tipo de destino e depois o tipo do operando: `%dst = <op> <T_destino> <T_origem> %val`.

Quatro primitivas preservam o padrão de bits; uma única (`conv`) altera o valor.

#### `trunc`
- **Sintaxe**: `%dst = trunc <T_destino> <T_origem> %val`
- **O que faz**: Descarta os bits mais significativos para reduzir a largura e normaliza a largura não alinhada a byte.
- **Exemplo**: `%d = trunc u32 u64 %v`

#### `zext`
- **Sintaxe**: `%dst = zext <T_destino> <T_origem> %val`
- **O que faz**: Estende com zeros para um tipo mais largo (zero extension).
- **Exemplo**: `%d = zext u32 u8 %v`

#### `sext`
- **Sintaxe**: `%dst = sext <T_destino> <T_origem> %val`
- **O que faz**: Estende propagando o bit de sinal para um tipo maior (sign extension).
- **Exemplo**: `%d = sext i32 i8 %v`

#### `bitcast`
- **Sintaxe**: `%dst = bitcast <T_destino> <T_origem> %val`
- **O que faz**: Reinterpreta os mesmos bits — é o que `reinterpret_cast` emite, mesmo entre classes numéricas de larguras iguais, e o que ligar endereços/inteiros usa (incluindo `u8*` de regiões de memória).
- **Exemplo**: `%d = bitcast u32 f32 %v`

#### `conv`
- **Sintaxe**: `%dst = conv <T_destino> <T_origem> %val`
- **O que faz**: Conversão numérica **com mudança de sentido**: entre `int`, `float` e `fixed`, ou dentro de um `float`/`fixed` quando a largura ou a escala mudam. É a única conversão que o backend não pode resolver como uma cópia de bits, e por isso precisa de rotina própria no runtime (`__emux_f_convert`, `__emux_f_to_int`, `__emux_q_rescale`, ...) nos alvos sem instrução nativa.
- **Exemplo**: `%i = conv i32 f32 %f`
- **Nota**: um literal já chega ao IR codificado no tipo do destino (`store f32 1092616192` é o `10` em IEEE-754 bin32), portanto `conv` só aparece quando o operando é um valor calculado.

---

### 2.5 Operações Atómicas e Sincronização

Emitidas pelo lowering de `atomic<T>` e da concorrência nativa (ver
[Concurrency.md](Concurrency.md)). A atomicidade é uma propriedade do acesso:
`atomic<T>` tem o tipo de armazenamento de `T`. Larguras suportadas: 1/2/4/8
bytes em x86_64; 1/2/4 directamente e 8 via `cmpxchg8b` em ciclo em x86.

#### `atomic_load`
- **Sintaxe**: `%dst = atomic_load <T> %ptr`
- **O que faz**: Lê o valor `<T>` de `%ptr` como acesso atómico. Em x86_64 usa
  `mov`/`movzx` alinhado, sem `LOCK`. Em x86 usa `mov`/`movzx` para 1/2/4 bytes
  e um ciclo `lock cmpxchg8b` para 8 bytes (não existe `MOVQ` em i386).

#### `atomic_store`
- **Sintaxe**: `atomic_store <T> %val, %ptr`
- **O que faz**: Grava `%val` em `%ptr` como acesso atómico. Não produz valor.
  Em x86_64 é um `mov` exato de uma única instrução, sem `LOCK`; em x86 1/2/4
  bytes usam `mov` e 8 bytes usam um ciclo `lock cmpxchg8b`.

#### `atomic_exchange`
- **Sintaxe**: `%dst = atomic_exchange <T> %ptr, %val`
- **O que faz**: Troca atomicamente o conteúdo de `%ptr` por `%val` e devolve o
  valor antigo em `%dst` (RMW verdadeira): `xchg` com memória (implicitamente
  atómico) em 1/2/4/8 bytes no x86_64 e 1/2/4 bytes no x86; em x86, 8 bytes usam
  um ciclo `lock cmpxchg8b`.

#### `atomic_cas`
- **Sintaxe**: `%dst = atomic_cas u1 %ptr, %expected, %desired`
- **O que faz**: Compara atomicamente `*%ptr` com `%expected`; se igual, grava
  `%desired`. Devolve `u1` (`1` em sucesso, `0` em falha): `lock cmpxchg` ou
  `lock cmpxchg8b`.

#### `fence`
- **Sintaxe**: `fence`
- **O que faz**: Barreira de memória (os backends emitem `mfence`). Reconhecido
  pelo otimizador (`HasSideEffects`), mas **reservado**: o frontend ainda não
  emite este opcode.

---

### 2.6 Controle de Fluxo e Terminadores

Todo Bloco Básico termina obrigatoriamente com um terminador (`br`, `cbr`,
`switch`, `ret` ou `unreachable`).

#### `br` (Salto Incondicional)
- **Sintaxe**: `br label %target_bb`
- **O que faz**: Transfere o controle de execução incondicionalmente para o bloco indicado.

#### `cbr` (Salto Condicional de Duas Vias)
- **Sintaxe**: `cbr u1 %cond, label %true_bb, label %false_bb`
- **O que faz**: Se `%cond` for verdadeiro (`1`), salta para `%true_bb`; caso contrário, salta para `%false_bb`.
- **Por que usar**: Substitui a assimetria do antigo `branchif`/`branchnot`. Garante que não haja fallthrough acidental.

#### `switch` (Despacho Multi-Vias)
- **Sintaxe**: `switch <T> %val, label %default_bb, %caso0 -> label %bb_0, ...`
- **O que faz**: Terminador multi-vias. `Operands[0]` é o seletor, `Operands[1]`
  o bloco por omissão, e `Extra->Arguments` contém pares (valor, bloco).
  Suportado pelos backends x86_64 (NASM e AsmJit) e pela otimização de CFG;
  os backends x86 não o implementam. **Reservado**: o frontend ainda não emite
  `switch`.

#### `select` (Condicional Funcional)
- **Sintaxe**: `%dst = select u1 %cond, <T> %true_val, <T> %false_val`
- **O que faz**: Escolhe um dos dois valores conforme `%cond` (dobrado pelo
  otimizador quando `%cond` é constante; os backends x86_64 usam `cmov` para
  escalares ou cópia condicional para regiões). **Reservado**: ainda não emitido
  pelo frontend e não implementado nos backends x86.

#### `ret` (Retorno de Função)
- **Sintaxe**: `ret <T> %val` ou `ret void`
- **O que faz**: Retorna da função atual entregando o valor de resultado. Em
  funções com retorno por *sret*, o tipo de retorno IR é `void` e o callee já
  copiou os bytes para o ponteiro oculto antes do `ret void`.

#### `unreachable`
- **Sintaxe**: `unreachable`
- **O que faz**: Ponto morto; os backends emitem `int3`. **Reservado** (o
  frontend usa `trap` para o operador de trap explícito).

---

### 2.7 Chamadas e Sistema

#### `call`
- **Sintaxe**: `%dst = call <TRet> @funcao (<T1> %arg1, ...)`
- **O que faz**: Chamada directa por símbolo. O nome em `Extra->Text` inclui a
  convenção de chamada (`Function::Convention`). Os argumentos vivem em
  `Extra->Arguments`; quando um parâmetro/retorno usa ponteiro oculto, o
  argumento é um `u8*` (*byval*) e o retorno é `void` (*sret*).
- **Conversão de argumentos**: O lowering emite instruções explícitas de
  conversão (`trunc`/`zext`/`sext`/`conv`) para conformar os argumentos à
  assinatura da função de destino.
- **Convenções**: `cdecl`, `stdcall`, `fastcall`. Em x64 a convenção é aceite mas não altera o código gerado; em x86 determina registos e limpeza da pilha.
- **Variádica C**: `Extra->IsVariadic` marca chamadas a funções C com `...` importadas via `cimport`. O lowering aplica as promoções padrão (`f32` → `f64`, inteiros com menos de 32 bits → `i32`/`u32`); nos backends x64 o codegen usa a ABI variádica (Win64: `float`/`double` também em XMM; System V: apenas `AL` = contagem de `float`/`double`, sem carregar XMM, pelo que `float`/`double` em SysV não é garantido). Nos backends x86 o campo não é tratado. Ver [Variadics.md](Variadics.md).

#### `call_ptr`
- **Sintaxe**: `%dst = call_ptr <TRet> %callee_ptr (<T1> %arg1, ...)`
- **O que faz**: Chamada indirecta por ponteiro de função. `Operands[0]` é o
  ponteiro do callee (tipicamente obtido por `addr` + `load` ou índice de
  array de ponteiros); `Extra->Arguments` contém os argumentos. Ver
  [FunctionPointers.md](FunctionPointers.md).

#### `asm`
- **Sintaxe**: `asm <texto>` (texto em `Extra->Text`)
- **O que faz**: Representa o bloco `asm { ... }` da linguagem (lowering para
  `OpCode::Asm` com o texto em `Extra->Text`). O suporte de emissão nos
  backends ainda não está implementado; o bloco `exir { ... }` continua a ser
  diagnosticado como não implementado no frontend.

#### `trap`
- **Sintaxe**: `trap`
- **O que faz**: Interrompe a execução com uma instrução de trap explícita
  (`ud2` nos backends x86/x64). Emitido pelo statement `trap`, por divisão por
  zero conhecida em runtime e pelo overflow `MIN / -1`.

---

### 2.8 Opcodes Reservados

Os nomes `extract`/`insert` (tuplas/agregados) e os opcodes marcados como
reservados acima (`switch`, `select`, `unreachable`, `fence`) existem no enum
da IR e têm suporte parcial nos backends/otimizador, mas o frontend Emux atual
não os emite. O mesmo se aplica a `asm` (lowering existe, emissão nos backends
ainda não). Não fazem parte do contrato de IR gerado hoje; podem ser
introduzidos em versões futuras com bump de `object_format` se alterarem a
gramática/semântica emitida.

---

## 3. Rastreabilidade de Debug (`!dbg`)

Cada instrução reserva `SourceLine` e `SourceCol`. Quando preenchidos, o printer do sidecar acrescenta a anotação:
```text
%t0 = load i32, %ptr  ; !dbg line 42
```
A linha vem do nó da AST que originou a instrução. A geração de tabelas nativas (COFF/DWARF) ainda não faz parte da Exir v3.
