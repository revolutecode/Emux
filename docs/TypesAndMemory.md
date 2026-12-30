# Tipos, Blocos e Memória em Emux

Este documento detalha o sistema de tipos fundamentais, blocos estáticos de memória (`bN`/`BN`), ponteiros e manipulação de memória no Emux.

---

## 1. Tipos Primitivos

### Inteiros
- **Larguras padrão**: `u8`, `u16`, `u32`, `u64`, `usize` (unsigned) e `i8`, `i16`, `i32`, `i64`, `isize` (signed).
- **Sub-byte e larguras arbitrárias**: O Emux permite definir larguras arbitrárias de inteiros em tempo de compilação de `1` bit até `UINT32_MAX` bits (ex.: `u1`, `u7`, `u24`, `u128`, `i256`).
- **Ponto Fixo e Floats**: Tipos `q<bits>.<scale>` (bits) e `Q<bytes>.<scale>` (bytes), com `scale > 0` e `scale < total` (ex.: `q32.16` = 32 bits totais, 16 fracionários; `Q4.2` = 4 bytes totais, 2 bytes fracionários), e floats `f16` a `fN` (múltiplos de 8 bits, mínimo 16).

### Apelidos de Tipos (`using`)
```emux
using Byte = u8
using Handle = usize
```
Por omissão, o `using` cria uma identidade nominal:
- `[[unrestrict]]`: permite semelhança estrutural direta.
- `[[restrict]]`: exige casamento nominal exato de tipos.

---

## 2. Blocos de Memória (`bN` / `BN`)

`bN` declara uma região de $N$ bits; `BN` declara uma região de $N$ bytes (onde $1\text{ byte} = 8\text{ bits}$).

Ao contrário de um simples ponteiro, o bloco é **dono do armazenamento**: a variável é a própria região contígua de memória — alocada em `.bss` (quando não inicializada), em `.data` (inicializada mutável), ou em `.rdata` (quando marcada com `[[const]]`).

### Exemplo Básico:
```emux
[Main]

global text : B16
global copy : B16

global Start() i32 {
    text = "Hello"      // Copia os bytes da string literal (sem NUL; resto do bloco fica zero)
    copy = text         // Copia o bloco completo de 16 bytes
    return copy[0]      // Lê o primeiro byte: 72 ('H')
}
```

### Regras de Operação com Blocos:

1. **Sem Decaimento Implícito**:
   - Um bloco (`bN`/`BN`) é dono da memória e **não decai** para `u8*` em nenhum contexto.
   - Literais de string têm tipo `bN`, onde `N` é o número exato de bytes escritos (sem terminador NUL: `"io"` é `B2`). Quem precisa de uma C string termina-a em NUL explicitamente.
   - `&bloco` obtém explicitamente um ponteiro de buffer `bN*` apontando para o primeiro byte.
   - `*bloco` foi removido e é erro de compilação: usa `bloco[0]` ou `(bloco + K)[0]` para views.
   - `bloco[i]` indexa o $i$-ésimo byte diretamente. Índices constantes que excedam a capacidade disparam erro de compilação.

2. **Fatiamento e Truncamento de Janela (Slices)**:
   - **`bloco + K` (Avanço de Cabeça)**: Produz uma *view* deslocada $K$ bytes à frente. O tamanho restante passa a ser $(\text{capacidade} - K)$ bytes em tempo de compilação.
   - **`bloco - K` (Truncamento de Cauda)**: Encolhe a capacidade visível da cauda em $K$ bytes sem mexer no ponteiro base da memória (custo zero em runtime).
   - O offset $K$ deve ser uma constante inteira não-negativa. Se $K > \text{capacidade}$, o compilador bloqueia com erro de *out of bounds*.
   - Uma view lê-se/escreve-se com indexação: `(bloco + K)[0]`, `(bloco + K)[i]`.
   - Exemplo combinado:
     ```emux
     // No escopo global:
     global pacote : B64 = "12345678CABECALHO_CORPO_DA_MENSAGEM_AQUI_TESTE"

     global Processar() i32 {
         // Fatiamento estatico: avanca 8 bytes de cabecalho e le o primeiro byte do payload
         local primeiro_byte : i32 = (pacote + 8)[0]
         return primeiro_byte
     }
     ```

3. **Atribuição, Passagem e Retorno entre Blocos**:
   - `destino = origem`: O compilador valida estaticamente que `origem` cabe no `destino`. Não há cópia parcial silenciosa.
   - Buffers viajam por **cópia** em atribuições, argumentos e retornos: são donos da memória e nunca viajam como referência. Quem quiser modificar o original pede um ponteiro explícito (`u8*` ou `&bloco` que produz `bN*`).
   - Parâmetros `b(auto)` inferem o tamanho do buffer de cada argumento independentemente: `bytesof(p)`/`bitsof(p)` no corpo refletem o tipo concreto do parâmetro. Vários parâmetros `b(auto)` podem receber buffers de tamanhos diferentes na mesma chamada.
   - Na biblioteca padrão (`std`), funções que escrevem recebem `u8*` e funções que só leem recebem `b(auto)`.

4. **Blocos Locais na Stack**:
   - Um bloco pode ser alocado na moldura de pilha de uma função:
     ```emux
     global Exemplo() void {
         local buf : B32 = "Dados temporarios"
         // buf vive na stack desta função e é destruído no retorno
     }
     ```
   - Um `local` sem inicializador é zero-ado; com literal, os bytes do literal são copiados e o resto da capacidade fica a zero.

5. **Comparação de Blocos**:
   - Operadores `==`, `!=`, `<`, `>`, `<=`, `>=` comparam o conteúdo dos blocos lexicograficamente em tempo de execução quando ambos têm conteúdo compatível, após verificação inicial de capacidade.

---

## 3. Structs

Uma `struct` é uma região de memória agregada com campos nomeados e tipados. O
tipo é nominal (identidade pelo nome) e a sua representação física é um bloco de
bytes, pelo que uma struct vive onde um bloco vive: `.data`/`.bss` quando global,
slot de frame quando `local`.

### Sintaxe

```emux
[[packed]]
struct Teste {
    x : u24,
    y : u8
}
```

- Campos `nome : tipo`, separados por vírgula, com quebra de linha opcional.
- Atributos de struct (`[[packed]]`, `[[align(N)]]`, `[[unrestrict]]`,
  `[[restrict]]`) precedem a palavra `struct`. Um campo pode ter o seu próprio
  `[[align(N)]]`.
- Acesso a campo: `s.x` (leitura) e `s.x = valor` (escrita). Campos aninhados:
  `o.inner.b`.

### Alinhamento e tamanho

- **`[[packed]]`**: alinhamento de 1 byte, sem padding. Cada campo ocupa
  `ceil(bits / 8)` bytes consecutivos. Em `Teste`, `x` ocupa os offsets 0..2
  (3 bytes), `y` o offset 3 (1 byte); total = 4 bytes.
- **Sem `[[packed]]`** (alinhamento natural, compatível com C): o alinhamento
  de um campo é `<= 8 bits → 1`, `9..16 → 2`, `17..32 → 4`, `33..64 → 8` bytes.
  O alinhamento da struct é o maior alinhamento dos membros (sem piso de palavra
  nativa). O tamanho total é arredondado a múltiplo desse alinhamento.
- **`[[align(N)]]`** força o alinhamento da struct (ou de um campo) a `N` bytes
  (potência de dois). Ex.: `[[align(16)]]` numa struct de dois `u8` reserva 16
  bytes.
- Structs aninhadas: o campo usa o alinhamento da struct interna (1 se ela for
  `[[packed]]`); o layout é calculado recursivamente, com deteção de ciclos.

### Identidade nominal e estrutural

- Por omissão, structs com nomes diferentes são **tipos distintos**, mesmo com
  o mesmo layout: a atribuição direta entre elas é erro de compilação.
- `[[unrestrict]]` na struct (de qualquer dos lados) muda a verificação para
  **equivalência estrutural**: mesmo número de campos, nos mesmos offsets e com
  tipos compatíveis. A cópia passa a ser aceite.
- A cópia de structs (`local t : Teste = s`, `a = b`) copia o bloco de memória
  byte a byte; o inicializador de uma `local` sem valor zero-a a região.

### Replacement (hierarquia sem vtable)

Emux suporta composição e hierarquia de structs sem vtable nem ponteiros ocultos (`vptr`), cumprindo estritamente a política **Zero Runtime Bloat**. A relação declara-se com `struct Derivada : Base { .. }`:

```emux
[[packed]]
struct Base {
    x : u8,
    y : u8
}

[[packed]]
struct Derived : Base {
    z : u8
}
```

- **Layout e partilha de prefixo**: `Derived` partilha exatamente o início da memória com `Base`. Todos os campos de `Base` ocupam os seus offsets originais (`0 .. Base.SizeBytes - 1`) na região de `Derived`, e os novos campos de `Derived` começam a partir de `Base.SizeBytes` (respeitando alinhamentos). Chamar funções de `Base` ou de `Derived` sobre esse endereço produz o mesmo resultado.
- **Acesso direto a membros**: Uma instância de `Derived` acede diretamente a todos os campos da base e aos seus próprios (`d.x`, `d.y`, `d.z`).
- **Atribuição e fatiamento (slice copy)**: `local b : Base = d` copia apenas a fatia inicial (`Base.SizeBytes` bytes) de `Derived` para a variável `Base`, sem erro de tamanho e sem aliasing.
- **Passagem por valor**: Funções que esperam `Base` por valor aceitam `Derived` (`SumBase(d)`). O compilador passa apenas os `Base.SizeBytes` iniciais da instância (carrier se couber na palavra nativa, ou cópia por ponteiro oculto se for maior), sem os campos próprios de `Derived`.
- **Ponteiros polimórficos sem overhead**: `Base*` aceita diretamente um endereço `Derived*` (em variáveis `local p : Base* = &d`, atribuições, retornos e argumentos de função). Leituras e escritas através do ponteiro `Base*` (`p.x`, `p.x = val`) operam sobre o endereço real da instância derivada sem custos de dispatch dinâmico.
- **Funções de replacement**: Funções escritas sobre o tipo base operam indistintamente sobre instâncias de `Base` ou `Derived`; preservam a identidade da chamada de função regular sobre o endereço partilhado.
- **Deteção estática de ciclos**: Ciclos na cadeia de herança (`struct A : B` e `struct B : A`) ou bases inexistentes são diagnosticados em comptime com erro explícito.

### Visibilidade (local vs global)

Tal como funções e variáveis, uma struct pode ser exportada ou privada ao módulo:

```emux
global struct Shared { x : u8, y : u8 }  // exportada (visível noutros módulos)
struct Shared { x : u8, y : u8 }          // omissão = exportada
local struct Secret { a : u8 }            // privada ao módulo
```

- `global struct` (ou `struct` sem qualificador) é **exportada**: outro módulo
  resolve o nome qualificado, ex.: `local v : Types::Shared`.
- `local struct` é **privada ao módulo**: só o próprio módulo resolve o nome
  (ex.: `local s : Secret` dentro de `[Types]`). Noutro módulo, `Types::Secret`
  falha com `Unknown or invalid type` — o tipo nominal e o layout não saem do
  módulo de origem.
- A privacidade filtra a propagação entre módulos tanto do registo de layouts
  (`Structs`) como dos tipos nominais resolvidos (`ResolvedTypes`); o módulo
  dono mantém sempre acesso à sua struct privada.

### Literais agregados anónimos

Uma struct pode ser inicializada ou atribuída com um literal agregado `{ .. }`,
que lista os valores dos campos pela ordem da declaração:

```emux
local p : Pair = { 5, 7 }   // inicialização
p = { 10, 20 }              // atribuição
g = { 1, 2 }                // também sobre uma struct global
local w : Wrap = { { 3, 4 }, 9 }  // campos struct aninhados
w.inner = { 30, 40 }
local w2 : Wrap = { q, 1 }  // um campo struct pode vir de outra struct compatível
```

- O número de elementos tem de coincidir com o número de campos; cada elemento
  passa a mesma verificação de encaixe dos locais (intervalo de constantes,
  sinal, reinterpretacao). Um campo struct aceita um agregado aninhado ou a
  cópia de uma struct compatível (nominal, ou estrutural com `[[unrestrict]]`).
- A região nasce zero e cada elemento é escrito no offset do seu campo; os bytes
  de padding ficam a zero. Não há verificação de limites em runtime.
- Um agregado só tem tipo no contexto de uma struct alvo: `{ 1, 2 }` não é uma
  expressão autónoma. Uma struct **global** não aceita inicializador agregado
  (nasce zero); os campos escrevem-se em runtime com `g = { .. }` ou `g.campo = ..`.

### Passagem e retorno por valor

Uma struct ou um array tipado (`T[N]`) pode ser passado a uma função e retornado
por valor (cópia), independentemente do tamanho:

```emux
global Sum(p : Pair) i32 { return p.a + p.b }   // parâmetro por valor
global Make() Pair { local r : Pair = { 3, 4 } return r }  // retorno por valor
local q : Pair = Make()                       // copia o resultado

global SumVec(v : i32[4]) i32 { return v[0] + v[3] }  // array por valor
global MakeVec() i32[4] { local r : i32[4] return r }
local v : i32[4] = MakeVec()
```

- O callee recebe sempre uma **cópia própria**: mutar um campo ou elemento
  dentro da função não altera a região do chamador.
- Agregados até à palavra nativa (8 bytes em x86_64, 4 em x86) usam um
  *carrier* inteiro, como qualquer escalar do mesmo tamanho: o carrier é
  carregado com a largura exata da struct e zero-estendido ao registo, pelo que
  os bytes de padding ficam a zero.
- Structs acima da palavra e arrays de qualquer tamanho usam um **ponteiro
  oculto**. Nos parâmetros o chamador passa o endereço de uma região sua e o
  callee copia-a para a frame (*byval*); no retorno o chamador reserva a região
  de destino e passa o endereço como último argumento oculto (*sret*), pelo que
  a IR do retorno é `void` e os acessos seguintes usam a região do chamador.
- Um array declarado como parâmetro/retorno (`T[N]`) é sempre passado pelo
  ponteiro oculto, independentemente do tamanho. Um buffer `bN`/`BN` também não
  decai para `u8*`: é dono da memória e viaja por cópia (ponteiro oculto
  *byval*/*sret*), tal como qualquer agregado grande. Escalares maiores que a
  palavra nativa (inteiros, float e ponto fixo) seguem o mesmo caminho
  *byval*/*sret*.
- A ABI nativa (`[[dllimport]]`) não suporta structs nem arrays por valor em
  parâmetros ou retornos; use um ponteiro.
- O inicializador de uma `local` aceita uma chamada que retorna a struct/array
  (`local q : Pair = Make()`, `local v : i32[4] = MakeVec()`), copiando o bloco
  recebido.

### Compatibilidade em chamadas (`[[restrict]]`)

A verificação do argumento de struct numa chamada segue a mesma regra da cópia
por bloco:

```emux
global Sum(p : Pair) i32 { return p.a + p.b }          // nominal por omissão
global Loose(p : Pair) i32 { return p.a + p.b }        // aceita equivalente [[unrestrict]]
global Strict([[restrict]] p : Pair) i32 { return p.a + p.b }  // identidade nominal exata
```

- **Por omissão**, o parâmetro aceita uma struct de **identidade nominal** igual
  ou, quando qualquer dos lados é `[[unrestrict]]`, uma struct **estruturalmente
  equivalente** (mesmos campos, offsets e tipos). É a mesma compatibilidade da
  atribuição/cópia (`StructsCompatible`), pelo que `Loose(t)` com `t : Twin`
  (`[[unrestrict]]`, mesmo layout de `Pair`) é aceite.
- **`[[restrict]]` no parâmetro** exige o tipo nominal **exato**: rejeita structs
  apenas com o mesmo layout (mesmo que `[[unrestrict]]`) e literais agregados
  anónimos (que não têm identidade nominal). O erro é explícito
  (`Parametro [[restrict]] ... exige a struct nominal ...`).
- Um **literal agregado anónimo** (`{ 10, 20 }`) não é aceite como argumento de
  struct em nenhum modo: declare uma `local` do tipo e passe-a. O diagnóstico
  distingue o caso `[[restrict]]`.
- Structs distintas sem `[[unrestrict]]` continuam a ser tipos distintos: a
  passagem direta é erro (`Impossible conversion`), tal como na atribuição.
- A verificação é só em comptime; a representação por valor (carrier para
  structs até à palavra, ponteiro oculto acima disso) é a mesma nos dois modos,
  pelo que `[[restrict]]` não altera o código gerado — apenas o que o
  compilador aceita.

### Conversão para buffer

Uma struct converte-se para um buffer (`bN`/`BN`) de tamanho **igual ou
superior**, expondo o layout em bytes. A conversão é uma **cópia** — a mesma
semântica da atribuição de blocos (§2): o buffer alvo nasce zero e recebe os
bytes da struct, sem aliasing. Mutar o buffer não altera a struct de origem.

```emux
[[packed]] struct Pair { a : u16, b : u16 }   // 4 bytes: a@0, b@2

global Start() i32 {
    local s : Pair = { 258, 513 }
    local buf : B8 = s          // copia 4 bytes; buf[4..7] ficam a zero
    return buf[0]               // 2 (byte baixo de 258, little-endian)
}
```

- A origem pode ser uma **variável** struct (`buf = s`), um **membro** struct
  (`local buf : B8 = o.inner` — copia só os bytes do membro) ou uma **chamada que
  retorna a struct por valor** (`local buf : B8 = Make()`). Vale tanto na
  inicialização como na atribuição posterior.
- O gate é estático: o tamanho da struct (incl. padding de alinhamento) tem de
  caber no buffer. Um alvo menor é erro de compilação
  (`... bytes does not fit in local ...`); um alvo maior é aceite e os bytes
  restantes ficam a zero.
- Os bytes expostos são o layout real da struct: a ordem dos campos, os offsets
  e o padding calculados em comptime (§ Alinhamento e tamanho), em little-endian.
  `[[packed]]` elimina o padding; o alinhamento natural insere-o e a cópia
  inclui-o.
- Não há sintaxe de cast para buffer (`static_cast<BN>(s)` não existe): a
  conversão faz-se por inicialização/atribuição a uma variável buffer, tal como
  a cópia entre blocos. Para aceder aos bytes **sem cópia** (aliasing), use um
  ponteiro: `local p : u8* = static_cast<u8*>(s)` e `p[i]`.
- Zero Runtime Bloat: o gate de tamanho é comptime; a cópia reutiliza o
  `memcpy`/`memset` do caminho de blocos, sem opcodes novos nem verificação de
  limites em execução. Não altera a ABI nem o `object_format`.

### Casts universais entre qualquer tipo e `bN`/`BN` (Q21)

Qualquer tipo pode ser convertido explicitamente para um bloco de memória
(`bN`/`BN`) e vice-versa, via `static_cast`. Esta é uma **reinterpretação de
bytes**: o valor de origem é copiado byte a byte para o buffer, ou o buffer é
interpretado como o tipo de destino.

```emux
global Start() i32 {
    // Inteiro <-> buffer (4 bytes)
    local n : i32 = 17
    local nb : B4 = static_cast<B4>(n)   // copia os 4 bytes baixos de 17 (0x11)
    local n2 : i32 = static_cast<i32>(nb) // 1 (só 4 bits cabem em B4)

    // Float <-> buffer
    local f : f32 = 2.5
    local fb : B4 = static_cast<B4>(f)
    local f2 : f32 = static_cast<f32>(fb)

    // Fixed-point <-> buffer
    local q : q32.16 = 1.5
    local qb : B4 = static_cast<B4>(q)
    local q2 : q32.16 = static_cast<q32.16>(qb)

    // Ponteiro <-> buffer
    local x : i32 = 42
    local px : i32* = &x
    local pxb : B8 = static_cast<B8>(px)
    local px2 : i32* = static_cast<i32*>(pxb)

    // Struct <-> buffer (sem cópia adicional além da já existente)
    local p : Pair = { 10, 15 }
    local pb : B8 = static_cast<B8>(p)
    local p2 : Pair = static_cast<Pair>(pb)

    // Array <-> buffer
    local arr : i32[2] = { 3, 4 }
    local arrb : B8 = static_cast<B8>(arr)
    local arr2 : i32[2] = static_cast<i32[2]>(arrb)

    return n2 + p2.a + p2.b + static_cast<i32>(f2) +
           static_cast<i32>(q2) + (*px2) + arr2[0] + arr2[1]
}
```

Regras:

- O tamanho do buffer alvo tem de ser **suficiente** para conter o tipo de origem
  (gate estático, erro de compilação se menor). Um buffer maior é aceite e os
  bytes restantes ficam a zero.
- `static_cast<BN>(tipo)` copia os bytes do tipo para o buffer (zero-fill +
  copy). `static_cast<tipo>(BN)` interpreta os bytes do buffer como o tipo de
  destino (load com a largura do tipo).
- Para pequenos buffers (`B1`, `B2`, `B3`, ...) só os bits/bytes baixos do valor
  de origem são usados; ao ler de volta, o valor é zero-estendido ou interpretado
  conforme a largura do tipo destino.
- `static_cast` entre `bN`/`BN` e tipos aritméticos, ponteiros, structs, arrays
  e `qN.S`/`QN.S` é suportado. `reinterpret_cast` tem a mesma semântica de
  cópia de bytes; a diferença é apenas sintática/intencional.
- Para **ponteiros**, a origem distingue dois casos: um buffer (variável)
  reinterpreta os bytes armazenados como o valor do ponteiro
  (`static_cast<i32*>(pxb)` lê o ponteiro dos bytes de `pxb`); uma **view**
  (`static_cast<u16*>(buf + K)`) devolve o endereço do início da view, sem
  leitura — é o mesmo endereço usado como alvo de escrita em
  `static_cast<u16*>(buf + K) = v` e para dereferência direta
  (`*static_cast<u16*>(buf + K)`).
- **Restrições:** não é possível fazer cast de/para `void` nem de tipos de
  tamanho zero. `bN`/`BN` não decai para `u8*` nem vice-versa implicitamente;
  o cast é sempre explícito.

### Lowering

O acesso a campo é lowered para `addr <base> + offset` seguido de `load`/`store`
do tipo do campo; a cópia usa a cópia de blocos existente. Um literal agregado
materializa-se como uma sequência de `store` (um por campo, no offset anotado
pela semântica), recursando em campos struct e usando `memcpy` na cópia de uma
struct compatível.

A passagem/retorno por valor tem dois caminhos, ambos sem opcodes novos na Exir:
structs até à palavra nativa continuam a usar `load`/`store` do carrier inteiro;
structs maiores e arrays usam `memcpy` mediado por um ponteiro *byval* (parâmetro,
copiado para uma região própria da frame do callee) ou *sret* (o chamador reserva
uma região temporária, passa o endereço como último argumento e o callee faz
`memcpy` para lá antes do `ret void`). Como a ABI gerada muda, o `object_format`
sobe para 22 (o 21 introduziu o ponteiro oculto para structs grandes/arrays e o
22 estendeu-o a escalares largos).

## 4. Ponteiros e Endereçamento Cru

- Sintaxe de tipo: `T*` (ex: `u8*`, `i32*`).
- Operador de endereço: `&var`.
- Operador de desreferenciação: `*ptr`.
- Aritmética de ponteiros:
  - `ptr + n` e `ptr - n`: avança ou retrocede $n$ elementos proporcionais a `sizeof(T)`.
  - `ptr1 - ptr2`: calcula a distância em número de elementos entre dois ponteiros do mesmo tipo.

---

## 5. Arrays Tipados (`T[N]`, `T[auto]`, VLA e `.length`)

### Arrays fixos e `T[auto]`

Arrays tipados `T[N]` têm um número fixo de elementos. A propriedade `.length`
devolve o número de elementos como `u64` em tempo de compilação (é dobrada
para um literal). Com `T[auto]`, o tamanho é inferido do inicializador:

```emux
[Main]

global Start() i32 {
    local nums : i32[auto] = { 10, 20, 30, 40 }
    if (nums.length != 4) { return 1 }

    local sum : i32 = nums[0] + nums[1] + nums[2] + nums[3]
    if (sum != 100) { return 2 }

    local copy : i32[auto] = nums
    if (copy.length != 4) { return 3 }
    if (copy[3] != 40) { return 4 }

    return 42
}
```

- `i32[auto]` infere `4` elementos a partir do literal agregado
  `{ 10, 20, 30, 40 }` e, na cópia, a partir do tipo `i32[4]` de `nums`.
- Sem inicializador, o diagnóstico é
  `Array '<nome>' with 'auto' size requires an initializer.`
- Se o inicializador não permitir inferir uma contagem positiva, o diagnóstico
  é `Cannot infer array size for '<nome>' from initializer.`
- O teste de referência é `tests/src/exec/exec_array_auto.emx` (`-O0` e `-O2`,
  exit 42).

### VLAs (`T[expr]`) e `.length`

Um array local declarado com uma expressão inteira como tamanho é um VLA:
`local buf : i32[n]`. O tipo da variável é rebaixado para `i32*` e o `Lowering`
emite `alloca` para `n * sizeof(i32)` bytes, guardando o ponteiro no slot
local. O VLA só é permitido em `local` dentro de funções com frame:

- um VLA fora de `local` produz
  `Variable-length array '<nome>' is only allowed for 'local' variables.`;
- num `[[frame(off)]]` produz
  `Variable-length array '<nome>' cannot be used in a [[frame(off)]] function.`;
- uma expressão de tamanho não inteira produz
  `VLA size expression must have integer type, but got '<tipo>'.`

O `.length` de um VLA é um valor `u64` em runtime, guardado num slot local
próprio:

```emux
global check_vla(n : i32) i32 {
    local buf : i32[n]
    if (buf.length != n) { return 0 }
    buf[0] = 7
    buf[n - 1] = 35
    return buf[0] + buf[n - 1]
}
```

O mesmo mecanismo de comprimento é usado pelo parâmetro de pack homogéneo
`T[...]` (ver [Variadics.md](Variadics.md)).

### Resumo

| Tipo | `.length` | Quando é conhecido |
|---|---|---|
| `T[N]` | `u64` (literal) | tempo de compilação |
| `T[auto]` (inferido para `T[N]`) | `u64` (literal) | tempo de compilação |
| VLA `T[expr]` | `u64` (runtime) | guardado na frame |
| Pack homogéneo `T[...]` | `u64` (runtime) | parâmetro oculto `u64` |
