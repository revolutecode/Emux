# Emux

> *"Compile what you want, where you want."*

Emux é uma linguagem de programação de sistemas e médio nível (situada estrategicamente entre Assembly e C++), focada em emulação, controle fino de memória, compilação estática ultra-rápida e desenvolvimento de sistemas operacionais.

---

## Destaques

- **Zero Runtime Bloat**: Não há coletor de lixo, runtimes ocultos, tabelas de exceção ou RTTI. O código gerado é puro código de máquina nativo.
- **Buffers com Bounds-Checking em Tempo de Compilação**: Tipos de blocos estáticos (`bN` / `BN`) com views de fatiamento (`+ K`) e truncamento de cauda (`- K`) verificados 100% estaticamente em tempo de compilação sem overhead de execução.
- **Tipagem Flexível e Precisa**: Suporte a inteiros de largura arbitrária (de `u1` até `UINT32_MAX` bits, ex: `uN`/`iN` em bits ou `UN`/`IN` em bytes), ponto fixo (`q<bits>.<scale>` em bits ou `Q<bytes>.<scale>` em bytes), floats, e distinção de tipos por identidade nominal ou estrutural (`[[restrict]]` / `[[unrestrict]]`).
- **Structs com Layout Controlado**: Agregados nomeados (`struct`) com campos tipados, acesso `s.campo` (incl. aninhado), literais agregados `{ 10, 20 }`, alinhamento natural ou `[[packed]]` sem padding, `[[align(N)]]` por struct/campo, identidade nominal ou estrutural (`[[unrestrict]]`), visibilidade `global`/`local` (privada ao módulo) e passagem/retorno por valor (cópia) de structs e arrays de qualquer tamanho. Uma struct converte-se para um buffer de tamanho igual ou superior (`local buf : B8 = s`), expondo o layout em bytes por cópia. O layout é calculado em comptime e a struct reusa o caminho de blocos, sem custo de runtime.
- **Concorrência Nativa**: Operações atómicas (`atomic<T>` com `.exchange()` RMW real via `xchg`/`cmpxchg8b` e `.cas()`), threads de sistema com `thread f(args)` e `future<T>` (`.join()`/`.try_join(timeout)`), incluindo resultados/argumentos agregados e escalares largos por ponteiro oculto com limpeza do estado no join, mutexes com `lock`/`unlock` e `yield` não-bloqueante, com runtime injectado por módulo. Ver [`docs/Concurrency.md`](docs/Concurrency.md).
- **Arquitetura de Compilação Moderna**: Pipeline baseado em Representação Intermediária (Exir), otimizador de passes e backends dedicados para `x86` e `x86_64` (via AsmJit nativo ou emissão NASM, com SSE2 nativo para `f32`/`f64`).
- **Cache Incremental Acelerado**: Recompilação apenas dos módulos alterados via arquivos `.emo` com invalidação automática de cache baseada em assinaturas de tipos e flags.
- **Biblioteca Padrão Unificada (`std::`)**: Módulos unificados sob um único namespace com operações de E/S, memória, texto, caminhos e arquivos.
- **Módulos Reais por Secção**: cada `[Nome]` é um módulo com identidade exata (case-sensitive). Reabrir `[Nome]` em vários ficheiros acumula declarações e produz um objeto por módulo; `import Nome` e `friend Nome` declaram dependências e o grafo é validado (módulos inexistentes e símbolos públicos duplicados; ciclos de import são permitidos). Ver `docs/Modules.md`.

---

## Compilação e Uso

### Compilar o Compilador (fonte)

O build usa CMake Presets (Ninja + GCC). O preset `release` compila com
`-Werror` e deixa o binário em `build/release/`:

```bash
cmake --preset release
cmake --build --preset fast
```

Presets disponíveis: `release` (build preset `fast`), `debug` (`fast-debug`)
e `sanitize` (ASan/UBSan, Linux). Os build presets fixam `jobs: 4`.

### Linha de Comando Rápida

```bash
# Compilar para x86_64 (padrão)
./emux arquivo.emx -o output

# Compilar para x86 (32 bits)
./emux arquivo.emx -a x86 -o output

# Otimizar: -O1 (passes sobre a Exir) ou -O2 (idem + peephole de registos); padrão -O0
./emux arquivo.emx -o output -O 2

# Inspecionar a AST e a Exir (antes e depois da otimização)
./emux arquivo.emx -o output --dump-ast --dump-exir

# Escolher o subsistema PE (console ou windows)
./emux arquivo.emx -o output -s windows

# Exigir ';' no fim de cada instrução (padrão: opcional)
./emux arquivo.emx -o output --semicolons required

# Usar o linker TinyCC integrado (objetos ELF; padrão: gcc com objetos COFF)
./emux arquivo.emx -o output --linker tcc

# Usar o linker próprio PE32+ com runtime embutido (sem gcc/nasm/tcc)
./emux arquivo.emx -o output --linker builtin

# Cross-compile para um executável ELF64 x86_64 (linker próprio)
./emux arquivo.emx -o output --linker builtin --target elf

# Usar o generator AsmJit (COFF x64 com gcc, ELF64 com tcc/ELF; padrão: NASM)
./emux arquivo.emx -o output --generator asmjit
```

O linker TinyCC lê os seus headers, import libs e `alloca.S` de `libs/tcc`,
copiado para junto do `emux.exe` no build e no pacote de release. Cobre PE
x86_64; o default continua `gcc`.

O linker `builtin` liga objetos COFF e escreve PE32+ diretamente, com o runtime
numérico embutido no executável. Com `--target elf` lê objetos ELF64 e escreve
um executável ELF64 (`ET_EXEC`) x86_64. Nenhum destes caminhos invoca `nasm`,
`gcc`, `ld` ou `libtcc`.

O generator AsmJit emite código de máquina sem texto NASM. O lowering tem
paridade com o NASM na suite de testes: inteiros escalares e largos (>64 bits),
ponteiros, floats, ponto fixo, decimal, bigint, branches, chamadas, globais,
strings, `memcpy`/`memset`/`memcmp`, `trap`, atómicas e threads/futures. O
formato do objeto acompanha o linker: COFF x64 no caminho `gcc`, ELF64 no
caminho `tcc` ou `--target elf`.
`--arch x86 --generator asmjit` emite COFF i386 para o linker `gcc`.

### Projetos Multi-Arquivo (`project.toml`)

Para iniciar um novo projeto com `project.toml` e um programa Hello World:
```bash
./emux init meu_projeto
```

Estrutura gerada em `project.toml`:

```toml
[project]
name = "app"
type = "executable"
include = ["."]
sources = ["main.emx"]

[build]
arch = "64"
output = "build/app"
jobs = 4
subsystem = "console"
semicolons = "optional"
optimize = 2
```

Para compilar o projeto (usa `./project.toml` por padrão; `project.toml` é obrigatório no modo de projeto):
```bash
./emux
# ou explicitamente:
./emux --config caminho/project.toml
```

Tipos de projeto (`project.type`):
- `executable` (omissão): produz um executável e exige a função de entrada.
- `static`: produz um arquivo estático `<base>.a` com os objetos dos módulos,
  sem stub de entrada nem runtime. Os nomes antigos `static-library`,
  `static_library` e `library` continuam aceites como alias.
- `dynamic`: reservado para bibliotecas dinâmicas; por agora é recusado com um
  diagnóstico explícito ("not supported yet").
- `interface`: módulos Emux injetados no consumidor (usado pelo runtime). Só
  faz sentido como dependência; compilar um projeto `interface` diretamente é
  um erro de configuração.

---

## Exemplo de Código

```emux
[Main]

// Declaração global de um buffer imutável de 14 bytes
[[const]] global mensagem : B14 = "Hello, Emux!\n"

global Start() i32 {
    // Fatiamento estático e leitura: avança 7 bytes para ler o caractere 'E' (ASCII 69)
    local retorno : i32 = (mensagem + 7)[0]

    return retorno
}
```

---

## Correções e Estabilidade

- `#elif` decide corretamente depois de um `#if` falso, incluindo cadeias múltiplas e blocos aninhados.
- Ficheiros UTF-8 com BOM são aceites; o BOM é descartado antes da análise, sem desalinhar offsets.
- `exir { ... }` continua a ser reconhecido, mas falha com diagnóstico explícito enquanto a emissão de Exir crua não estiver implementada.
- Conversões implícitas entre inteiro e ponteiro exigem cast explícito (exceto o ponteiro nulo `0`); mudanças de sinal na mesma largura exigem `static_cast`, mas constantes que cabem no alvo continuam aceites.
- `#include` procura primeiro na pasta do ficheiro que contém a diretiva e só depois nos caminhos de include do projeto, permitindo includes aninhados.
- `#define NOME(a, b) corpo` cria macros com parâmetros (semântica C: argumentos expandidos uma vez, sem `#`/`##`, recursão prevenida). O `(` colado ao nome define uma macro com parâmetros; com espaço (`#define X (1+2)`) continua a ser uma macro objeto. `#undef`, `defined`, `#ifdef` e `#include` cobrem ambos os tipos.
- Comentários `//` (linha) e `/* ... */` (bloco); diretivas do preprocessador com prefixo `#` (`#include`, `#define`, `#if`, etc.), alinhado com a convenção de C.
- O hash de interface inclui a convenção de chamada e a restrição dos parâmetros; mudar a ABI invalida os módulos que chamam a função.
- O sidecar `.exir` anota cada instrução com a linha de origem (`; !dbg line N`).
- Buffers `bN`/`BN` são donos da memória e não decaem para `u8*`: literais de string são buffers com exatamente N bytes (sem NUL, `"io"` é `B2`); atribuições, argumentos e retornos copiam a região (`*b` foi removido, use `b[i]` ou `(b + K)[0]`); `&b` dá um ponteiro de buffer `bN*` explícito; parâmetros `b(auto)` inferem o tamanho de cada argumento independentemente; na STD, quem escreve recebe `u8*`, quem só lê recebe `b(auto)`, e `std::Newline` é `B2`.
- STD trata `INT64_MIN` em `abs`/`itoa`/`print_int`, preserva o separador de `path::join` e copia/preenche/compara memória por palavras de 8 bytes.
- Divisão inteira por zero e o overflow `MIN / -1` terminam num trap explícito (`ud2`) nos dois backends, em vez de um SIGFPE silencioso; divisor zero conhecido em comptime é erro de compilação. Um `local`/frame que exceda 256 KiB é diagnosticado em comptime, com o mesmo limite em x86 e x64.
- O preset `release` compila com `-Werror` e o CI corre o front-end com ASan/UBSan num job Linux.
- Otimização em duas camadas: `-O1+` corre o `ExirOptimizer` sobre a IR tipada, depois do `Lowering` e antes do `Generator` (folding e propagação de constantes, *strength reduction*, forwarding de slots locais, simplificação de CFG, DCE de instruções e locais, inlining com `[[inline(on)]]`/`[[inline(off)]]`, e poda de funções/imports externos não usados); `-O2` acrescenta o `NasmPeephole` sobre o assembly (forwarding store→load, eliminação de `mov reg,reg` e `lea` redundantes). `-O0` mantém o código byte a byte. O codegen só aloca slots de stack para os locais realmente referenciados na Exir.
- `struct` com campos nomeados e acesso `s.campo` (incl. aninhado): layout `[[packed]]`/natural (compatível com C: alinhamento igual ao maior campo, sem piso de palavra nativa)/`[[align(N)]]` calculado em comptime, cópia por bloco e identidade nominal ou estrutural (`[[unrestrict]]`). Structs com nomes distintos são tipos distintos; a atribuição direta entre elas é erro. Literais agregados anónimos `{ 10, 20 }` inicializam e atribuem structs pela ordem dos campos (incl. campos struct aninhados); uma struct global nasce zero e recebe os campos em runtime. Visibilidade `global`/`local`: `local struct` é privada ao módulo (o nome não resolve fora dele); `global struct` ou `struct` sem qualificador é exportada e resolve-se cross-module pelo nome qualificado (`Types::Shared`). Structs e arrays tipados (`T[N]`) passam e retornam por valor (cópia própria no callee) em qualquer tamanho: na ABI C/Win64, structs de tamanho potência de dois até à palavra nativa (1, 2, 4 ou 8 bytes em x86_64; 1, 2 ou 4 em x86) viajam em registos e as restantes/arrays usam um ponteiro oculto (*byval*/*sret* com retorno em `rax`). Na chamada, o argumento segue a mesma compatibilidade da cópia (nominal, ou estrutural com `[[unrestrict]]`); `[[restrict]]` no parâmetro exige o tipo nominal exato, rejeitando structs apenas com o mesmo layout e literais anónimos. Uma struct converte-se para um buffer de tamanho igual ou superior por cópia (`local buf : B8 = s`, `buf = o.inner`, `local buf : B8 = Make()`), expondo o layout em bytes (incl. padding); um alvo menor é erro de compilação e os bytes restantes ficam a zero. Lowering para `addr + offset` sobre o caminho de blocos existente, nos dois backends.
- Cada palavra-chave tem um valor próprio em `TokenType`; o parser compara tipos em vez de textos e `func`/`var` foram removidos (`global`/`local` são a única sintaxe). Atribuições têm sempre um alvo lvalue único (`VariableCall`, `Index`, `MemberAccess` ou deref), declarações `global`/`local` partilham `DeclarationNode` com `StorageClass`, e corpos de controlo são `BlockNode`, eliminando as flags e vetores duplicados da AST antiga.
- Propriedades de seção: o cabeçalho `[nome]` aceita atributos inline com sintaxe de vírgula (`[[const] Main]`, `[[const],[volatile] Main]`), equivalentes a `[[attr]]` numa linha anterior. Os atributos do escopo propagam-se uniformemente às variáveis, funções e enums desse escopo (ex.: `[[const] Main]` torna todas as globais imutáveis). Atributos que definem um tipo (`[[packed]]`/`[[align]]`/`[[restrict]]`/`[[unrestrict]]`) não se propagam do escopo para `struct`/`using`, para não alterar silenciosamente todos os tipos.

---

## Documentação Completa

Para guias aprofundados sobre a linguagem e sua arquitetura interna, consulte a pasta [`docs/`](docs/):

- 📖 **[Sintaxe e Controle de Fluxo](docs/SyntaxAndFlow.md)**: Seções, visibilidade `global`/`local`, `if`/`else`, `for`, `while`, enums e atributos.
- 🧱 **[Tipos e Gerenciamento de Memória](docs/TypesAndMemory.md)**: Tipos primitivos, blocos `bN`/`BN`, fatiamento (`+`/`-`), structs, arrays `T[N]`/`T[auto]`, ponteiros crus e mutabilidade `[[const]]`.
- 🧩 **[Módulos](docs/Modules.md)**: Secções `[Nome]`, `import`, `friend`, `cimport`, projetos `project.toml` e resolução cross-module.
- 🎯 **[Ponteiros de Função](docs/FunctionPointers.md)**: Sintaxe `^(args) tipo`, arrays `(^(args) tipo)[N]`, `&função` e chamadas indiretas.
- 📦 **[Variádicas](docs/Variadics.md)**: Packs homogéneos `T[...]`, packs por padrão (`auto[...]`, alternâncias) com repasse `args...`, `.length` em VLAs e interop C variádica via `cimport`.
- 🧵 **[Concorrência](docs/Concurrency.md)**: `atomic<T>`, `thread`/`future<T>`, `lock`/`unlock`, `yield` e o contrato dos helpers de runtime.
- ⚙️ **[Especificação da Exir v3.1](docs/ExirV3.md)**: Gramática oficial, tipos próprios do IR, controle de fluxo por blocos básicos (CFG) e catálogo completo de instruções intermediárias.
- 🗂️ **[Decisões de Implementação](docs/Decisions.md)**: Arquivo cronológico das decisões, incluindo adiamentos, movido de `Ideias.txt` conforme as regras de ideias.
- 🏷️ **[Política de Versionamento](VERSIONING.md)**: Como o versionamento SemVer e o contrato `object_format` são gerenciados.

---

## Licença

O compilador Emux é distribuído sob a licença **GNU General Public License v3.0 (GPLv3)**. Consulte o arquivo [`LICENSE`](LICENSE) para o texto integral.

As dependências de terceiros incluídas em `third_party/` (AsmJit — Zlib, cxxopts — MIT, nlohmann/json — MIT, e TinyCC/libtcc — LGPL v2.1 com modificações devidamente assinaladas) estão documentadas em [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
