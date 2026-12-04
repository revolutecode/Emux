# Módulos

Este documento descreve o modelo de módulos do Emux (ideia 10). A
implementação é incremental; a secção [Estado atual](#estado-atual) separa o
que já funciona do que fica para as fases seguintes.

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
// math_core.ex
[Math]
global Soma(i32 a, i32 b) i32 { return a + b }

// math_more.ex
[Math]
global Dobro(i32 v) i32 { return Soma(v, v) }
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
- Ciclos de import produzem `E0407` com o ciclo completo no diagnóstico.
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
global Sleep(u32 ms) void

// agora
[[dllimport("kernel32")]]
global Sleep(u32 ms) void
```

Usar `[[import(...)]]` produz um erro explícito que indica `[[dllimport]]`.
A migração é textual e não altera a ABI nem o `object_format`.

## 7. Pipeline

O `CompilerDriver` executa:

1. **Descoberta/frontend** — cada ficheiro é pré-processado, tokenizado e
   parseado; cada `[Nome]` torna-se um `SectionNode`.
2. **Agregação** — as secções são agrupadas por nome exato num `Module`
   lógico, que reúne AST, escopos, ficheiros, hashes e dependências.
3. **Semântica** — o grafo de módulos é validado (imports/amigos inexistentes,
   ciclos) e a análise semântica corre por módulo lógico.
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
- Validação do grafo: imports/amigos inexistentes (`E0406`) e ciclos
  (`E0407`), mais `E0202` para símbolos públicos duplicados.
- Módulo de entrada ambíguo: `[Main]` e `[main]` no mesmo projeto produzem um
  erro fatal que pede uma única grafia.

Ainda por fazer (fases seguintes da ideia 10):

- **Enforcement de visibilidade**: exigir `import` para aceder a símbolos de
  outro módulo e `friend` para aceder a `local`. Até lá, o código atual
  compila sem imports explícitos.
- **AttrList**: evolução do `AttrSet` para validação por alvo, valores tipados,
  normalização e imutabilidade após a construção; parser de atributos separado.
- **Interface vs corpo na cache**: mudar só o corpo não invalida consumidores;
  mudar a interface invalida dependentes.
- **Representação explícita completa**: símbolos públicos/privados, externos
  necessários e interface hash por módulo.
- **Projetos como módulos separados**: hoje as dependências são fundidas em
  `sources`; a separação por projeto entra com o grafo de projetos.

## 9. Exemplo completo

```emux
// math.ex
[Math]

global struct Pair {
    x : i32,
    y : i32
}

global Soma(i32 a, i32 b) i32 {
    return a + b
}

// main.ex
[Main]

import Math

global Start() i32 {
    local p : Math::Pair = { 20, 22 }
    return Math::Soma(p.x, p.y)
}
```

Compilar com:

```sh
emux --config project.json
```

com `sources: ["main.ex", "math.ex"]` (qualquer ordem).
