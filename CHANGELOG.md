# CHANGELOG

Todas as alterações notáveis neste projeto serão documentadas neste ficheiro.

O formato baseia-se em [Keep a Changelog](https://keepachangelog.com/pt-BR/1.0.0/),
e este projeto adere ao [Versionamento Semântico](https://semver.org/lang/pt-BR/).

---

## [Unreleased]

### Adicionado
- **Inferência implícita de largura em assinaturas (`i(auto)`/`u(auto)`/...)**: funções cuja assinatura usa classes de largura livre passam a ser templates implícitos, inferidos no call site: a classe pedida (`i`/`u`/`f`/`q`/`b`) e a largura do argumento escolhem a instância, promovendo para a maior largura quando a mesma classe ocorre várias vezes. Não é preciso escrever `<T>`. Os clones concretos usam nomes mangled por classe (ex.: `std::abs$i64`) e a declaração genérica não gera código. Novo teste `exec_implicit` (`-O0`/`-O2`).
- **Escalares largos em parâmetros e retornos**: inteiros, float e ponto fixo com mais de 64 bits deixam de ser recusados em funções internas. Na ABI interna viajam pelo mesmo ponteiro oculto dos agregados grandes (*byval* nos parâmetros, *sret* no retorno), com o chamador a materializar o argumento na largura declarada e o retorno convertido antes da cópia. `[[dllimport]]` continua a recusar wide/float/fixed. `exec_wide` ganhou `wide_param_return`, `wide_scalar_abi_mixed` e `wide_signed_compare`.
- **Tipos de projeto explícitos (Fase 3.1 da ideia 11)**: `project.type` passa a ter quatro valores canónicos — `executable`, `static`, `dynamic` e `interface`. `static` substitui o antigo `library` como nome canónico (os aliases `static-library`, `static_library` e `library` continuam aceites) e mantém o comportamento anterior: `<base>.a` sem entrada nem runtime. `dynamic` é registado mas recusado com um diagnóstico explícito ("not supported yet"); `interface` designa módulos Emux injetados no consumidor e só é válido como dependência, pelo que a compilação direta falha com erro de configuração. As dependências também validam o tipo antes de fundir as fontes. Novos testes `project_static_library_alias`, `err_project_dynamic` e `err_project_interface_direct`; a suite passa a 94/94.
- **Agregados por valor de qualquer tamanho (Fase 2 da ideia 14)**: structs acima da palavra nativa e arrays tipados `T[N]` passam a ser aceites em parâmetros e retornos por valor. Structs até à palavra mantêm o carrier inteiro; os restantes agregados usam um ponteiro oculto: o chamador passa uma cópia própria (*byval*) e o retorno usa uma região do chamador (*sret*), com o callee a copiar para ela antes de `ret void`. `local v : i32[4] = MakeVec()`, `SumArr(MakeArr(1))` e structs de qualquer tamanho funcionam; mutações no callee não chegam ao chamador. `[[dllimport]]` continua a rejeitar agregados por valor. Novo teste `exec_struct_large` (exit 237, `-O0`/`-O2`); a suite passa a 91 entradas.
- **Metaprogramação genérica por funções (templates)**: funções podem ser parametrizadas por tipos com `Nome<T, ...>(...)`. Cada chamada com tipos concretos gera uma instância monomorfizada no módulo dono, com símbolo próprio (`Modulo::Nome$i32`; ponteiros, arrays, blocos e tipos nominais são codificados por `Type::Mangle`). Suporta vários parâmetros de tipo, `T`, `T*` e `T[N]`, instanciação a partir de outros módulos (a assinatura concreta é copiada para o chamador) e chamadas entre templates (fila de instanciação consumida em rondas). A declaração genérica não gera código; só as instâncias são analisadas e traduzidas. Novos testes `exec_generic_simple`, `exec_generic_multi` e `project_generic`; a suite passa a 89 testes.
- **`AttrList` imutável e bibliotecas estáticas (fase final da ideia 10)**: o `AttrSet` foi substituído por `AttrList` (somente-leitura após construção) + `AttrListBuilder`, com valores tipados (`String`/`Int`/`Float`/`Bool`), merge determinístico por localização e validação por alvo (`section`, `function`, `variable`, `type`, `struct`, `field`, `parameter`). O parsing de `[[...]]` passa a viver no componente dedicado `AttrParser`. Projetos com `type: "library"` deixam de exigir função de entrada e produzem `<base>.a` com apenas os objetos dos módulos (sem stub `emux_entry` nem runtime numérico), evitando duplicação de símbolos `__emux_*`. Novo tipo de teste `build` valida a geração do arquivo estático; a suite passa a 77/77.
- **Cache incremental por interface de módulo (fase 3 da ideia 10)**: `ComputeModuleInterfaces` calcula `InterfaceHash` (API pública + `FriendDeclarations`) e `FriendInterfaceHash` por módulo lógico; `PopulateModuleCacheMetadata` inclui apenas os hashes dos módulos efetivamente importados (`ImportedModules`) e amigos (`FriendModules`). Alterar o corpo privado de um módulo recompila apenas esse módulo; alterar a interface pública invalida apenas os consumidores diretos.
- **Visibilidade entre módulos, amizade dirigida e ciclos (fase 2 da ideia 10)**: `import` passa a ser obrigatório para aceder a símbolos públicos de outro módulo (`E0231` quando falta o `import`), enquanto `local` exige `friend` explícito do módulo proprietário (`E0221` sem amizade). A amizade é dirigida e promove apenas os `local` necessários para ligação externa. Ciclos de import entre módulos (`A` importa `B` e `B` importa `A`) passam a ser permitidos. STD (`std/io.emx`, `std/file.emx`, `std/mem.emx`) e todos os testes/exemplos migrados (`76/76`, incluindo `project_modules_circular` e `project_modules_friend`; `tests/multifile/stl*` renomeados para `std*`).
- **Módulos reais a partir das secções (fase 1 da ideia 10)**: `[Nome]` passa a ser a identidade de um módulo lógico. Reabrir `[Nome]` em ficheiros diferentes acumula declarações no mesmo módulo e a compilação produz **um objeto por módulo**. Novo `SectionNode` como nó de primeira classe (dono das declarações, `import` e `friend`), sintaxe `import Nome` e `friend Nome` dentro da secção, e validação do grafo de módulos: imports/amigos inexistentes (`E0406`) e ciclos de import (`E0407`). A identidade de módulos e símbolos passa a ser case-sensitive (`[Math]` ≠ `[math]`, `Math::Soma` ≠ `Math::soma`); `[Main]` continua a ser a entrada em qualquer grafia, preservando a grafia escrita nos símbolos. Documentação em `docs/Modules.md`.

### Corrigido
- **Comparação de inteiros largos com sinal**: o helper `__emux_wcmp` do gerador NASM ignorava o parâmetro de sinal e comparava sempre como unsigned, pelo que `i128 < 0`/`>= 0` respondia ao contrário quando o byte de topo tinha o bit `0x80`. Passa a decidir pelo bit de sinal antes da ordem unsigned (igual ao runtime C); `runtime/numeric_rt.emx` acompanha.
- **Retorno *sret* de escalar largo**: o `memcpy` usava o temporário do valor tal como chegava (por exemplo um literal `i72` ou uma região larga) em vez de o converter para o tipo declarado e passar o endereço do slot. Corrigido no `Lowering` (`AddressOfValue` + `Coerce` antes da cópia), eliminando access violations em retornos `u128`/`i128`.
- **Argumentos 5.º+ na ABI x64 (NASM)**: o gerador NASM escrevia os argumentos de pilha em `[rsp + m_FrameSize + 32 + ...]` em vez de `[rsp + 32 + ...]`, depois do `sub rsp, reserved`; a partir do 5.º argumento lia/escrevia a posição errada. Corrigido no `X64Generator` (o AsmJit já usava o deslocamento correto). Era a causa do `CreateFileA` inválido e do access violation em `project_std_io`.
- **Merge de atributos perdia valores**: `AttrList` inicializava todas as localizações com `Line = 1` (o `default` de `SourceLocation`), pelo que a condição de merge nunca copiava valores de `[[align(N)]]`, `[[step(X)]]` e `[[export("...")]]`. As localizações passam a usar `Line = 0` como sentinela de "não definida" e o merge é determinístico; corrige `exec_struct_core`, `exec_enum`, `err_enum` e `err_misc` (`E0403`).
- **Símbolos `__emux_*` duplicados e traps de divisão**: correções no runtime numérico fazem `exec_float`/`exec_decimal` deixar de rebentar e repõem o trap `UD2` em `fixed_divzero_trap_ud2`.

### Alterado
- **`object_format` sobe para `22` (era `21`)**: a ABI gerada para parâmetros/retornos de escalares >64 bits mudou (ponteiro oculto *byval*/*sret*) e o helper de comparação larga com sinal mudou de semântica, gatilhos previstos em `VERSIONING.md` §4. A gramática da Exir e o layout do `.emo` não mudam.
- **`std/math.emx` reescrito com metaprogramação**: `abs`, `min`, `max`, `clamp`, `sign`, `pow`, `sqrt`, `gcd` (recursivo) e `lcm` usam `i(auto)`/`u(auto)` e herdam a largura do argumento; `abs` deixa de ter o caso especial de `INT64_MIN` (em complemento de dois, `-INT_MIN == INT_MIN` em qualquer largura).
- **`object_format` sobe para `21` (era `20`)**: a ABI gerada para parâmetros/retornos de agregados mudou (ponteiro oculto *byval*/*sret* para structs maiores que a palavra nativa e arrays tipados), um gatilho de bump previsto em `VERSIONING.md` §4. A gramática da Exir e o layout do `.emo` não mudam.
- **Exir v3.1: tipos próprios e independência do frontend**: a IR deixa de incluir `Emux/Compiler/Type/Type.hpp` e passa a usar `Emux::Exir::Type` (`void`, `uN`, `iN`, `fN`, `qN.s`, `T*`), sem tipos nominais, arrays nem blocos `bN`/`BN`. Structs, arrays e buffers são regiões de memória (`u8*`) e o tamanho real vive em `LocalSlot::ByteSize`/`Global::ByteSize`. `ptrtoint`/`inttoptr` desaparecem; ponteiro↔inteiro passa a ser `bitcast`. Sem alteração da gramática Emux, da ABI ou do `object_format` (20).
- **`[[import("dll")]]` renomeado para `[[dllimport("dll")]]`**: a keyword `import` passa a ser reservada para módulos Emux. O nome antigo produz um erro explícito com a migração; a ABI e o `object_format` (20) não mudam. Toda a STD, testes e documentação foram migrados.

### Alterado
- **Um único `Module` e nomes coerentes no pipeline**: `BuildModule` passa a `Emux::Module` e a IR (`Exir::Module`) passa a `Exir::Ir`, vivendo por valor em `Module::Ir` (`IrText` para a forma textual). `CompilerContext` passa a `FrontendContext`; a pasta `Builder/` passa a `Lowering/` (`IRContext` → `LoweringContext`, `IRExpressionBuilder` → `ExpressionLowering`) e `Lowering::Lower(Module&)` escreve diretamente na IR. Sem alteração da gramática Exir, do layout do `.emo`, da ABI ou do `object_format` (20).

---

## [0.9.0] - 2026-12-03

### Adicionado
- **Cross-compile ELF64 no `BuiltinLinker` (fase 5 da ideia 9)**: adicionados `ElfReader`, opção `--target pe|elf` (`TargetFormat`) e `LinkElf64` no `BuiltinLinker`, permitindo ligar objetos ELF64 (`--generator asmjit` ou `nasm`) num executável `ELF64 ET_EXEC` x86_64 diretamente no Windows com stub `_start`/`emux_entry` (`syscall` `SYS_exit`) sem depender de ferramentas externas.
- **Linker próprio PE32+ e runtime embutido (fase 5 da ideia 9)**: novo `BuiltinLinker` (`--linker builtin`) com `CoffReader` liga objetos COFF x86_64 e escreve executáveis PE32+ diretamente (secções `.text`/`.rdata`/`.data`/`.bss`/`.idata`, thunks IAT a partir dos `.def`, stub `emux_entry` em COFF e runtime numérico `emux_rt.c` pré-compilado/embutido em `RuntimeObject.hpp` durante o build do `emux`), passando 71/71 com `--generator asmjit --linker builtin` sem depender de `nasm`, `gcc` ou `libtcc` em tempo de compilação/ligação.
- **Backend AsmJit x86 32 bits (fase 4 da ideia 9)**: novo `AsmJitX86Generator` emite objetos COFF i386 diretamente (`CoffMachine::I386`, relocações `Direct32` e `I386Relative32` no `CoffWriter`), com suporte a `cdecl`/`stdcall`/`fastcall`, operações de 64 bits (`__emux_udiv64`/`__emux_idiv64` emitidos em `.text` com `__emux_rem64` em `.bss`), sub-byte, `memcpy`/`memset`/`memcmp`, `gep`, `trap` e seleção automática em `CompilerDriver` para `--arch x86 --generator asmjit` (com `--linker gcc`).
- **Objetos ELF no AsmJit (fase 4 da ideia 9)**: novo `ElfWriter` produz objetos ELF64 relocáveis x86_64 com `.text`, `.data`, `.rodata` e `.bss`, `symtab`/`strtab` e relocações `R_X86_64_64`/`R_X86_64_PC32`. O `AsmJitX64Generator` deixa de estar preso ao COFF: escolhe o formato pelo linker (`gcc` → COFF, `tcc` → ELF) através de `IGenerator::SetObjectFormat`, e `--generator asmjit --linker tcc` deixa de ser rejeitado. O formato é plumbing do driver, não descoberto pelo backend. As quatro combinações generator/linker (NASM/AsmJit × gcc/tcc) passam 71/71; o smoke test cobre o AsmJit com os dois linkers. O libtcc continua single-target (PE no Windows), pelo que o cross-compile para executáveis ELF e o gerador x86 de 32 bits ficam para a fase 5.
- **Paridade AsmJit com o NASM (fase 3 da ideia 9)**: o `AsmJitX64Generator` passou a cobrir todo o lowering que faltava — floats (incluindo negação e conversões), ponto fixo, decimal, bigint, inteiros largos (>64 bits) com load/store, aritmética, shifts, comparações, casts e conversões — e o caminho `--generator asmjit` passa 71/71, igual ao NASM. As rotinas multi-limb `__emux_w*` (`wcopy`, `wadd`, `wsub`, `wmul`, `wand`, `wor`, `wxor`, `wneg`, `wnot`, `wshl`, `wshr`, `wsar`, `wcmp`, `wudiv`, `wurem`, `wsdiv`, `wsrem`) passam também a existir no runtime numérico em C, com a mesma ABI, para o backend AsmJit as chamar; o NASM continua a emitir as suas versões locais. Divisão por zero e `MIN / -1` continuam a terminar em `ud2`. O NASM continua o default.
- **Generator AsmJit x64 e escritor COFF (fase 2 da ideia 9)**: o AsmJit passou a ser vendorizado em `third_party/asmjit` (estático, sem JIT, builder, compiler, UJIT nem AArch64) e o novo `AsmJitX64Generator` emite código de máquina diretamente. O `CoffWriter` produz objetos PE x86_64 com `.text`, `.data`, `.rdata` e `.bss`, tabela de símbolos com string table e relocações `IMAGE_REL_AMD64_REL32`. Selecionável com `--generator asmjit` ou `build.generator`; o NASM continua o default. A chave de cache inclui o generator. Na fase 2 cobria inteiros escalares até 64 bits, ponteiros, branches, chamadas, globais, strings, `memcpy`/`memset`/`memcmp` e `trap` (60/71 testes); float, fixed, decimal, bigint e inteiros largos ficaram para a fase 3.
- **Linker TinyCC integrado (fase 1 da ideia 9)**: TinyCC 0.9.28rc vendorizado em `third_party/tinycc` e `libtcc` ligado ao `emux`. O novo `TccLinker` compila o runtime numérico em memória, adiciona os objetos, `alloca.S`, `kernel32` e as bibliotecas do projeto, e escreve o PE. Selecionável com `--linker tcc` ou `build.linker` no config; o default continua `gcc`. Os assets do TinyCC (headers, `.def` de import e `alloca.S`) são distribuídos em `libs/tcc` ao lado do executável, e o pacote de release passa a incluí-los.
- **Formato de objeto do NASM por linker**: como o `libtcc` só lê objetos ELF relocáveis (mesmo com alvo PE), o NASM emite `elf64` quando o linker é `tcc` e mantém `win64` no caminho `gcc`. A chave de cache dos módulos inclui o linker, pelo que trocar de linker reconstrói os objetos.

### Alterado
- **Etapa de link isolada (`ILinker`)**: o `CompilerDriver` deixa de chamar `NasmToolchain::Link` diretamente. O link passa por um `LinkRequest` (objetos, saída, log, arch, subsystem, entrada e bibliotecas) e por `ILinker`, com `GccLinker` como implementação atual; `NasmToolchain` fica só com a montagem. Sem mudança de comportamento nem da chave de cache. Prepara o linker TinyCC da ideia 9.
- **Runtime numérico sem `__builtin_trap`**: o trap de divisão por zero usa `RT_TRAP()`, que é `__builtin_trap` no gcc/clang e a instrução `UD2` no TinyCC. Sem alteração da chave de cache.

### Corrigido
- **`object_format` sobe para `20` (era `19`)**: as fases 1 e 2 passaram a incluir o linker e o generator na composição da chave de cache (`linker:` e `generator:`), um gatilho de bump previsto em `VERSIONING.md` §4. O bump ficou em falta nos commits das fases; este commit corrige-o e invalida as caches do formato 19, que podem conter objetos montados para outro linker ou gerados por outro backend. A gramática da Exir, o layout do `.emo` e a ABI gerada não mudam.

---

## [0.8.0] - 2026-11-29

### Alterado (quebra de compatibilidade)
- **Sintaxe de comentários e diretivas (ideia 6)**: Os comentários migraram de `#` (linha) e `###` (bloco) para `//` (linha) e `/* ... */` (bloco). As diretivas do preprocessador migraram de `@` para `#` (`#include`, `#define`, `#if`, `#ifdef`, `#ifndef`, `#elif`, `#elifdef`, `#elifndef`, `#else`, `#endif`, `#undef`). A troca dos comentários aconteceu em simultâneo com a troca do prefixo das diretivas, respeitando a regra de conflito registada: `#` deixou de ser comentário antes de passar a prefixo de diretiva. Toda a STD, exemplos e testes foram migrados. É uma mudança incompatível de sintaxe, pelo que exige um `minor` (0.8.0) no corte de release.

### Alterado
- **Suite de testes consolidada por família**: as 356 entradas em 289 ficheiros `.emx` passam a 69 entradas em 45 ficheiros. Execução em 27 `exec_*.emx` (200 casos; um checksum `% 251` preserva os exit codes originais, e as variantes de otimização são declaradas numa única entrada, `"opt": [0, 1, 2]`, expandida pelo runner) e diagnóstico em 8 `err_*.emx` (89 casos agrupados por stage). `fold.emx`, `test_visibility_syntax.emx`, os quatro traps e os `test_*.emx` do runner mantêm-se isolados; os `.emx` antigos foram apagados e o histórico fica no Git.
- **Pipeline reutilizavel (`CompilerDriver`)**: o corpo do `Application` foi extraido para `CompilerDriver` (`CompileProject`/`CompileFile` + `CompilerDriverOptions`). O `Application` fica responsavel apenas pela CLI (argumentos, escolha de projeto/ficheiro, overrides e diagnostico), e o mesmo pipeline pode ser chamado in-process. As secoes registadas pelo parser voltam a ser propagadas para o `SemanticContext` antes da analise, corrigindo `Section 'Main' not found!` nas compilacoes in-process. `ValidateProjectSemantic` passa a validar a assinatura da entrada (retorno inteiro e sem parametros) antes do codegen, e colisoes variavel/funcao reportam `E0202`.
- **Runner de testes in-process**: `--test` compila cada caso com `CompilerDriver` em vez de lancar `emux.exe` por processo, usa `Logger::SetQuiet` para nao misturar logs e, quando o alvo e um diretorio, prefere `suite.json` (casos `compile_error_*` incluidos) a varredura de `.emx`. Os artefactos temporarios (`.exe`, `.exir`, `.emux`) sao limpos no fim de cada caso, e `WriteObject` tolera locks transitorios do Windows. Sem alteracoes de linguagem, ABI ou Exir.

### Adicionado
- **Asserção de mensagens de diagnóstico no runner**: `suite.json` aceita `messages` (lista de substrings) e `message`, validando o texto dos diagnósticos além dos códigos. É necessário porque a maioria dos erros semânticos usa o código genérico `E0000`; numa falha, o runner lista os diagnósticos reais para diagnóstico rápido.
- **Refatoracao da Arquitetura de Diagnostics**: Cada erro, warning e note passa a ter um codigo unico tipado (`DiagnosticCode`) categorizado (E0001-E0099 lexer/preproc, E0100-E0199 parser/sintaxe, E0200-E0399 semantica, E0400-E0499 backend/projeto, W0001-W0999 warnings, I0001-I0999 notes). A impressao adota formato padronizado `file:line:col: level [CODE]: message` e `Diagnostics` disponibiliza metodos de consulta programatica como `HasCode(code)` e `GetCodes()`.
- **Dependencias e Subprojetos em Configuracoes de Projeto**: `project.json` e `Config::Project` passam a suportar dependencias entre projetos (`dependencies`) e subprojetos (`subprojects`). O compilador resolve dependencias recursivamente, verifica e rejeita dependencias circulares, e propaga caminhos de include e fontes para a compilacao.
- **Interface de Testes Integrada (`--test`, `--test-filter`)**: Runner de testes nativo em C++ com suporte a execucao multi-threaded paralela. Suporta diretivas embutidas nos comentarios dos testes (`// test: exit = 42`, `// test: error = E0201`, `// test: trap = ud2`, `// test: trap = sigsegv`), execucao in-memory instantanea para testes de diagnostico, e deteccao nativa de excecoes e traps de hardware no Windows (`STATUS_ILLEGAL_INSTRUCTION` / `0xC000001D` para `ud2` e `STATUS_ACCESS_VIOLATION` / `0xC0000005` para `SIGSEGV`).
- **Pipeline modular em torno de `BuildModule`**: `BuildModule` (`include/Emux/Compiler/BuildModule.hpp`) passa a representar uma unidade de compilação ao longo de todas as fases (contexto, semântica, hashes, `Exir::Module`, objeto e caminhos). O `CompilerDriver` expõe as fases `PrepareProject`, `SetupModules`, `RunFrontend`, `RunSemantic`, `PrepareBuildLayout`, `RunLowering`, `RunExirOptimization`, `RunCodegen` e `RunLink`; `CompileProject` compõe-nas e `CompileFile` continua a ser o atalho para um ficheiro. Frontend, lowering e codegen correm em paralelo por módulo, e `CompilerDriverOptions.arch`/`optLevel` passam a ser opcionais (só sobrepõem o projeto quando definidos). `SemanticAnalyzer::Analyze` substitui a sequência de analisadores por fase e preenche o `SemanticContext` do projeto inteiro numa só chamada. O `IRBuilder`/`IBuilder` dá lugar a `Lowering` (`LowerModule`, `Lower`, `LowerToText`), sem dependência da AST no codegen.
- **`ExirOptimizer` substitui o `AstOptimizer`**: a otimização passa a correr sobre a IR tipada, depois do `Lowering` e antes do `Generator`, sem factos semânticos nem travessias da AST (`FunctionFacts`/`FunctionNodes` foram removidos). Em `-O1+`, em ponto fixo (até 4 passes): folding/propagação de constantes, forwarding de slots locais, simplificação de CFG/ramos e DCE de instruções e de locais não referenciados. Segue-se o inlining (até 2 rondas; limite de 16 instruções, 128 com `[[always_inline]]`; respeita `[[noinline]]`, recursão, `[[frame]]`/`[[volatile]]` e `asm`/`trap`/`callptr`) e a poda de funções privadas inalcançáveis, imports e `extern` não chamados. `-O0` não altera a IR; `-O2` acrescenta o `NasmPeephole` no assembly. O `.exir`/`.emo` guardam a IR já otimizada.
- **Codegen só reserva slots para locais vivos**: `CollectReferencedLocalIds` (parâmetros, `[[frame]]` e operandos realmente usados) filtra os slots de frame em x64/x86, e o x64 pré-aloca os temporários de todos os blocos antes de emitir (necessário porque o inlining insere blocos em qualquer ordem). Sem opcodes novos.
- **Atributos de inlining `[[noinline]]`/`[[always_inline]]`**: o parser/semântica aceitam-nos em funções e o `Lowering` propaga-os para `Exir::Function` (`NoInline`/`AlwaysInline`); `[[frame]]`/`[[volatile]]` passam também para `Exir::LocalSlot`, para o otimizador os respeitar.
- **CLI de inspeção**: `--dump-ast` grava `<output>.ast`; `--dump-exir` grava `<output>.pre.exir` (após o lowering) e `<output>.exir` (após a otimização, o mesmo sidecar de debug de sempre).
- **Replacement: hierarquia de structs sem vtable (ideia 2)**: Composição e herança de structs (`struct Derived : Base { .. }` e `struct Derived : Escopo::Base { .. }`) com partilha direta de memória e sem tabelas virtuais (`vptr`), mantendo a política Zero Runtime Bloat.
  * **Prefixos e layout comum**: `Derived` herda todos os campos de `Base` nos mesmos offsets (`0 .. Base.SizeBytes - 1`), permitindo que funções que operam sobre a base continuem válidas e produzam o mesmo resultado sobre o endereço derivado. Os novos campos de `Derived` começam a partir de `Base.SizeBytes`, com respeito pelo alinhamento e detecção estática de ciclos de herança (`struct A : B` e `struct B : A`).
  * **Fatiamento e atribuição (slice copy)**: `local b : Base = d` copia apenas a fatia inicial (`Base.SizeBytes` bytes) de `Derived` para a variável base.
  * **Passagem por valor e compatibilidade**: Chamadas de função por valor (`SumBase(d)`) carregam o carrier correspondente à fatia esperada pela assinatura do callee. Em ponteiros, `Base*` aceita diretamente instâncias `Derived*` em variáveis, atribuições, retornos e argumentos de chamada.
  * **Acesso a membros via ponteiro**: Acesso e escrita direta a campos (`p.x`, `p.x = val`) através de ponteiros para struct sem necessidade de sintaxe de seta nem desreferenciação manual.
  * **Correção x86**: Corrigido `StoreScalarAt` em x86 para escalares de 3 bytes (`u24`), preservando os bytes altos em temporários e carriers.
  * A ideia 2 foi completamente implementada e removida de `Ideias.txt`.
- **Quitação da dívida da Exir v3 (ideia 7.1)**:
  * **Instrução `gep`**: O opcode `gep` passa a ser emitido em substituição de `mul` + `add` sobre ponteiros em aritmética de ponteiros (`+`, `-`, `+=`, `-=`), indexação (`b[i]`, `p[i]`), membros de struct (`s.campo`) e agregados. Implementado com paridade nos backends x64 e x86 e serializado no `ExirPrinter`.
  * **ExternalFunctions**: A descoberta de símbolos externos migrou dos geradores para o `Lowering`, que expõe `Module::ExternalFunctions`; o gerador apenas emite as diretivas `extern`.
  * **`ValueKind::External`**: Substituição da convenção de IDs `0x80000000` por um kind explícito na IR (`@external_N`).
  * **Conversão de argumentos explícita**: Remoção de instruções `conv` sintéticas no codegen x64; o builder consulta as assinaturas e emite `conv` explícito na IR tanto para x64 como para x86.
- **Structs (ideia 3, núcleo)**: Agregados nomeados (`struct`) com campos `nome : tipo` separados por vírgula e acesso `s.campo` (incl. aninhado `o.inner.b`). Layout calculado em comptime: `[[packed]]` sem padding, alinhamento natural por omissão e `[[align(N)]]` por struct ou campo, com detecção de ciclos em structs aninhadas. Identidade nominal por omissão (structs com nomes distintos são tipos distintos) e equivalência estrutural com `[[unrestrict]]`; cópia por bloco. Structs globais (`.data`/`.bss`) e `local` (frame). Lowering `addr + offset` sobre o caminho de blocos existente, nos backends x64 e x86. A ideia 3 está totalmente implementada (núcleo + incrementos A, B, C e D) e foi removida de `Ideias.txt`.
- **Literais agregados anónimos (ideia 3, incremento A)**: `{ 10, 20 }` inicializa e atribui structs pela ordem dos campos (`local s : Teste = { 5, 7 }`, `s = { 10, 20 }`, `g = { 1, 2 }`), incluindo campos struct aninhados (`{ { 3, 4 }, 9 }`) e a cópia de uma struct compatível para um campo (`{ q, 1 }`). O número de elementos e o encaixe de cada um são verificados em comptime (intervalo, sinal, reinterpretacao); a região nasce zero e cada campo é escrito no seu offset, sem custo de runtime. Uma struct global nasce zero e recebe os campos em runtime. Lowering para `store`/`memcpy` sobre o caminho de blocos, sem opcodes novos.
- **Visibilidade de structs (ideia 3, incremento B)**: `global struct` (ou `struct` sem qualificador) é exportada e resolve-se noutro módulo pelo nome qualificado (`local v : Types::Shared`); `local struct` é privada ao módulo — só o módulo dono resolve o nome, e noutro módulo `Types::Secret` falha com `Unknown or invalid type`. A privacidade filtra a propagação entre módulos do registo de layouts (`Structs`) e dos tipos nominais (`ResolvedTypes`); o módulo dono mantém acesso à sua struct privada. Sem opcodes novos.
- **Structs por valor em parâmetros/retornos (ideia 3, incremento C)**: Uma struct até à palavra nativa (8 bytes em x86_64, 4 em x86) pode ser passada a uma função e retornada por valor (cópia): `global Sum(p : Pair) i32`, `global Make() Pair`, `local q : Pair = Make()`. Os bytes crus da struct viajam num registo inteiro da palavra nativa (*carrier*), reutilizando toda a ABI escalar existente — os geradores x64/x86 ficam intactos e não há opcodes novos na Exir. O carrier é carregado com a largura exata da struct e zero-estendido ao registo (padding a zero); o callee recebe uma cópia própria, pelo que mutar o parâmetro não altera o chamador. Structs maiores que a palavra nativa ou em `[[import]]` (ABI nativa) são rejeitadas em comptime — use um ponteiro. A ABI gerada para parâmetros/retornos de struct muda (carrier por valor em vez de ponteiro), pelo que o `object_format` sobe para `16`.
- **`[[restrict]]` em parâmetros de struct (ideia 3, incremento D)**: A compatibilidade do argumento de struct numa chamada passa a seguir a mesma regra da cópia por bloco — identidade nominal por omissão, ou equivalência estrutural quando qualquer dos lados é `[[unrestrict]]` (antes, uma struct equivalente era rejeitada na chamada, incoerente com a cópia). `[[restrict]]` no parâmetro (`global Strict([[restrict]] p : Pair) i32`) exige o tipo nominal exato, rejeitando structs apenas com o mesmo layout e literais agregados anónimos. Um agregado `{ .. }` passado a um parâmetro struct dá um diagnóstico claro (declare uma `local` do tipo e passe-a). Verificação só em comptime: o carrier por valor é o mesmo nos dois modos, pelo que não altera o código gerado nem o `object_format` (mantém-se `16`). Fecha a ideia 3.
- **Conversão de struct para buffer (ideia 4)**: Uma struct converte-se para um buffer (`bN`/`BN`) de tamanho igual ou superior, expondo o layout em bytes. A conversão é uma cópia (o buffer nasce zero e recebe os bytes da struct, incl. padding), consistente com a atribuição de blocos — mutar o buffer não altera a struct. A origem pode ser uma variável (`local buf : B8 = s`, `buf = s`), um membro struct (`local buf : B8 = o.inner`) ou uma chamada que retorna a struct por valor (`local buf : B8 = Make()`). O gate de tamanho é comptime: um alvo menor é erro de compilação; um alvo maior é aceite e os bytes restantes ficam a zero. Generaliza o caminho de cópia de blocos para aceitar qualquer expressão de região (antes só variáveis), sem opcodes novos nem mudança de ABI (`object_format` mantém-se `16`). Para aceder aos bytes sem cópia, use um ponteiro (`static_cast<u8*>(s)`). A ideia 4 foi removida de `Ideias.txt`.
- **Propriedades de seção (ideia 1)**: O cabeçalho de seção `[nome]` aceita atributos inline com sintaxe de vírgula — `[[const] Main]` ou `[[const],[volatile] Main]` — equivalentes a escrever `[[attr]]` numa linha anterior ao `[Nome]`. Os atributos do escopo propagam-se uniformemente às variáveis, funções e enums do escopo (ex.: `[[const] Main]` torna todas as globais imutáveis; `[[noframe] Main]` aplica-se às funções). Atributos que definem um tipo (`[[packed]]`/`[[align]]`/`[[restrict]]`/`[[unrestrict]]`) continuam a não se propagar do escopo para `struct`/`using`, para não alterar silenciosamente todos os tipos. Mudança só de parser (sintaxe de cabeçalho); a semântica e a propagação de atributos já existiam, sem mudança de ABI nem de `object_format` (mantém-se `16`). A ideia 1 foi removida de `Ideias.txt`.
- **Otimização de registos em `-O2`**: Passe de peephole arch-agnóstico sobre o assembly NASM (`NasmPeephole`) que mantém temporários de vida curta em registos via forwarding store→load e elimina `mov reg,reg` e `lea` redundantes. O ganho é medido no smoke (`opt_regalloc`: −7 instruções face a `-O0`, resultado idêntico). `-O0`/`-O1` mantêm o código byte a byte; o passe só corre em `-O2`.

### Suporte
- `object_format` sobe para `19` (era `18`): o `ExirOptimizer` substitui o `AstOptimizer` e altera a IR emitida em `-O1+`, pelo que a cache do formato anterior deixa de ser equivalente. A gramatica da Exir, o layout do `.emo` e a ABI nao mudam; o bump segue a regra de `VERSIONING.md` para mudancas no otimizador.
- `object_format` sobe para `18` (era `17`): mudança no otimizador passa a ser um gatilho de bump — o `AstOptimizer` substitui o `IROptimizer` e altera a IR emitida em `-O1+`, pelo que os artefatos em cache do formato anterior deixam de ser equivalentes. A regra foi registada em `VERSIONING.md`.
- `object_format` sobe para `17` (era `16`): inclusão de `gep`, directiva `extern` e `@external_` na gramática e texto da Exir, invalidando caches com o formato anterior.
- `object_format` sobe para `16` (era `15`): o incremento C das structs muda a ABI gerada para parâmetros/retornos de struct (carrier inteiro por valor em vez de ponteiro), pelo que o layout do `.emo` e a chave de cache têm de invalidar objetos antigos. Os comentários e diretivas (ideia 6) são resolvidos no lexer/preprocessador antes do parsing e não alteram a gramática da Exir; o peephole de `-O2` é codegen-only depois da Exir e não altera a chave de cache (`opt:<n>` e o timestamp do exe já fazem parte dela). O núcleo das structs e os incrementos A (agregados) e B (visibilidade) reutilizam o tipo nominal e o caminho de blocos (`Addr`/`Load`/`Store`/`Memcpy`), sem opcodes nem tipos serializados novos — só a ABI por valor do incremento C exige o bump.

---

## [0.7.3] - 2026-11-15

### Alterado
- **Semântica de divisão inteira (ideia 9)**: Divisão por zero (`/`, `%`, `/=`, `%=`) e o overflow `MIN / -1` terminam num trap explícito (`ud2`) nos backends x64 e x86, em vez de um SIGFPE silencioso ou de lixo. As guardas são omitidas quando um divisor constante prova que o caso é impossível, sem custo no caso comum. O ponto fixo (`__emux_q_div`) também trap em divisor zero. Divisor zero conhecido em comptime continua a ser erro de compilação.

### Adicionado
- **Limite de frame em comptime**: Um `local` (ou a soma dos locais de uma função) que exceda 256 KiB é diagnosticado em comptime, com o mesmo limite em x86 e x64, em vez de rebentar a pilha em execução.
- **Testes de trap e de erro comptime**: `div_zero_runtime`, `div_min_overflow` e `wide_div_zero` (x64), mais `div_zero_runtime_x86` e `div_min_overflow_x86`, verificam o trap (SIGILL, exit 132); `div_zero_error`, `mod_zero_error` e `frame_limit_error` verificam os erros comptime nos dois alvos. `fixed_divzero` passou a validar o trap em vez do antigo resultado zero.

---

## [0.7.2] - 2026-11-14

### Corrigido
- **Ponto fixo em bytes (`Q<bytes>.<scale>`)**: A notação em maiúsculas foi alinhada com a fórmula canônica da linguagem: o primeiro número representa o tamanho total e o segundo a escala, sendo a parte inteira calculada por `(total - scale)`. Em `Q32.16`, são 32 bytes no total, com 16 bytes inteiros e 16 bytes fracionários (metade de cada lado).

### Removido
- **Atributos deprecados/não utilizados**: Remoção dos atributos legados sem suporte ou sem runtime (`[[noexcept]]`, `[[nowarn]]`, `[[everen]]`, `[[inline]]`, `[[alwaysinline]]`, `[[pure]]`) de `AttrSet.hpp`, mantendo apenas os atributos funcionais do compilador.

### Alterado
- **Backend x64 sobre a Exir v3**: `X64Generator` foi reescrito para o modelo
  em memória e cobre agora inteiros largos (multi-limb), larguras sub-byte,
  `%`/`srem`/`urem`, `float`/`fixed` sobre o runtime C, ponto fixo com escala,
  `neg`/`not`, `store` de regiões e alocação de slot para todo o destino. Os
  ajudantes NASM multi-limb (`EmitArchHelpers`) voltaram a ser emitidos.
- **Backend x86 sobre a Exir v3**: `X86Generator` reimplementado, incluindo
  prólogo/epílogo por convenção, chamadas fastcall com os dois primeiros
  argumentos em `ecx`/`edx`, isolamento de inteiros largos em `shl`/`sar` e
  correção do deslocamento de pilha no prólogo fastcall.
- **Coerção de tipos no builder**: `IRExpressionBuilder::Coerce` deixou de
  tratar qualquer diferença de classe como mudança de sentido. Ponteiros,
  buffers e `void` partilham o padrão de bits e continuam a ser uma simples
  reatribuição de tipo; só pares numéricos com classe, largura ou escala
  diferentes emitem instrução de conversão.
- **Literais `float`/`fixed` codificados na origem**: uma atribuição a um
  `f32`/`q<bits>.<scale>` passa a armazenar o padrão de bits do destino
  (`store f32 1092616192` é `10.0f`), e as mudanças de classe ou escala
  passam a ser um `conv` explícito.
- **Convenção de chamada propagada**: `Exir::Function::Convention` é
  preenchida a partir de `[[stdcall]]`/`[[fastcall]]`, pelo que o gerador emite
  `ret N` e decora os símbolos corretamente.
- **Impressão da Exir v3**: o printer emite `conv`, inclui os tipos de origem e
  destino nas conversões, e imprime os `import` sem decoração para que os
  `grep` da smoke testem os símbolos reais.

### Suporte
- `object_format` `14` → `15` (constantes numéricas codificadas, instrução
  `conv` e convenção de chamada na ABI gerada).
- **Casos de teste**: `tests/cases/break_dead_code.emx` cobre `break` com
  instruções mortas a jusante.

---

## [0.6.0] - 2026-11-09

### Deprecado
- **Exir v2**: A representação intermediária baseada em strings e instruções ad-hoc (`CmpMem`, `Zero`, `StoreVar`) foi oficialmente marcada como **deprecada**. A transição para a **Exir v3** foi iniciada com a nova especificação formal em `Docs/ExirV3.md`.

### Adicionado
- **Truncamento de Buffers `b - K`**: Operação de redução de cauda em tempo de compilação para buffers e blocos (`bN`/`BN`).
  - `b + K`: avança o ponteiro base em `K` bytes e reduz o tamanho restante em tempo de compilação.
  - `b - K`: encolhe o tamanho restante da cauda em `K` bytes sem alterar o ponteiro base (custo zero em runtime).
  - Verificação estática total: bloqueia sobredimensionamento e offsets inválidos em tempo de compilação.
- **Especificação da Exir v3** (`Docs/ExirV3.md`):
  - Modelo baseado em CFG (Grafo de Controle de Fluxo) com `BasicBlock` e terminadores estritos (`br`, `cbr`, `ret`, `unreachable`, `switch`).
  - Tipagem estrita por instrução (zero coerções ocultas na IR).
  - Instruções de memória universais (`addr`, `load`, `store`, `gep`, `memcpy`, `memset`, `memcmp`).
  - Suporte nativo a tipos agregados e múltiplos retornos (`extract`, `insert`).
  - Primitivas de sincronização atômica (`atomic_load`, `atomic_store`, `atomic_cas`, `fence`).
  - Metadados de rastreamento de depuração (`!dbg`).
- **Casos de teste**:
  - `tests/cases/buffer_shrink.emx`: validação do fatiamento e encolhimento de cauda `(text + 7) - 2`.
  - `tests/cases/buffer_shrink_oob_error.emx`: validação de erro ao tentar encolher buffer além da capacidade.

### Alterado
- Planejamento de sintaxe futura registrado em `Ideias.txt`:
  - Diretivas do pré-processador migrarão de `@` para `#` (`#include`, `#define`, `#if`, etc.).
  - Sintaxe de comentários migrará de `#` e `###` para `//` e `/* ... */`.

---

## [0.5.0] - 2026-11-09
- Adicionada comparação lexicográfica de blocos de memória (`cmpmem`) com desempate estático.
- Suporte a `object_format 13`.
