# Variádicas no Emux

Este documento descreve os três mecanismos variádicos do Emux:

1. **Packs homogéneos `T[...]`** — um parâmetro final com um número variável
   de argumentos do mesmo tipo concreto `T`, materializado em runtime como
   `(T*, u64 length)`.
2. **Packs por padrão `P[...]`** — um parâmetro final cujo elemento é uma
   expressão de padrão (por exemplo `auto[...]` ou `(i32 || u32)[...]`);
   instancia implicitamente um template e expande os argumentos em tempo de
   compilação.
3. **Funções C variádicas via `cimport`** — chamadas a funções C declaradas
   com `...`, com as promoções padrão de argumentos e a ABI variádica de C.

Os três mecanismos são distintos. Em particular, o Emux **não** tem uma
sintaxe `...` para declarar funções variádicas próprias como em C; `...` na
lista de parâmetros só é interpretado pelo tradutor C de `cimport`. Em
chamadas Emux, `args...` é o operador de repasse de um pack por padrão
(ver §2).

Os testes de referência são:

- `tests/src/exec/exec_variadic_homogeneous.emx` (`-O0` e `-O2`, exit 42)
- `tests/src/exec/exec_variadic_pattern.emx` (`-O0` e `-O2`, exit 42)
- `tests/projects/c_variadic/` (exit 42)

Arrays fixos, `T[auto]` e `.length` em arrays/VLAs são descritos em
[TypesAndMemory.md](TypesAndMemory.md); este guia cobre apenas o que se
relaciona com os packs variádicos.

---

## 1. Pack homogéneo `T[...]`

### Sintaxe

O último parâmetro de uma função pode ser declarado com o sufixo `[...]`:

```emux
[Main]

global sum(nums : i32[...]) i32 {
    local total : i32 = 0
    local i : u64 = 0
    while (i < nums.length) {
        total = total + nums[i]
        i = i + 1
    }
    return total
}

global add_base(base : i32, nums : i32[...]) i32 {
    local total : i32 = base
    local i : u64 = 0
    while (i < nums.length) {
        total = total + nums[i]
        i = i + 1
    }
    return total
}
```

O pack tem de ser o **último** parâmetro. Caso contrário, o diagnóstico é:

```
Variadic parameter '<parâmetro>' must be the last parameter of '<função>'.
```

Se o elemento de `T[...]` for uma expressão de padrão (por exemplo `auto[...]`
ou `(i32 || u32)[...]`), aplica-se o mecanismo de pack por padrão da secção 2
em vez do pack homogéneo.

### Semântica e ABI

- O parâmetro `nums : T[...]` é convertido semanticamente num ponteiro `T*` e
  a assinatura registra `VariadicElementType = T` (a assinatura passa a ter
  `ParameterTypes = [..., T*]`).
- No `Lowering`, a função recebe dois parâmetros de ABI: o ponteiro `T*` e um
  `u64` oculto com a contagem, acrescentado imediatamente a seguir
  (`<nome>__len`). O corpo usa o ponteiro e o slot de comprimento para
  `nums[i]` e `nums.length`.
- No local de chamada, os argumentos fixos são passados normalmente; os
  argumentos extras são convertidos (`Coerce`) para `T` (ou copiados com
  `EmitRegionCopy` quando `T` é um agregado) e materializados contiguamente
  numa região da stack do chamador. A chamada passa `(ptr, count)`.
- Sem argumentos extras, a chamada passa `(0, 0)`; por exemplo `sum()` devolve
  `0`.
- `pack.length` devolve `u64` em runtime; `pack[i]` indexa o elemento `i` do
  pack. Como o parâmetro tem tipo `T*`, a indexação é a normal de ponteiro.
- Ao contrário do pack por padrão, `T[...]` não cria um template implícito nem
  expande parâmetros: é um único parâmetro de runtime.

Exemplo de chamadas (`exec_variadic_homogeneous.emx`):

```emux
global Start() i32 {
    if (sum(10, 20, 30, 40) != 100) { return 1 }
    if (sum(5) != 5) { return 2 }
    if (sum() != 0) { return 3 }
    if (add_base(100, 1, 2, 3) != 106) { return 4 }
    return 42
}
```

### `.length` em VLAs

A mesma propriedade `.length` está disponível em arrays de tamanho variável
(VLA) locais, que partilham o mecanismo de slot de comprimento em runtime:

```emux
global check_vla(n : i32) i32 {
    local buf : i32[n]
    if (buf.length != n) { return 0 }
    buf[0] = 7
    buf[n - 1] = 35
    return buf[0] + buf[n - 1]
}
```

Os VLAs são descritos em [TypesAndMemory.md](TypesAndMemory.md).

### Limitação de serialização

`FunctionSignature::VariadicElementType` **não** é incluído por
`SerializeSignature`/`DeserializeSignature` em `SymbolTable.cpp`. Essa
serialização codifica apenas a contagem de parâmetros, o resultado de
`TypeToByte` para os tipos (que só cobre escalares básicos `void`, `i`/`u`
8/16/32/64 e `f32`/`f64`), o retorno e `IsVariadic`. Consequentemente, uma
assinatura de pack homogéneo não é reconstruída por esse caminho. Os testes de
packs homogéneos cobrem chamadas dentro do mesmo módulo; o suporte entre
módulos/cache não é garantido nem anunciado para packs homogéneos nesta fase.

---

## 2. Pack por padrão `P[...]`

Quando o elemento do último parâmetro é uma expressão de padrão, o parâmetro
deixa de ser um pack de runtime e passa a ser um **pack expandido em tempo de
compilação**. Isto acontece, por exemplo, com `auto[...]` e com alternâncias
`(A || B)[...]`:

```emux
global mix_sum(args : (i32 || u32)[...]) i32 {
    if (args.length == 0) {
        return 0
    } else if (args.length == 1) {
        return static_cast<i32>(args[0])
    } else if (args.length == 2) {
        return static_cast<i32>(args[0]) + static_cast<i32>(args[1])
    } else {
        return static_cast<i32>(args[0]) + static_cast<i32>(args[1]) + static_cast<i32>(args[2])
    }
}

global forward_sum(args : auto[...]) i32 {
    return mix_sum(args...)
}

global forward_with_prefix(first : i32, args : auto[...]) i32 {
    return mix_sum(first, args...)
}

global first_plus_count(base : i32, args : auto[...]) i32 {
    return base + static_cast<i32>(args.length) + static_cast<i32>(args[0])
}
```

### Instanciação e expansão

- Quando a declaração tem um pack por padrão, ela é registada como um
  **template implícito**; a declaração genérica não gera código.
- Em cada chamada, o semântico verifica o número mínimo de argumentos
  (parâmetros fixos), valida cada argumento do pack contra o padrão
  (`MatchesTypePattern`) e instancia uma cópia concreta do corpo, com nome
  mangled derivado dos tipos concretos.
- O parâmetro pack é removido e substituído por um parâmetro concreto por
  argumento: `<pack>__0`, `<pack>__1`, ... (os nomes preservam o prefixo de
  módulo, quando existir). Os argumentos fixos que precedem o pack mantêm-se.
- No corpo clonado, `RewritePackAccesses` reescreve:
  - `args.length` → literal inteiro com o número de argumentos do pack;
  - `args[k]` → parâmetro `args__k`, apenas quando `k` é um literal numérico e
    `0 <= k < contagem`;
  - numa chamada, um argumento que seja exatamente `args...` (registado em
    `ExpandedArgIndices` pelo parser) é expandido nos parâmetros concretos do
    pack, preservando a posição na lista; por exemplo
    `mix_sum(first, args...)` com dois elementos no pack gera
    `mix_sum(first, args__0, args__1)`.
- O parser reconhece `expressão...` em chamadas normais (`ParseFunctionCall`)
  e em chamadas de template (`ParseTemplateCall`). Fora de uma instância de
  pack por padrão, `...` não produz expansão: fica apenas registado na AST e
  não há diagnóstico específico para `...` numa chamada não variádica. A
  expansão só é aplicada quando o argumento é o nome do pack.
- Um `if` cuja condição compare dois literais numéricos depois da reescrita
  (`==`, `!=`, `<`, `<=`, `>`, `>=`) é dobrado: `IfNode::ComptimeTaken` é
  preenchido e apenas o ramo escolhido é analisado e baixado. Isto permite
  guardas como `if (args.length == 0)` com acessos `args[k]` nos ramos: o ramo
  não escolhido não é reescrito, analisado nem emitido. Se a condição não for
  dobrada, ambos os ramos são analisados e emitidos.
- `args[k]` só é substituído com um índice literal dentro do intervalo do
  pack e em código que seja analisado. Índices não literais ou fora do
  intervalo continuam sem reescrita e falham na análise semântica (o nome
  `args` não existe como variável concreta no clone).

Os padrões cobertos pelos testes são `auto[...]` e `(i32 || u32)[...]`. A
deteção de padrão reconhece ainda outras expressões de padrão (classes de
largura livre, `where`, condicional, restrição e ponteiro/array em torno de um
padrão), mas não há testes que demonstrem inferência de largura livre para
`i(auto)[...]`; esse caso não é anunciado como suportado.

### Repasse `args...`

O repasse (`forward_sum`, `forward_with_prefix`) permite a um pack por padrão
reencaminhar os seus argumentos para outra chamada:

```emux
global forward_sum(args : auto[...]) i32 {
    return mix_sum(args...)
}

global forward_with_prefix(first : i32, args : auto[...]) i32 {
    return mix_sum(first, args...)
}
```

Com `forward_sum(a, b, c)` e `forward_with_prefix(100, a, b)` obtêm-se,
respetivamente, `mix_sum(a, b, c)` e `mix_sum(100, a, b)`. O repasse expande os
elementos concretos do pack no local da chamada; não há passagem de um pack
como valor em runtime.

### Obtenção de endereço `&`

Ao obter `&função` para uma função com pack por padrão, o número de
parâmetros do tipo esperado (`^(params) retorno`) tem de coincidir com o
número de parâmetros da declaração genérica — o pack conta como um parâmetro.
Caso contrário, o diagnóstico é:

```
Generic function '<nome>' expects <N> argument(s), expected type provides <M>.
```

---

## 3. Interop com funções C variádicas (`cimport`)

Funções C declaradas com `...` podem ser importadas com `cimport` e chamadas
diretamente em Emux. O teste de referência é `tests/projects/c_variadic/`.

### Declaração e importação

```emux
[Main]
cimport CVar from "cvar.c"

global Start() i32 {
    if (CVar::c_sum_var(5, 1, 2, 3, 4, 5) != 15) { return 1 }
    if (CVar::c_sum_var(0) != 0) { return 2 }

    local d : f32 = 10.0
    local b : i16 = 5
    return CVar::c_sum_mixed(2, d, b, 20, 5)
}
```

O C correspondente (`tests/projects/c_variadic/cvar.c`) usa `stdarg.h`:

```c
int c_sum_var(int count, ...) {
    va_list ap;
    va_start(ap, count);
    int total = 0;
    for (int i = 0; i < count; ++i) {
        total += va_arg(ap, int);
    }
    va_end(ap);
    return total;
}

int c_sum_mixed(int a, ...) { ... }
```

O `project.json` lista os dois ficheiros em `sources`:

```json
"sources": ["main.emx", "cvar.c"]
```

### Como é traduzido

- O `CTranslator` reconhece `...` na lista de parâmetros (`ParseParameters`) e
  marca a declaração e a função traduzida com `IsVariadic`; o `CompilerDriver`
  transporta esse bit para `FunctionSignature::IsVariadic`. O tradutor C
  também reconhece `va_list`, `__builtin_va_list` e `__gnuc_va_list` como
  `u8*` quando aparecem em assinaturas traduzidas.
- A assinatura C variádica tem os parâmetros fixos em `ParameterTypes` e
  `IsVariadic = true`. `ModuleAnalyzer` aceita chamadas com pelo menos os
  parâmetros fixos; os argumentos extras não são validados contra um tipo de
  elemento (ao contrário do pack homogéneo `T[...]`).
- No `Lowering`, os argumentos extras de uma chamada com `IsVariadic` recebem
  as **promoções padrão de C**:
  - `f32` (float) → `f64` (double);
  - inteiros com menos de 32 bits → `i32` (com sinal) ou `u32` (sem sinal).
  O bit `InstructionExtra::IsVariadic` é propagado para a instrução `call`.
- Nos geradores **x64** (`X64Generator`/NASM e `AsmJitX64Generator`), uma
  chamada com `Extra->IsVariadic` aplica a ABI variádica:
  - **Win64**: um argumento `float`/`double` passado em registo GP é também
    copiado para o registo XMM correspondente (`movq xmm<i>, <reg>`) para que
    o callee (`va_arg`) o encontre em XMM;
  - **System V AMD64**: o codegen apenas define `AL`/`eax` com a contagem de
    argumentos `float`/`double` (`sysvXmmUsed`); não carrega esses valores
    para XMM (todos os argumentos vão para registos GP). Assim, chamadas C
    variádicas com `float`/`double` em SysV não estão ABI-corretas nem são
    garantidas (ver §5).
- Um argumento `float` numa chamada C variádica é aceite; o diagnóstico
  genérico de ABI nativa que recusa `float` para funções importadas não se
  aplica quando `IsVariadic` está ativo.
- Esta implementação é específica dos backends x64; o backend x86 não
  implementa o marcador `IsVariadic`.

O resultado do teste é `c_sum_var(5, 1, 2, 3, 4, 5) == 15`,
`c_sum_var(0) == 0` e `c_sum_mixed(2, 10.0, i16(5), 20, 5) == 42` (o `f32` é
promovido a `f64` e o `i16` a `i32` antes de chegar ao `va_arg`).

---

## 4. Diagnósticos

| Situação | Mensagem |
|---|---|
| Pack homogéneo que não é o último parâmetro | `Variadic parameter '<p>' must be the last parameter of '<f>'.` |
| Chamada com menos argumentos fixos do que os declarados | `Function '<f>' expects at least <N> argument(s), but received <M>` |
| Chamada a pack por padrão com menos argumentos fixos | `Variadic generic function '<f>' expects at least <N> argument(s), got <M>.` |
| Argumento do pack por padrão não casa com o padrão | `Argument <i> of variadic function '<f>' with type '<T>' does not match pattern '<P>'.` |
| `&` de pack por padrão com contagem diferente no tipo esperado | `Generic function '<f>' expects <N> argument(s), expected type provides <M>.` |
| Falha de inferência de largura num parâmetro fixo de pack por padrão | `Cannot infer width for parameter '<p>' of variadic function '<f>'.` |

---

## 5. Limitações conhecidas

- **Pack homogéneo `T[...]`**:
  - só pode ser o último parâmetro;
  - `VariadicElementType` não é serializado em
    `SerializeSignature`/`DeserializeSignature` (ver §1); não há garantia de
    suporte entre módulos/cache;
  - a assinatura é representada como `(T*, u64)` na ABI interna do Emux, que
    não é uma assinatura C variádica.
- **Pack por padrão `P[...]`**:
  - `args[k]` só é reescrito com índice literal dentro do intervalo e em
    código analisado (ramos dobrados não escolhidos não são verificados);
  - `args.length` é sempre uma constante de compilação; não há pack em
    runtime;
  - `args...` só expande o nome do pack como argumento de uma chamada; não
    suporta expressões compostas nem expansão de múltiplos packs;
  - o parser aceita `...` numa chamada comum, mas fora de um clone de pack por
    padrão não há expansão nem diagnóstico específico;
  - não há testes de suporte entre módulos para packs por padrão; a
    instanciação é feita no analisador dono do template e segue as regras de
    visibilidade dos templates, mas não é anunciada como garantida entre
    módulos;
  - não há testes para `i(auto)[...]` nem garantia de inferência de largura
    livre nesse contexto.
- **Interop C variádica**:
  - apenas funções C importadas via `cimport`; funções Emux não declaram
    `...`;
  - apenas backends x64; o único teste (`project_c_variadic`) é PE/Win64;
  - em **System V AMD64**, o codegen só define `AL` com a contagem de
    argumentos `float`/`double` (`sysvXmmUsed`) e não os carrega para XMM
    (todos os argumentos vão para GP); chamadas C variádicas com
    `float`/`double` em SysV não estão ABI-corretas/garantidas nem testadas;
  - as promoções padrão aplicadas limitam-se a `f32 → f64` e inteiros com
    menos de 32 bits → `i32`/`u32`.
