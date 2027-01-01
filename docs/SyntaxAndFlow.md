# Sintaxe e Estrutura da Linguagem Emux

Este guia cobre a gramática essencial, controle de fluxo, escopos, funções e atributos da linguagem Emux.

---

## 1. Escopos e Seções

Emux organiza o código global em seções identificadas por colchetes:
```emux
[Main]

global total : i32 = 0

global Start() i32 {
    return total
}
```

- Cada seção cria um módulo e um namespace global. A identidade é o nome exato
  da seção: `[Math]` e `[math]` são módulos distintos (tudo é case-sensitive,
  incluindo símbolos: `Math::Soma` ≠ `Math::soma`).
- `[Main]` é o módulo de entrada e reconhece `Start()` ou `_Start()`. A grafia
  exata é preservada (`[main]`/`[MAIN]` também contam como entrada), mas os
  símbolos continuam qualificados pela grafia escrita.
- Reabrir `[Nome]` — no mesmo ficheiro ou em ficheiros diferentes — acumula
  declarações no mesmo módulo lógico. A compilação produz um objeto por módulo,
  independentemente de quantos ficheiros contribuem para ele.
- O acesso a símbolos de outros módulos segue a sintaxe `Modulo::simbolo`
  (ex.: `Math::Soma`) e requer `import Modulo` dentro da seção consumidora.
- `global` é a API pública do módulo; `local` é privado ao módulo (ou variável
  local dentro de uma função). Um `local` de outro módulo não resolve.
- `friend Nome` declara `Nome` como amigo do módulo atual, concedendo-lhe acesso
  aos símbolos `local`. A amizade é dirigida (A amigo de B não implica o
  inverso).

```emux
[Math]

global Soma(a : i32, b : i32) i32 {
    return a + b
}

[Main]

import Math

global Start() i32 {
    return Math::Soma(20, 22)
}
```

O `import` é textualmente distinto de `#include`: `#include` continua a
inclusão textual do preprocessador e não substitui imports. Importar o mesmo
módulo duas vezes é válido; imports inexistentes (`E0406`) e símbolos públicos
duplicados (`E0202`) produzem diagnóstico. Ciclos de import são permitidos: a
resolução é feita sobre o projeto inteiro.

O modelo de módulos está completo: agregação multi-ficheiro, grafo de imports
(existência; ciclos permitidos), `import`/`friend` e verificação de
visibilidade. Ver `docs/Modules.md` para os detalhes.

### Propriedades da seção (atributos inline)

Uma seção aceita atributos no próprio cabeçalho, com sintaxe de vírgula:
`[[atributo] Nome]` ou `[[atributo],[atributo] Nome]`. Os atributos aplicam-se
ao escopo e propagam-se uniformemente às declarações desse escopo.

```emux
[[const] Main]            // todas as globais de Main nascem [[const]]
global x : i32 = 5        // x é imutável: atribuir a x é erro de compilação

[[const],[volatile] Main] // vários atributos, separados por vírgula
```

- A forma inline é equivalente a escrever `[[atributo]]` numa linha anterior ao
  `[Nome]`: ambas definem os atributos do escopo. Reabrir a seção (`[Main]` mais
  abaixo, ou `[[const] Main]` de novo) mescla os atributos acumulados.
- A propagação cobre variáveis, funções e enums do escopo. Atributos que definem
  um tipo (`[[packed]]`, `[[align]]`, `[[restrict]]`/`[[unrestrict]]`) **não** se
  propagam do escopo para `struct`/`using`: o layout e a identidade de um tipo
  são definidos apenas pelos atributos explícitos da própria declaração, para
  que um atributo de escopo não altere silenciosamente todos os tipos.
- Atributos de função (ex.: `[[noframe]]`, convenções de chamada) aplicam-se às
  funções do escopo; atributos de variável (ex.: `[[const]]`) às globais. Um
  atributo aplicado a uma declaração onde não faz sentido é diagnosticado.

---

## 2. Declarações e Visibilidade (`global` e `local`)

O Emux unifica as declarações em torno do escopo e visibilidade, eliminando redundâncias.

### 2.1 Funções

Funções são declaradas diretamente com o modificador de visibilidade desejado:
```emux
[Main]

// Função pública/exportada (visível para outros módulos e ligada no linker)
global Calcular(base : i32, multiplicador : i32) i32 {
    return base * multiplicador
}

// Função privada/local (visível apenas dentro deste módulo/arquivo)
local AuxiliarInterno(valor : i32) i32 {
    return valor + 1
}

global Start() i32 {
    return Calcular(10, 2)
}
```

- Parâmetros usam a forma `nome : tipo`, a mesma dos campos de struct.
  Atributos de parâmetro precedem o nome:
  `global F([[restrict]] p : Pair) i32`.
- A declaração `Tipo nome` (tipo primeiro) não é aceite.
- Um parâmetro final pode ser um **pack variádico**:
  - `nums : T[...]` (pack homogéneo, `T` concreto) recebe zero ou mais
    argumentos do tipo `T`, acessíveis por `nums[i]` e `nums.length` em
    runtime;
  - `args : P[...]` com um padrão `P` (ex.: `auto[...]`, `(i32 || u32)[...]`)
    é um pack expandido em tempo de compilação.
  Só o último parâmetro pode ser pack. Os detalhes, a ABI e o repasse
  `args...` estão em [Variadics.md](Variadics.md).
- Funções variádicas no estilo C (`...`) existem apenas na interop via
  `cimport` (ver [Variadics.md](Variadics.md)).

### 2.2 Funções genéricas (templates)

Uma função pode ser parametrizada por tipos com `<...>` entre o nome e a lista
de parâmetros. Cada chamada com tipos concretos gera uma instância própria
(monomorfização) com símbolo concreto, por exemplo `Main::Identidade$i32`:

```emux
global Identidade<T>(valor : T) T {
    local copia : T = valor
    return copia
}

global Soma<T>(a : T, b : T) T {
    return a + b
}

global Start() i32 {
    local a : i32 = Identidade<i32>(20)
    local b : i32 = Soma<i32>(1, 2)
    return a + b
}
```

- A sintaxe usa apenas `<...>`; colchetes (`Nome[T]`) **não** são templates.
- Um parâmetro `P[...]` cujo elemento é um padrão (ex.: `auto[...]`,
  `(i32 || u32)[...]`) instancia implicitamente um template e expande os
  argumentos em tempo de compilação; ver [Variadics.md](Variadics.md).
- Os argumentos de tipo são resolvidos no local da chamada. `T`, `T*` e `T[N]`
  são aceites como tipos concretos dentro do template.
- Instâncias com tipos diferentes são funções distintas: `Soma<i32>` e
  `Soma<u8>` coexistem no mesmo programa.
- Um template pode chamar outro (`Soma<T>` dentro de `Dobro<T>`); as instâncias
  são criadas em rondas até estabilizar.
- Apenas as instâncias concretas geram código; a declaração genérica não é
  traduzida.
- Templates `global` podem ser instanciados a partir de qualquer módulo que
  importe o módulo dono. Templates `local` seguem as regras de `friend`.

### 2.3 Structs genéricas (templates)

Uma struct também pode ser parametrizada por tipos com `<...>` após o nome.
Cada conjunto de tipos concretos gera uma instância própria (monomorfização)
com símbolo próprio, por exemplo `Main::Box$i32`:

```emux
global struct Box<T> {
    val : T
    ptr : T*
}

global Wrap<T>(x : T) Box<T> {
    local b : Box<T>
    b.val = x
    b.ptr = &x
    return b
}

global Start() i32 {
    local b : Box<i32>
    b.val = 21
    b.ptr = &b.val
    return b.val
}
```

- A sintaxe usa `<...>` após o nome da struct, antes do corpo `{ ... }`.
- Parâmetros de tipo (`T`, `K`, `V`, ...) podem ser usados em campos e em
  métodos Go-style declarados na struct.
- A instanciação é determinística: `Box<i32>` produz `Box$i32`,
  `Box<q32.16>` produz `Box$q32.16`, etc. O nome mangled incorpora o
  `Mangle()` canónico de cada argumento (mesma convenção das funções genéricas).
- Structs genéricas seguem as mesmas regras de visibilidade de módulo:
  `global` pode ser instanciado por qualquer módulo importador; `local` só pelo
  dono ou `friend`. A instanciação cross-module importa o `StructInfo`
  (campos, layout, métodos) para o módulo consumidor.
- Métodos Go-style do template são especializados na instanciação e registados
  como `<mangledStruct>::<method>`.
- Tipos de ponto fixo `qN.S` / `QN.S` são aceites como argumentos genéricos; o
  ponto do scale não é confundido com acesso a membro ou delimitador de
  template (ver desambiguação em [Tipos e Memória](TypesAndMemory.md)).

### 2.3 Variáveis de Seção / Globais

No escopo de seção (nível de módulo):
```emux
// Variável exportada para o linker
global contador : i32 = 0

// Variável privada ao módulo atual (não exportada no objeto COFF/ELF)
local estado_interno : u32 = 100

// Variável global constante imutável (reside em .rdata)
[[const]] global LIMITE : u32 = 1000
```
- Variáveis globais e de seção residem em `.bss` (não inicializadas), `.data` (mutáveis inicializadas) ou `.rdata` (`[[const]]`).

### 2.4 Variáveis de Função / Stack (`local`)

Dentro do corpo de funções, todas as variáveis locais da moldura de pilha (*stack frame*) devem ser declaradas obrigatoriamente com `local` e tipo explícito:
```emux
global Processar(base : i32) i32 {
    local fator : i32 = 2
    local resultado : i32 = base * fator
    return resultado
}
```
- Declarações dentro de funções sempre exigem tipo explícito (`local nome : Tipo = valor`).
- A palavra-chave `global` é **proibida** dentro do corpo de funções.

---

## 3. Controle de Fluxo

### Condicionais (`if` / `else`)
```emux
if (x > 10) {
    // branch verdadeiro
} else if (x == 10) {
    // branch intermediário
} else {
    // branch falso
}
```

### Laços de Repetição (`while` e `for`)

```emux
// Laço while
while (i < 100) {
    i += 1
    if (i == 50) {
        break
    }
}

// Laço for
// O cabeçalho do for aceita uma expressão de inicialização, condição e passo:
local j : i32 = 0
for (j = 0; j < 10; j += 1) {
    if (j == 5) {
        continue
    }
}
```

### Operadores Lógicos e Curto-Circuito
- `&&` e `||` realizam avaliação em curto-circuito (*short-circuit*).
- Operandos lógicos devem ser inteiros ou ponteiros.

---

## 4. Enums

```emux
enum Status : u32 {
    Ok = 0,
    Warn = 1,
    Fail = 2
}

// Com auto-incremento customizado
enum Passo : i32 {
    [[step(2)]]
    A = 10,  // 10
    B,       // 12
    C        // 14
}
```

---

## 5. Structs

```emux
[[packed]]
struct Teste {
    x : u24,
    y : u8
}

global g : Teste

global Start() i32 {
    local s : Teste
    s.x = 5
    s.y = 7
    local t : Teste = s   // copia o bloco
    return s.x + t.y
}
```

- Campos `nome : tipo` separados por vírgula; acesso com `s.campo` (também
  aninhado: `o.inner.b`).
- `[[packed]]` remove o padding; sem ele o alinhamento é natural. `[[align(N)]]`
  força o alinhamento da struct ou de um campo.
- Identidade nominal por omissão; `[[unrestrict]]` aceita equivalência estrutural
  na cópia. Detalhes de layout e lowering em
  [Tipos e Memória](TypesAndMemory.md#3-structs).
- Literais agregados anónimos `{ 5, 7 }` inicializam e atribuem structs pela
  ordem dos campos (`local s : Teste = { 5, 7 }`, `s = { 10, 20 }`), incluindo
  campos struct aninhados (`{ { 3, 4 }, 9 }`). Uma struct global nasce zero e
  recebe os campos em runtime (`g = { 1, 2 }`).
- Visibilidade como nas funções/variáveis: `global struct` (ou `struct` sem
  qualificador) é exportada e resolve-se noutro módulo pelo nome qualificado
  (`Types::Shared`); `local struct` é privada ao módulo e o nome não resolve
  fora dele (`Unknown or invalid type`).
- Passagem e retorno por valor (cópia) para structs e arrays de qualquer
  tamanho: `global Sum(p : Pair) i32`, `global Make() Pair`,
  `global SumVec(v : i32[4]) i32`, `global MakeVec() i32[4]`. O callee fica com
  uma cópia própria; mutar o parâmetro não altera o chamador. Structs até à
  palavra nativa usam um carrier inteiro; structs maiores e arrays usam um
  ponteiro oculto (*byval*/*sret*). `[[dllimport]]` exige um ponteiro.
- Compatibilidade do argumento numa chamada: por omissão segue a cópia (identidade
  nominal, ou equivalência estrutural com `[[unrestrict]]` de qualquer dos lados).
  `[[restrict]]` no parâmetro (`global Strict([[restrict]] p : Pair) i32`) exige o
  tipo nominal exato, rejeitando structs apenas com o mesmo layout e literais
  agregados anónimos. Um agregado `{ .. }` nunca é argumento direto: declare uma
  `local` do tipo e passe-a. Detalhes em
  [Tipos e Memória](TypesAndMemory.md#compatibilidade-em-chamadas-restrict).
- Conversão para buffer: uma struct copia-se para um buffer de tamanho igual ou
  superior (`local buf : B8 = s`, `buf = o.inner`, `local buf : B8 = Make()`),
  expondo o layout em bytes. É uma cópia (o buffer nasce zero e recebe os bytes
  da struct); um alvo menor é erro de compilação. Detalhes em
  [Tipos e Memória](TypesAndMemory.md#conversão-para-buffer).

---

## 6. Atributos da Linguagem (`[[...]]`)

Os atributos personalizam comportamentos do compilador e geração de código:

- `[[const]]`: Declaração imutável colocada na seção `.rdata`.
- `[[volatile]]`: Desabilita dobramento e otimizações agressivas sobre a variável.
- `[[restrict]]`: Força verificação estrita de identidade de tipos no `using`,
  exige `static_cast` explícito para converter um buffer `[[restrict]]` em
  ponteiro (em atribuições/retornos), ou exige identidade nominal exata num
  parâmetro de struct (rejeitando equivalência estrutural e literais anónimos).
  Em buffers, `[[restrict]]` aplica-se à declaração da variável.
- `[[unrestrict]]`: Permite conversão estrutural livre entre tipos semelhantes.
- `[[packed]]`: Numa struct, alinhamento de 1 byte sem padding.
- `[[align(N)]]`: Numa struct ou campo, força o alinhamento a `N` bytes.
- `[[dllimport("dll")]]`: Importa uma função externa de biblioteca compartilhada (ex: `user32`, `kernel32`). O nome antigo `[[import("dll")]]` é erro e indica a migração.
- `[[export]]`: Exporta o símbolo explicitamente para a tabela de exportação do executável.
- `[[cdecl]]`, `[[stdcall]]`, `[[fastcall]]`: Especifica a convenção de chamada nativa.
- `[[frame(on)]]` / `[[frame(off)]]`: Controla a criação de frame de pilha (`on` garante frame estável; `off` proíbe frame em funções folha puras; sem argumento é automático).
- `[[inline(on)]]` / `[[inline(off)]]`: Controla o inlining pelo otimizador de Exir (`-O1+`). `on` autoriza inlining mesmo acima do limite normal de instruções (até 128, desde que o corpo seja inline-able); `off` impede o inlining; sem argumento é automático.

Os atributos aplicam-se a variáveis, funções e enums. Uma seção também aceita
atributos no cabeçalho (`[[const] Main]`, `[[const],[volatile] Main]`), que se
propagam uniformemente às declarações do escopo — ver
[Propriedades da seção](#propriedades-da-seção-atributos-inline). Atributos que
definem um tipo (`[[packed]]`/`[[align]]`/`[[restrict]]`/`[[unrestrict]]`) não se
propagam do escopo para `struct`/`using`.

---

## 7. Comentários e Preprocessador

### Comentários
- **Linha**: `//` — tudo até ao fim da linha é ignorado.
- **Bloco**: `/* ... */` — ignora tudo entre os delimitadores, atravessando linhas.

```emux
// comentário de linha
global Start() i32 {
    /* comentário
       de bloco */
    return 42   // fim de linha
}
```

### Diretivas do preprocessador
As diretivas usam o prefixo `#` (como em C) e são processadas antes da análise sintática:

- `#include "ficheiro.emx"`: inclui outro ficheiro. Procura primeiro na pasta do ficheiro que contém a diretiva e só depois nos caminhos de include do projeto.
- `#define NOME valor`: macro objeto. `#define NOME(a, b) corpo`: macro com parâmetros (semântica C: argumentos expandidos uma vez, sem `#`/`##`, recursão prevenida). O `(` colado ao nome define uma macro com parâmetros; com espaço (`#define X (1+2)`) continua a ser uma macro objeto.
- `#undef NOME`: remove a macro (objeto ou com parâmetros).
- `#if` / `#elif` / `#else` / `#endif`: compilação condicional. `#ifdef` / `#ifndef` / `#elifdef` / `#elifndef` testam definição; `defined(NOME)` está disponível nas condições.

```emux
#ifndef MEU_MODULO
#define MEU_MODULO

#define LIMITE 100
#define SOMA(a, b) (a + b)

#if LIMITE > 50
global Start() i32 {
    return SOMA(20, 22)
}
#endif

#endif
```