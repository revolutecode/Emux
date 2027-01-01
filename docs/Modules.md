# Módulos

Este documento descreve o modelo de módulos implementado no Emux. A secção
[Estado atual](#estado-atual) resume o que existe.

---

## 1. Identidade

Uma secção `[Nome]` **é** o módulo `Nome`. O nome é a identidade exata e é
case-sensitive:

- `[Math]` e `[math]` são módulos distintos.
- `Math::Soma` e `Math::soma` são símbolos distintos.
- Palavras-chave e atributos continuam case-insensitive (`global`/`Global`,
  `[[dllimport]]`/`[[DllImport]]`).

`[Main]` é o módulo de entrada. A grafia exata é preservada nos símbolos
(`[main]` produz `main::Start`), mas o papel de entrada é reconhecido em
qualquer grafia (`Main`, `main`, `MAIN`). A entrada é a função `Start()` ou
`_Start()` sem parâmetros e com retorno inteiro.

## 2. Agregação multi-ficheiro

Reabrir `[Nome]` acumula declarações no mesmo módulo lógico,
independentemente do ficheiro:

```emux
// math_core.emx
[Math]
global Soma(a : i32, b : i32) i32 { return a + b }

// math_more.emx
[Math]
global Dobro(v : i32) i32 { return Soma(v, v) }
```

As duas declarações vivem em `[Math]` e a compilação produz **um objeto por
módulo**, não por ficheiro. A ordem de `sources` não afeta a resolução.

Um ficheiro pode continuar a ter várias secções; cada uma pertence ao seu
módulo lógico.

## 3. Visibilidade

- `global` define a API pública do módulo. É o que outros módulos podem usar
  por nome qualificado (`Math::Soma`).
- `local` é privado ao módulo. Não resolve fora dele; usar um `local` de outro
  módulo é um erro de visibilidade, não "símbolo desconhecido".
- `local` dentro de uma função continua a ser uma variável de stack.

A privacidade aplica-se a funções, variáveis, structs, enums, usings e tipos.
As regras nominais/estruturais e `[[restrict]]`/`[[unrestrict]]` mantêm-se.

Funções genéricas (templates) seguem a mesma visibilidade: um template
`global` pode ser instanciado por qualquer módulo que o importe; um template
`local` só é instanciável pelo módulo dono ou por `friend`. A instância concreta
é criada no módulo dono e recebe um símbolo próprio (ex.: `Math::Dobro$i32`),
pelo que duas instanciações do mesmo template com tipos diferentes coexistem.

## 3.1. Structs genéricas cross-module

Templates de struct genéricos (`struct Box<T> { ... }`) seguem o mesmo modelo
de visibilidade e instanciação das funções genéricas:

- O template é declarado no módulo dono com `global struct` (ou apenas `struct`
  numa secção pública). É registado no `TemplateAnalysisWorld` partilhado com a
  chave qualificada (`Modulo::Nome`), o `OwnerModule` e a flag de exportação.
- Qualquer módulo que importe o dono pode referenciar o tipo qualificado
  (`BoxMod::Box<i32>`) em declarações de variável, parâmetros, retorno e campos.
- A instanciação concretica (`BoxMod::Box$i32`) é criada pelo analisador dono.
  O `StructInfo` (campos, layout, métodos) e a entrada `ResolvedTypes` são
  importados para o módulo consumidor, preservando o `OwnerModule`.
- A instanciação é cacheada por nome mangled determinístico
  (`Nome$<Mangle(arg1)>$<Mangle(arg2)>...`), igual às funções genéricas, de modo
  que a mesma combinação de argumentos reaproveita a instanciação existente.
- Métodos Go-style declarados no template de struct genérico são
  especializados na instanciação e registados como
  `<mangledStruct>::<method>`, com a assinatura exposta em
  `StructInfo.Methods` para descoberta por chamadores de outros módulos.

Exemplo:

```emux
// box.emx
[BoxMod]

struct Box<T> {
    val : T
    ptr : T*
}

global Wrap<T>(x : T) Box<T> {
    local b : Box<T>
    b.val = x
    b.ptr = &x
    return b
}

// main.emx
[Main]

import BoxMod

global Start() i32 {
    local b : BoxMod::Box<i32>
    b.val = 21
    b.ptr = &b.val
    return b.val
}
```

Para usar um símbolo público de outro módulo é obrigatório declará-lo em
`import`. Sem o import, o símbolo não é distribuído ao módulo consumidor e o
acesso produz `E0231` (módulo não importado). Aceder a um `local` de outro
módulo sem `friend` produz `E0221` (símbolo privado).

## 4. Imports

Sintaxe, dentro da secção:

```emux
[Main]

import Math

global Start() i32 {
    return Math::Soma(20, 22)
}
```

Regras:

- Sem wildcard e sem caminho de ficheiro.
- Importar o mesmo módulo duas vezes é válido (a aresta é única).
- Um import de um módulo inexistente produz `E0406`.
- Um `friend` de um módulo inexistente também produz `E0406`.
- Ciclos de import são **permitidos**: `A` pode importar `B` enquanto `B`
  importa `A`. A resolução é feita sobre o projeto inteiro, pelo que a
  linguagem não precisa de forward declarations.
- Aceder a um símbolo público de um módulo sem o importar produz `E0231`.
- Dois módulos não podem exportar o mesmo símbolo público: o segundo produz
  `E0202`.
- `import` é distinto de `#include`: `#include` continua a inclusão textual e
  não substitui imports.

## 5. Amizade

```emux
[Owner]

local segredo : i32 = 42

friend Helper

[Helper]

import Owner

global Reveal() i32 {
    return Owner::segredo
}
```

`friend Helper` concede a `Helper` acesso aos símbolos `local` de `Owner`. A
amizade é **dirigida**: `Owner` ser amigo de `Helper` não dá a `Owner` acesso
aos `local` de `Helper`. A relação faz parte da interface pública do módulo.

## 6. Atributo nativo: `[[dllimport]]`

O antigo `[[import("dll")]]` colidia com a keyword `import` e foi renomeado:

```emux
// antes
[[import("kernel32")]]
global Sleep(ms : u32) void

// agora
[[dllimport("kernel32")]]
global Sleep(ms : u32) void
```

Usar `[[import(...)]]` produz um erro explícito que indica `[[dllimport]]`.
A migração é textual e não altera a ABI nem o `object_format`.

## 7. Pipeline

O `CompilerDriver` executa:

1. **Descoberta/frontend** — cada ficheiro é pré-processado, tokenizado e
   parseado; cada `[Nome]` torna-se um `SectionNode`.
2. **Agregação** — as secções são agrupadas por nome exato num `Module`
   lógico, que reúne AST, escopos, ficheiros, hashes e dependências.
3. **Semântica** — o grafo de módulos é validado (imports/amigos inexistentes)
   e a análise semântica corre por módulo lógico. Só os símbolos públicos dos
   módulos importados são distribuídos; os `local` chegam apenas a quem foi
   declarado amigo.
4. **Lowering/codegen** — um objeto por módulo; chamadas e globais de outros
   módulos tornam-se externos resolvidos no link.
5. **Link** — resolve os externos e produz o executável/biblioteca.

A cache é por módulo lógico: a chave inclui o hash de todos os ficheiros que
contribuem para o módulo e a interface do projeto.

## 8. Estado atual

Já implementado nesta fase:

- Identidade case-sensitive e `[Main]` híbrido.
- `SectionNode` como nó de primeira classe, dono de declarações, `import` e
  `friend`.
- Sintaxe `import Nome` e `friend Nome` dentro da secção.
- `[[import(...)]]` → erro de migração para `[[dllimport(...)]]`.
- Agregação multi-ficheiro por nome exato e um objeto por módulo.
- Validação do grafo: imports/amigos inexistentes (`E0406`) e `E0202` para
  símbolos públicos duplicados. Ciclos de import são permitidos.
- Módulo de entrada ambíguo: `[Main]` e `[main]` no mesmo projeto produzem um
  erro fatal que pede uma única grafia.
- Enforcement de visibilidade: `import` obrigatório para símbolos públicos de
  outro módulo (`E0231`) e `friend` obrigatório para `local` (`E0221`).
- Amizade dirigida com ligação externa dos `local` acessíveis aos amigos.
- Cache incremental por interface de módulo: mudar só o corpo privado de um módulo recompila apenas esse módulo; mudar a interface pública invalida apenas os consumidores que o importam (e mudanças em `local` invalidam apenas os amigos declarados).
- **`AttrList` imutável com parser dedicado**: o antigo `AttrSet` deu lugar a
  `AttrList` (somente-leitura após a construção) e `AttrListBuilder`. Os valores
  são tipados (`String`/`Int`/`Float`/`Bool`), há validação por alvo
  (`section`, `function`, `variable`, `type`, `struct`, `field`, `parameter`) e
  merge determinístico por localização. O parsing de `[[...]]` vive no
  componente separado `AttrParser`, usado pelo `Parser`.
- **Projetos por tipo (`executable`, `static`, `dynamic`, `interface`)**: o tipo
  canónico `static` (com os aliases `static-library`, `static_library` e
  `library`) produz um arquivo estático (`<base>.a`) apenas com os objetos dos
  módulos; continua a dispensar função de entrada e não inclui o stub
  `emux_entry` nem o runtime numérico, evitando duplicação de símbolos
  `__emux_*`. O tipo `dynamic` é reconhecido mas recusado com "not supported
  yet" até ser implementado. O tipo `interface` designa módulos Emux que são
  injetados no projeto consumidor; só é válido como dependência, pelo que a
  compilação direta produz um erro de configuração explícito.
- **Interop C via `cimport` e variádicas C**: `cimport Mod from "ficheiro.c"`
  traduz declarações C e expõe-nas no módulo Emux (por exemplo
  `Mod::funcao`). Funções C declaradas com `...` são marcadas com
  `FunctionSignature::IsVariadic` e podem ser chamadas em Emux com as
  promoções padrão de C; a ABI variádica x64 está validada em Win64/PE
  (em SysV com `float`/`double` é limitação atual; ver [Variadics.md](Variadics.md)).
- **Limitação de packs homogéneos entre módulos**:
  `FunctionSignature::VariadicElementType` não é incluído em
  `SerializeSignature`/`DeserializeSignature` em `SymbolTable.cpp`, pelo que
  não há garantia de suporte de packs homogéneos `T[...]` entre
  módulos/cache. Ver [Variadics.md](Variadics.md).

## 9. Exemplo completo

```emux
// math.emx
[Math]

global struct Pair {
    x : i32,
    y : i32
}

global Soma(a : i32, b : i32) i32 {
    return a + b
}

// main.emx
[Main]

import Math

global Start() i32 {
    local p : Math::Pair = { 20, 22 }
    return Math::Soma(p.x, p.y)
}
```

Compilar com:

```sh
emux --config project.toml
```

com `sources = ["main.emx", "math.emx"]` (qualquer ordem).

---

## 9. Interop C via `cimport`/`libtcc`

A interop com C permite chamar funções C e usar tipos C diretamente do Emux, sem escrever wrappers manuais. A tradução de headers é feita pela `libtcc` (embutida via `emux::tinycc`) e os símbolos C são expostos no módulo Emux de destino.

### 9.1. `cimport` em seção

A diretiva `cimport` traduz declarações de um ficheiro C e expõe-as no módulo Emux corrente:

```emux
[MeuModulo]

cimport MeuModulo from "minha_biblioteca.h"

global Start() i32 {
    return MeuModulo::funcao_c(42)
}
```

Regras:

- O nome após `cimport` é o módulo Emux onde os símbolos C ficam disponíveis (ex.: `MeuModulo::funcao_c`).
- O caminho do ficheiro é relativo ao ficheiro `.emx` ou ao `include` do projeto.
- `cimport` só pode aparecer dentro de uma secção de módulo.
- O mesmo header pode ser `cimport`ado em múltiplos módulos; a tradução é cacheada pelo caminho canónico do ficheiro.

### 9.2. Operadores de prefixo/sufixo (`rmpx`, `rmsx`, `regex`, `addpx`, `addsx`)

Os símbolos C muitas vezes trazem prefixos/sufixos indesejados. Os operadores permitem renomeá-los na importação:

```emux
[MeuModulo]

cimport MeuModulo from "biblioteca.h"
    rmpx "stbi_"        // remove prefixo "stbi_" do nome
    rmsx "_v2"          // remove sufixo "_v2" do nome
    regex "stb_(.*)" -> "$1"  // substituição por expressão regular
    addpx "mymod_"      // adiciona prefixo "mymod_" ao nome
    addsx "_ext"        // adiciona sufixo "_ext" ao nome
```

- `rmpx <texto>`: remove o prefixo `<texto>` do início de cada símbolo.
- `rmsx <texto>`: remove o sufixo `<texto>` do final de cada símbolo.
- `regex <padrao> -> <substituicao>`: aplica substituição por regex nos nomes.
- `addpx <texto>`: prefixa `<texto>` a cada símbolo.
- `addsx <texto>`: sufixa `<texto>` a cada símbolo.

A ordem de aplicação segue a ordem de declaração na diretiva `cimport`.

### 9.3. Renomeação com escopo (`from … to …`)

Permite renomear símbolos com duração de escopo limitado (bloco, módulo ou ficheiro). Pode ser usada em qualquer escopo:

```emux
[MeuModulo]

cimport MeuModulo from "biblioteca.h"

from MeuModulo::funcao_antiga to MeuModulo::funcao_nova

global Start() i32 {
    return MeuModulo::funcao_nova(10)
}
```

Sintaxe completa:

- `from <origem>` — apenas a origem (útil para criar um alias de curto prazo).
- `from <origem> to <destino>` — renomeia `<origem>` para `<destino>`.
- `from <origem> to <destino> <op> <valor>` — renomeia e aplica um operador ao destino para formar o alias visível. O operador é opcional.

Operadores aplicáveis ao destino (mesmos do `cimport`):

- `rmpx <texto>`: remove o prefixo `<texto>` do início do destino.
- `rmsx <texto>`: remove o sufixo `<texto>` do final do destino.
- `regex <padrao> -> <substituicao>`: aplica substituição por regex no destino.
- `addpx <texto>`: prefixa `<texto>` ao destino.
- `addsx <texto>`: sufixa `<texto>` ao destino.

A renomeação é válida apenas no escopo onde é declarada e não vaza para outros módulos.

### 9.4. Ficheiros `.c` diretamente em `sources`

Ficheiros C podem ser listados diretamente em `sources` do `project.toml` e são compilados com `libtcc`:

```toml
[project]
name = "meu_projeto"
type = "executable"
sources = ["main.emx", "biblioteca.c"]

[build]
target = "x86_64-windows-pe"
```

`build.target` usa os triplos canónicos `x86_64-windows-pe`,
`x86-windows-pe`, `x86_64-linux-elf` e `x86-linux-elf` (atalhos `pe`/`elf`
para x86_64 e aliases de arquitetura como `x64`/`i386`). O campo legado
`build.arch` (`"64"`/`"32"`) continua aceite e combinado com `build.target`
desde que selecione a mesma arquitetura. `build.linker` só aceita `"builtin"` e
`build.generator` só aceita `"asmjit"`; valores antigos (`gcc`, `tcc`, `nasm`)
falham com diagnóstico explícito.

### 9.5. Exir V3.1: ponteiros de função e variádicas C

O Exir V3.1 suporta:

- `callptr`: chamada indireta através de ponteiro de função.
- `addr`: endereço de uma função C.
- Ponteiros de função: `^(args) tipo` (ex.: `^(i32, i32) i32`).
- Arrays de ponteiros de função: `(^(args) tipo)[N]`.

Funções C variádicas (`...`) são marcadas com `FunctionSignature::IsVariadic` e podem ser chamadas em Emux com as promoções padrão de C. A ABI variádica x64 está validada em Win64/PE (SysV com `float`/`double` é limitação atual; ver [Variadics.md](Variadics.md)).

### 9.6. Structs compatíveis com C

Structs com layout natural são compatíveis com C:

- `byval`/`sret` para passagem e retorno por valor.
- Enums C são mapeados para `i32`.
- O layout da struct em Emux corresponde ao layout C natural (sem vtable, sem ponteiros ocultos).

### 9.7. Códigos de erro

- `E0406`: módulo ou header inexistente em `cimport`/`friend`.
- `E0202`: símbolo público duplicado entre dois módulos.
- `E0231`: aceder a símbolo público de módulo não importado.
- `E0221`: aceder a símbolo `local` de outro módulo sem `friend`.

### 9.8. Limitações conhecidas

- `FunctionSignature::VariadicElementType` não está incluído em `SerializeSignature`/`DeserializeSignature` (`SymbolTable.cpp`), pelo que packs homogéneos `T[...]` não têm garantia de suporte entre módulos/cache (ver [Variadics.md](Variadics.md)).
- Em SysV (Linux) com `float`/`double` em variádicas há limitação atual; Win64/PE está validado.

--- 

## 10. Exemplo completo
