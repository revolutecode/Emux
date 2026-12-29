# Plano Detalhado: Ideia 2 (`libtcc`/C Interop), Reforma da `std/` & Ideia 3 (Self-Hosted Frontend em Emux)

> *"Compile what you want, where you want."*

---

## 0. Estratégia de Branches e Marcos

| Fase | Branch | Base | Escopo | Critério de Saída |
|---|---|---|---|---|
| **Fase A** | `main` | `66e1271` | Concluir Ideia 2 (C interop, `libtcc`, remoção C Blocks, métodos Go-style/`replace`, generics completas + `qN.S`, conversões explícitas ↔ `bN`) | 0 referências a C Blocks; `cimport` sem avisos duplicados; libs C testadas em runtime; generics + `qN.S` funcionando |
| **Fase B** | `main` | Pós-Fase A | Remoção total de NASM, GCC e `TccLinker`; `AsmJit` + `BuiltinLinker` + `libtcc` (só C/preprocess); unificação `--target` (estilo Clang) | Build sem arquivos NASM/GCC/`TccLinker`; 100% da suíte verde com `--target` unificado (`x86_64-*`, `x86-*`) |
| **Fase C** | `main` | Pós-Fase B | Reforma completa da `std/` em `snake_case` (`str`, `io`, `fs`, `sys/win32`, `sys/linux`, `alloc`/`arena`, `vec`, `hashmap`, `intern`, `os`, `fmt`, `status`), `LockNode` estrutural com `.` implícito e **checador mínimo** de estados de variáveis (`Q19`) | Testes unitários e multithread da `std/` verdes |
| **Fase D** | `feat/self-hosted-frontend` | Pós-Fase C (rebaseada a partir de `main`) | Frontend Emux em `compiler/` + **`JobSystem` (Ideia 5)** + checador completo de estados (`Q19`) + `libemux_backend` (C ABI) + bootstrap Stage 0 → 1 → 2 | Stage 1 compila Stage 2 e ambos passam 100% dos testes; tag `stage0-cpp-final` criada |

> **Regra de ouro:** Nenhuma refatoração do Stage 0 (C++) deve entrar em `feat/self-hosted-frontend` sem antes estar estabilizada em `main` (evita divergência e conflitos de merge).

---

## 1. Fase A — Conclusão da Ideia 2 e Pré-requisitos da Linguagem (Branch: `main`)

### A.1. Remoção definitiva de C Blocks (`c "..."` / `c { ... }`)
1. Auditar lexer, parser, AST (`CBlockNode` ou equivalente), semântica, lowering e testes.
2. Remover o token/nó e transformar eventual uso residual em erro explícito apontando para `cimport` + `.c` em `sources`.
3. Atualizar `docs/SyntaxAndFlow.md` e `Ideias.txt`.

### A.2. Deduplicação e robustez do `cimport` + `translationCache`
1. **Deduplicação de diagnósticos:** hoje o `translationCache` reutiliza o `TranslationResult` pelo caminho canônico (`unitKey`), evitando reprocessamento, mas os avisos ainda são reemitidos para cada diretiva `cimport` do mesmo header (ex.: 5× `windows.h` no `gfx_stb_demo`).
   - Solução: guardar `std::vector<Diagnostic>` dentro do cache e emitir apenas na primeira vez que `unitKey` for inserido (ou deduplicar por `(file, line, col, code)`).
2. **Tipos opacos Win32/C:** adicionar mapeamento/forward-declaration para structs/ponteiros opacos comuns (`PCONTEXT`, `LPCONTEXT`, `LARGE_INTEGER`, `HANDLE`, etc.) evitando fallback silencioso para `u64` com aviso.
3. **Cache em disco (opcional nesta fase):** avaliar se o cache em memória já é suficiente; se headers grandes (`SDL.h`) ainda demorarem, gravar AST/assinaturas serializadas em `.emux/cimport_cache/`.
4. **Validação em runtime (não só tradução):**
   - `stb_image.h` (carregar imagem em memória, validar largura/altura/pixels).
   - `stb_easy_font.h` (já validado no `gfx_stb_demo`, adicionar versão automatizada sem janela se possível).
   - `SDL3` (carregar função real ou stub de linkagem).

### A.3. Structs: `replace` e métodos Go-style (`Q13`)
1. **`replace`** em structs (composição/substituição simples sem vtable/herança dinâmica).
2. **Métodos Go-style:**
   ```emux
   global (s : arena*) alloc_unsafe(size : usize, align : usize) u8* { ... }
   global (s : str_view) len() usize { ... }
   ```
   - Lowering para função mangled (`modulo::tipo__metodo(self, ...)`).
   - **Auto-ref e auto-deref automáticos (`Q13`):** na chamada `x.metodo(...)`, se o receiver esperar `T*` e `x` for `T`, emite `&x`; se esperar `T` e `x` for `T*`, emite `*x`.

### A.4. Generics completas + `qN.S` / `QN.S` (`Q11`) e Conversões ↔ `bN` (`Q21`)
1. **Generics completas (`Q11`):** suportar parâmetros genéricos em `struct` e funções (ex.: `vec<T>`, `hashmap<K, V>`, `slice<T>`), com monomorfização determinística e cache de instâncias.
2. **Desambiguação de `qN.S` / `QN.S`:** tratar explicitamente tipos de ponto fixo com `.` no parser de tipos/expressões genéricas (evitando colisão com acesso a membro ou argumentos de template).
3. **Conversões explícitas universais ↔ `bN` / `BN` (`Q21`):** qualquer tipo pode ser convertido explicitamente para `bN`/`BN` e vice-versa (reinterpretação/exposição explícita da representação em bytes).
4. **Fechamento da Ideia 2:** mover resumo para `docs/Modules.md` e remover item 2 de `Ideias.txt`.

---

## 2. Fase B — Simplificação do Backend: Remoção de NASM, GCC e `TccLinker` (Branch: `main`)

### B.1. Migração de otimizações antes da remoção
1. Auditar `src/Generator/NasmPeephole.cpp`:
   - Qualquer simplificação que faça sentido no nível de IR (store→load forwarding, eliminação de cópias redundantes, dobramento) deve ser garantida no `ExirOptimizer.cpp`.
   - Otimizações puramente textuais de NASM deixam de existir quando o AsmJit emite diretamente.

### B.2. Arquivos a remover
- `src/Generator/NasmGeneratorBase.cpp`
- `src/Generator/NasmPeephole.cpp`
- `src/Generator/NasmToolchain.cpp`
- `src/Generator/NasmUtils.cpp`
- `src/Generator/X64Generator.cpp`
- `src/Generator/X86Generator.cpp`
- `src/Linker/GccLinker.cpp`
- `src/Linker/TccLinker.cpp` (**`Q1`**: `BuiltinLinker` será o único linker; **`libtcc` permanece** exclusivamente para pré-processamento de `cimport` e compilação de `.c` em `sources`)
- Headers correspondentes em `include/Emux/Generator/` e `include/Emux/Linker/`.

### B.3. O que permanece e Unificação de `--target` (`Q1`, `Q2`)
- **Codegen:** `AsmJitX64Generator`, `AsmJitX86Generator`, `CoffWriter`, `ElfWriter`, `TccCompiler` (apenas `.c` → objeto).
- **Linkagem:** **`BuiltinLinker` como único linker** (PE32/PE32+ e ELF32/ELF64 — suportando `x86` e `x86_64`).
- **Flag unificada `--target` (estilo Clang, `Q2`):** substituir `--arch` e `--target` separados por um único alvo/triple:
  - Exemplos: `x86_64-windows-pe`, `x86-windows-pe`, `x86_64-linux-elf`, `x86-linux-elf` (com aliases curtos se conveniente).
  - Prepara o compilador para futuras arquiteturas (*"Compile what you want, where you want"*).

### B.4. Limpeza de CLI, Config e Testes
- Remover enums/flags de `nasm`, `gcc` e `tcc` (como linker) em `GeneratorKind`, `LinkerKind`, `Arguments`, `Config`, `TestRunner`, `CMakeLists.txt` e `README.md`.
- Se o usuário passar `--generator nasm`, `--linker gcc` ou `--linker tcc`, emitir erro claro informando a remoção.
- Verificar/completar suporte **PE32 / ELF32 (`x86`)** no `BuiltinLinker` antes de remover `GccLinker`.
- Rodar `tests/suite.json` completo com `asmjit` + `builtin` (`x86_64-windows-pe`, `x86-windows-pe`, `x86_64-linux-elf` via WSL).

---

## 3. Fase C — Reforma Completa da `std/`, `LockNode` Estrutural e Estados Mínimos (Branch: `main`)

Esta fase é **crítica**: tanto os programas dos utilizadores quanto o compilador Emux self-hosted (Fase D) dependem diretamente desta `std/`.

**Convenção de nomenclatura (`Q18`):** **`snake_case` em praticamente tudo, incluindo tipos/structs** (`str_view`, `str_buf`, `out_guard`, `in_guard`, `arena`, `allocator`, `status`, `file_stream`), mantendo nomes compactos próximos de C/C++ onde natural (`strcmp`, `strlen`, `memcpy`, `memset`, `memcmp`) e divergências explícitas apenas onde necessário para garantir *thread-safety* (`lock()` → guard e sufixo `_unsafe`).

### C.1. Decisões de Controle de Memória

No Emux não há GC nem destrutores automáticos implícitos. Toda alocação na `std/` tem **contrato de posse explícito**:

| Camada | Mecanismo | Quem libera | Uso típico |
|---|---|---|---|
| **Stack** | Locais (`local buf : B128`) e VLA (`local a : T[n]`) | Retorno da função | Buffers temporários de formatação, guards de lock, dados curtos |
| **Arena (Linear/Bump)** | `std::arena` (blocos encadeados de 64 KiB / 1 MiB) | `a.reset()` ou `a.destroy()` de uma vez | Tokens, AST, símbolos, tipos, IR Exir, strings internadas |
| **Heap explícito** | `std::allocator` (vtable manual de ponteiros de função: `alloc_unsafe`, `realloc_unsafe`, `free`) | Dono explícito via `.free()` / `.destroy()` | Estruturas dinâmicas isoladas, strings de vida longa |
| **Buffer tipado (comptime)** | `std::alloc` (metaprogramação quando tamanho é constante → retorna `bN`/`BN`) | Dono explícito | Alocações de tamanho conhecido com bounds-checking estático |
| **Slice / View (empréstimo)** | `str_view` / `slice<T>` (`ptr : T*, len : usize`) | **Não é dono** (nunca libera) | Passagem de texto/arrays sem cópia e sem monomorfização por tamanho |

**Regras de segurança de memória:**
1. **Zero alocação escondida:** funções de formatação e string recebem buffer destino ou `arena*`/`allocator*` explícito.
2. **Alinhamento garantido:** toda alocação em `arena` respeita `align` potência de 2 (padrão 8 ou 16 bytes em `x86_64`).
3. **Verificação de overflow em `len * sizeof(T)`:** multiplicações em `vec`/`slice`/`alloc` checam overflow antes de pedir memória.
4. **Reset barato vs. free total:** `a.reset()` volta `offset = 0` reutilizando os blocos já alocados (evita thrash no `HeapAlloc`/`mmap`).
5. **Poisoning em modo debug (opcional):** preencher memória liberada/resetada com `0xDD` ou `0xCC` para detectar *use-after-free* cedo.

### C.2. Nova `std/str.emx` (Comparação em Duas Fases — `Q9`, `Q10`, `Q18`)

**Bug atual em `std/str.emx:21-38`:**
- `str_cmp` compara até `min(n1, n2)` e, se não houver diferença, retorna `n1 - n2`.
- Isso faz `"abc\0\0"` (`B5`) e `"abc"` (`B3`) serem reportados como **diferentes** (`+2`).

**Novo contrato (`Q9` — comparação em 2 fases sobre buffers `bN`/`bM`):**
1. **Fase 1 (prefixo comum `0 .. min(n1, n2) - 1`):** compara byte a byte; se `c1 != c2`, retorna `c1 - c2` (ou `false` em `streq`).
2. **Fase 2 (cauda `min(n1, n2) .. max(n1, n2) - 1`):** varre os bytes restantes do buffer maior:
   - Se **qualquer** byte for `!= 0`, retorna diferente (`0 - c2` ou `c1 - 0`, e `false` em `streq`).
   - Se **todos** forem `0`/NUL, retorna **`0` (iguais)** / `true`.

Exemplos:
- `"abc"` (`B3`) vs `"abc\0\0"` (`B5`) → Fase 1 igual, Fase 2 só tem `0` → **`0` / `true`**.
- `"abc\0x"` (`B5`) vs `"abc"` (`B3`) → Fase 1 igual, Fase 2 encontra `'x' != 0` → **diferente / `false`**.
- `"abc"` (`B3`) vs `"abcd"` (`B4`) → Fase 2 encontra `'d' != 0` → **`< 0` / `false`**.
- `memcmp(p1, p2, len)` permanece separado para comparação crua byte a byte (ignora `0`).

**Tipos e funções em `std/str.emx`:**
- `struct str_view { ptr : u8*, len : usize }`
- `struct str_buf { ptr : u8*, len : usize, cap : usize, alloc : allocator* }`
- `strlen`, `strcmp`, `streq`, `starts_with`, `ends_with`, `find_byte`, `find_str`, `slice`, `trim`, `parse_i64`, `parse_u64`, `format_i64`, `format_u64`, `format_hex` (escrevendo em `u8*` + `cap` ou `str_buf*`).

### C.3. Nova `std/io.emx` — `out_guard`/`in_guard`, `atomic<u32>`, `B4096` e `status` (`Q3`–`Q8`, `Q14`, `Q20`)

**Decisões fechadas:**
- **Nomes dos streams:** `std::cout()`, `std::cerr()`, `std::cin()`.
- **Sincronização:** spinlock leve com **`atomic<u32>`** (com `yield` em contenção) — sem mutex pesado do SO.
- **Guard separado (`out_guard` / `in_guard`):** `lock()` retorna um guard que encapsula o acesso exclusivo, reaproveitando o mesmo código entre `cout`, `cerr`, `cin` e `file_stream`.
- **Bufferização:**
  - `cout` e `cin`: buffer estático **`B4096`** (4 KiB em `.bss`, zero heap).
  - `cerr`: **unbuffered** (escrita direta protegida pelo `atomic<u32>`).
  - **`\n` NÃO causa flush!** Flush ocorre **apenas** em:
    1. chamada explícita a `flush()`;
    2. buffer de 4 KiB cheio;
    3. sincronização cruzada entre `cin`/`cout`/`cerr`;
    4. encerramento do programa (via hook no stub `emux_entry` / `std::exit()`, já que Emux não tem destrutores).
- **Caminho rápido sem lock:** `write_unsafe(...)` para uso single-threaded.
- **Código de retorno estruturado (`Q14`):** `std::status` como **tipo nominal restrito (`[[restrict]]`)** com métodos próprios (`is_ok()`, `is_err()`, `severity()`, `facility()`, `code()`), carregando severidade, subsistema/facilidade e código específico (`0 = ok`) — impede misturar `i32`/`u32` comum com um `status`, **sem** usar o nome `HRESULT`.

```emux
struct stream {
    lock_flag : atomic<u32>,   // 0 = livre, 1 = ocupado
    handle    : u64,           // HANDLE (Windows) ou fd (Linux)
    buf       : B4096,         // buffer estático 4 KiB (ignorado em cerr unbuffered)
    len       : usize,
    buffered  : bool
}

struct out_guard {
    stream : stream*
}

// Uso com lock explícito (guard separado)
local g : std::out_guard = std::cout().lock()
g.write("valor = ")
g.write_int(42)
g.write("\n")
g.flush()
g.unlock()

// Uso estruturado via LockNode: o retorno fica implícito com '.',
// chama lock() na entrada e unlock() em todo return/break/continue/fim
lock std::cout() {
    .write("valor = 42\n")
    .flush()
}

// Caminho rápido sem lock (single-thread)
std::cout().write_unsafe("debug rapido\n")
```

### C.4. Ficheiros (`std/fs.emx`), Abstrações de SO (`std/sys/`) e Containers (`Q12`, `Q18`, `Q21`)

- **Ficheiros (`file_stream`):** mesmo padrão de `cout`/`cin`/`cerr` (`lock_flag : atomic<u32>`, `handle`, buffer `B4096`, `status`, `out_guard`/`in_guard`, `read_unsafe`/`write_unsafe`, `lock f { .write(...) }`, `flush()` explícito ou no `close()`).

| Módulo | Responsabilidade | Estratégia de memória |
|---|---|---|
| `std/sys/win32.emx` & `std/sys/linux.emx` | `write`, `read`, `open`, `close`, `mmap`/`VirtualAlloc`, `HeapAlloc`, `ExitProcess`/`exit`, `args` (`Q12` — desde o início) | Camada fina sobre OS; sem estado global desnecessário |
| `std/status.emx` | `status` como tipo nominal `[[restrict]]` com métodos (`is_ok`, `is_err`, `severity`, `facility`, `code`; `Q14`) | Tipo escalar em registrador (zero alocação) |
| `std/alloc.emx` | `allocator` (vtable manual), `heap_allocator()`, `arena`, `alloc` (tamanho constante → `bN` via metaprogramação; `Q21`) e `alloc_unsafe` (dinâmico → `u8*`) | Blocos encadeados, alinhamento configurável, `reset()` / `destroy()` |
| `std/vec.emx` | `vec<T>` dinâmico (`push`, `pop`, `reserve`, `clear`, `slice`) | Dono do buffer; recebe `allocator*` ou `arena*`; verifica overflow |
| `std/hashmap.emx` | `hashmap<K, V>` open-addressing (FNV-1a ou wyhash simples) | Load factor ≤ 0.7; ideal para string interning e tabela de símbolos |
| `std/intern.emx` | `string_interner` (deduplica identificadores → `sym_id : u32`) | Strings em `arena` dedicada; comparação `a == b` (`u32`) |
| `std/fs.emx` | `file_stream`, `read_file`, `write_file`, `exists`, `is_dir`, `create_dir`, `path_join`, `normalize` | `read_file` aloca na `arena*`/`allocator*` do chamador + strip opcional de UTF-8 BOM |
| `std/os.emx` | `argc`/`argv`, `cwd`, `getenv`, `exit`, `monotonic_ns` | Zero cópia para `argv` onde possível |
| `std/fmt.emx` | Formatação segura em buffer/`out_guard` | Sem alocação escondida |

### C.5. Prevenção de Deadlocks e Race Conditions (`Q19`, `Q20`)

1. **Estados semânticos de variáveis em comptime (`Q19`):**
   - `normal`: leitura, escrita e empréstimo livres.
   - `borrowed_read`: cópia (dura até o fim da expressão) ou chamada cujo parâmetro tem `[[const]]` (**`const` propaga para ponteiros**). Permite leituras simultâneas; bloqueia escrita e `move`.
   - `borrowed_mut`: `&x` passado para função sem `[[const]]` (padrão seguro) ou ponteiro mutável local (`local p = &x`), durando **até o último uso de `p`** (estilo NLL). Bloqueia outras leituras, escritas e empréstimos de `x`.
   - `locked`: adquirido por `lock()` ou `lock x { ... }`; impede acesso concorrente sem guard e volta a `normal` após `unlock()` / saída do bloco `lock`.
   - `shared_thread`: capturado por `local f = thread func(&x)`; bloqueia acesso direto na thread pai até `f.join()` (com cuidado em retornos antecipados / exceções). `atomic<T>` e structs com `lock`/`unlock` permanecem acessíveis com segurança.
   - `moved`: recurso transferido; uso subsequente é erro de compilação até nova atribuição.
   - **Escape:** atributo **`[[unsafe]]`** (descreve diretamente o nó) contorna o checador em primitivas de baixo nível (`std::alloc`, `std::io`, etc.).
   - **Entrega gradual:** versão mínima (`locked` + `borrowed_read`/`borrowed_mut` de chamada + `shared_thread` + `moved`) na **Fase C (C++ Stage 0)**; implementação completa (incl. NLL em ponteiros locais e análise de fluxos/loops) no frontend em **Emux (Fase D)**.

2. **`LockNode` estrutural com `.` implícito (`Q20`):**
   - Hoje `lock` opera apenas sobre `atomic<u32>`.
   - Novo contrato: se o alvo de `lock expr { ... }` for uma `struct` (ou `struct*`) com métodos `lock()` e `unlock()`:
     - emite `expr.lock()` na entrada (guardando o retorno, ex.: `out_guard` / `in_guard`);
     - permite acesso implícito com **`.`** aos membros/métodos do guard retornado (`lock std::cout() { .write("hi\n"); .flush() }`);
     - emite `unlock()` em **todos** os caminhos de saída (`fim do bloco`, `return`, `break`, `continue`).

---

## 4. Fase D — Ideia 3: Frontend e Fluxo Principal em Emux (Branch: `feat/self-hosted-frontend`)

### D.1. Arquitetura Stage 1 (`Q15`, `Q16`, `Q17`)

```text
┌────────────────────────────────────────────────────────────────┐
│                  emux (escrito em Emux — compiler/)            │
│  Start() -> CLI / init / project.toml / toml parser            │
│  job_system (Ideia 5) / module_graph / cache (.emo) / diags    │
│  lexer -> preprocessor -> parser -> ast (em arena)             │
│  type_expression -> semantic (Q19 completo) -> lowering        │
└───────────────────────────────┬────────────────────────────────┘
                                │ C ABI plana (cimport "emux_backend.h")
┌───────────────────────────────▼────────────────────────────────┐
│                libemux_backend (C++20 / C)                     │
│  ExirOptimizer (passes sobre IR em memória)                    │
│  AsmJitX64Generator / AsmJitX86Generator                       │
│  CoffWriter / ElfWriter                                        │
│  BuiltinLinker (PE32/PE32+ / ELF32/ELF64)                      │
│  libtcc (preprocessamento cimport + compilação .c em sources)  │
│  TestRunner (permanece em C++ nesta 1ª etapa)                  │
└────────────────────────────────────────────────────────────────┘
```

### D.2. Contrato de Memória na Fronteira C ABI (`emux_backend.h`)
Regra absoluta: **quem aloca, libera** — nunca dar `free()` em Emux de ponteiro alocado com `new`/`malloc` no C++ (e vice-versa).

- **Emux → C++:** Emux monta structs C planas e arrays contíguos dentro de uma `arena` (ou buffers temporários) e passa `(const ptr, count)`. A lib C++ **apenas lê** durante a chamada; não retém ponteiros após o retorno.
- **C++ → Emux:** C++ escreve mensagens de erro/caminhos em buffer fornecido pelo chamador (`char* err_buf, size_t err_cap`) ou devolve handle opaco (`emux_backend_ctx*`) com função explícita `emux_backend_destroy(ctx)`.
- **Tipos proibidos na ABI:** `std::string`, `std::vector`, `std::optional`, exceções C++ (toda exceção é capturada dentro da fronteira `extern "C"` e convertida em código `status` + mensagem em `err_buf`).

### D.3. Estrutura de Diretórios (`compiler/` — `Q16`)
```text
compiler/
  project.toml
  src/
    main.emx           // Start(), fluxo principal, códigos de saída
    cli.emx            // parse de flags (--target unificado), init, --test
    toml.emx           // parser de project.toml
    config.emx         // config de projeto, validação de project.toml obrigatório
    diag.emx           // diagnósticos (lock std::cerr() { ... })
    intern.emx         // wrapper do string_interner (sym_id : u32)
    lexer.emx          // tokens com span (file_id, line, col, len)
    preprocessor.emx   // #include, #define, #if/#elif, macros com parâmetros
    ast.emx            // nós planos indexados por u32 (node_id) em arena
    parser.emx         // parser -> ast
    types.emx          // type_expression + type_analyzer (incl. generics e qN.S)
    symbols.emx        // symbol_table + escopos
    states.emx         // checador completo de estados (Q19)
    semantic.emx       // module_analyzer + semantic_analyzer
    exir.emx           // estruturas Exir v3.1 (instruction, basic_block, function)
    lowering.emx       // ast -> Exir v3.1 (incl. LockNode estrutural)
    jobs.emx           // job_system por módulo e fase (Ideia 5 — Q15)
    driver.emx         // pipeline, cache .emo, orquestração
    backend.emx        // cimport de backend_api/emux_backend.h
backend_api/
  emux_backend.h       // API C pública
  emux_backend.cpp     // bridge extern "C" para ExirOptimizer + AsmJit + Writers + BuiltinLinker + libtcc + TestRunner
```

### D.4. Representação de AST e Exir em Emux
Em vez de árvore com ponteiros soltos:
- **Índices compactos (`node_id = u32`, `type_id = u32`, `sym_id = u32`):**
  - Todos os nós ficam em arrays lineares dentro da `arena` da unidade de compilação.
  - Zero `free()` individual: ao terminar um módulo, basta resetar a `arena` do módulo (após emitir objeto/cache).
  - Compacto (32 bits por referência em vez de 64 bits de ponteiro) e *cache-friendly*.
  - Prepara diretamente o hash estrutural futuro (Ideia 7 — Super Cache Incremental).

### D.5. Plano de Bootstrap (Stage 0 → Stage 1 → Stage 2 — `Q17`)
1. **Tag/branch de referência:** criar tag/branch `stage0-cpp-final` no commit final estável do Stage 0 C++ (fallback contra bugs escapados).
2. **Stage 0 (C++):** compila `compiler/project.toml` e linka com `libemux_backend` → gera `emux_stage1.exe`.
3. **Stage 1 (`emux_stage1.exe`):**
   - Compila testes unitários pequenos (`init`, `hello world`, `exec_*`).
   - Passa `tests/suite.json` inteira (executada pelo `TestRunner` C++).
   - Compila o **próprio** `compiler/project.toml` → gera `emux_stage2.exe`.
4. **Stage 2 (`emux_stage2.exe`):**
   - Passa 100% da suíte `tests/suite.json`.
   - Compila `emux_stage3.exe` e compara hashes/saída com `emux_stage2.exe` (ponto fixo).
5. **Cutover:** arquivar/remover apenas o frontend C++ antigo (mantendo `ExirOptimizer`, `AsmJit`, `BuiltinLinker`, `libtcc` e `TestRunner` em C++).

---

## 5. Riscos Técnicos e Mitigações

| Risco | Impacto | Mitigação |
|---|---|---|
| Complexidade de generics completas + `qN.S` no Stage 0 | Pode atrasar Fase A/C | Cobrir casos críticos primeiro (`vec<T>`, `hashmap<K,V>`, `slice<T>`, `qN.S` em args genéricos) com testes dedicados |
| Bugs de alinhamento/ABI entre Emux e `emux_backend.h` | Crash difícil de depurar | Asserts estáticos de `sizeof`/`offsetof` nos dois lados (`static_assert` em C++ e teste de layout em Emux) |
| Deadlock ou saída travada em `std::io` / `file_stream` | Travamento em multithread | `LockNode` estrutural garante `unlock()` em todo caminho de saída; `atomic<u32>` spinlock com `yield` |
| `shared_thread` em retornos antecipados / exceções | Estado falso-travado ou corrida | Rastrear fluxo de controle no checador `Q19`; tratar `join()` em ramos `if`/`else` de forma conservadora |
| Performance do frontend Stage 1 | Compilação lenta | `string_interner` (`sym_id : u32`), `arena` bump-alloc, `job_system` por fase e zero syscalls por caractere |
| Suporte `x86` (32-bit) no `BuiltinLinker` | Quebrar `--target x86-*` ao remover GCC | Validar/completar PE32 e ELF32 no `BuiltinLinker` na Fase B antes de remover `GccLinker` |
| Divergência entre `main` e `feat/self-hosted-frontend` | Conflitos grandes | Concluir Fases A, B e C em `main` antes de iniciar código da Fase D |

---

## 6. Decisões Registradas (`Q1`–`Q21` — Todas Fechadas)

- **Q1 (`TccLinker`):** Removido junto com NASM e GCC. **`BuiltinLinker` é o único linker**. `libtcc` permanece para `cimport` e `.c` em `sources`.
- **Q2 (`arch` + `target`):** Manter `x86` e `x86_64`, unificando `--arch` e `--target` numa única flag `--target` estilo Clang (ex.: `x86_64-windows-pe`, `x86-linux-elf`).
- **Q3–Q5 (`std::io`):** `out_guard`/`in_guard` separado retornado por `lock()` (reaproveita código entre `cout`/`cerr`/`cin`); nomes **`cout`/`cerr`/`cin`**; sincronização via **`atomic<u32>`** (spinlock + `yield`).
- **Q6–Q8 (`std::io`):** código de status estruturado (`std::status`, ver Q14); buffer estático **`B4096`**; `cerr` **unbuffered**; **`\n` NÃO causa flush** — apenas `flush()`, buffer cheio, sincronização cruzada `cin`/`cout`/`cerr` ou encerramento do programa (via hook de saída). Caminho sem lock via `write_unsafe(...)`.
- **Q9–Q10 (`std::str`):** comparação em **2 fases** para `bN` vs `bM`: compara os primeiros `min(N, M)` bytes; se iguais, verifica os bytes restantes do maior — se qualquer byte for `!= 0`, retorna diferente/`false`; se todos forem `0`/NUL, retorna `0`/`true`. `str_view` disponível para empréstimos zero-copy.
- **Q11 (Generics):** implementar **generics completas** (structs e funções), tratando explicitamente a sintaxe **`qN.S` / `QN.S`**.
- **Q12 (`std/sys/`):** abstrações de SO desde o início (`std/sys/win32.emx` e `std/sys/linux.emx`) já na Fase C.
- **Q13 (Métodos Go-style):** auto-ref (`s` → `&s`) e auto-deref (`p` → `*p`) automáticos na chamada `s.metodo(x)`.
- **Q14 (Código de status):** `std::status` como **tipo nominal restrito (`[[restrict]]`)** com métodos próprios (`is_ok()`, `is_err()`, `severity()`, `facility()`, `code()`), carregando severidade, subsistema/facilidade e código específico — **sem usar o nome `HRESULT`**.
- **Q15 (Paralelismo no Stage 1):** implementar o **`job_system` (Ideia 5)** logo de início no frontend Emux.
- **Q16 (Diretório Stage 1):** `compiler/` na raiz do repositório.
- **Q17 (Escopo e corte do Stage 0):** manter o Stage 0 C++ numa tag/branch de referência (`stage0-cpp-final`). Nesta 1ª etapa, apenas o **Frontend** (`CLI`, `project.toml`, `lexer`, `preprocessor`, `parser`, `semantic`, `lowering`, `job_system`) vai para Emux; **`ExirOptimizer`**, **`AsmJit`**, **`BuiltinLinker`**, **`libtcc`** e **`TestRunner`** permanecem em C++.
- **Q18 (Convenção de nomes na `std/`):** usar **`snake_case` em praticamente tudo, incluindo tipos/structs** (`str_view`, `str_buf`, `out_guard`, `in_guard`, `arena`, `status`, `file_stream`), mantendo uma experiência próxima de C/C++ com nomes compactos onde natural (`strcmp`, `strlen`, `memcpy`, `memset`, `memcmp`) e divergências explícitas apenas onde necessário para garantir *thread-safety* (ex.: `lock()` → guard e sufixo `_unsafe`).
- **Q19 (Estados de variáveis para segurança parcial estilo Rust):** `normal`, `borrowed_read` (cópia ou parâmetro `[[const]]`, com propagação de `const` para ponteiros), `borrowed_mut` (padrão em `&x`, durando até o último uso do ponteiro — estilo NLL), `locked`, `shared_thread` (até `f.join()`, com cuidado em caminhos de exceção/saída) e `moved`; atributo **`[[unsafe]]`** como escape hatch; versão mínima na Fase C (C++) e completa em Emux (Fase D).
- **Q20 (`LockNode` estrutural com `.` implícito):** estender `lock expr { ... }` para funcionar com qualquer `struct` (ou `struct*`) que defina `lock()`/`unlock()`, permitindo acessar os membros do retorno com `.` (`lock std::cout() { .write("...") }`) e garantindo `unlock()` em todos os caminhos de saída (`fim`, `return`, `break`, `continue`).
- **Q21 (Conversão explícita universal ↔ `bN` e `std::alloc` com metaprogramação):** todos os tipos podem ser convertidos explicitamente para `bN`/`BN` e vice-versa; `std::alloc` oferece `alloc` (tamanho constante → `bN` via metaprogramação) e `alloc_unsafe` (tamanho dinâmico → `u8*`).

---

## 7. Ideias de Melhoria para a Reescrita (Oportunidades do Stage 1)

A reescrita do frontend em Emux é o momento ideal para corrigir gargalos estruturais do Stage 0 C++ sem carregar dívida técnica:

1. **String Interning + Tokens Ultra-Compactos (16 bytes):**
   - No lexer Emux, cada `token` guarda apenas `(kind : u16, flags : u16, sym_or_len : u32, offset : u32, file_id : u32)` = 16 bytes fixos.
   - Identificadores são internados imediatamente (`sym_id : u32`): comparação de nomes, palavras-chave e lookup em `hashmap` vira um único `cmp` de 32 bits em vez de `strcmp`.
2. **Spans por Byte Offset (`file_id + offset + len`) + Mapa de Linhas Lazy:**
   - Não calcular `line`/`col` em todo caractere no lexer; guardar apenas `offset` e um array de offsets de `\n` por arquivo.
   - `line`/`col` só é calculado quando realmente houver erro/aviso diagnóstico — acelera o lexer em projetos grandes.
3. **AST Plana / Data-Oriented (SoA parcial):**
   - Guardar nós em arrays contíguos por família ou com payload fixo (`node_id : u32`) dentro da `arena` da unidade.
   - Elimina centenas de milhares de `std::unique_ptr` / `malloc` individuais do C++ e melhora brutalmente a localidade de cache L1/L2.
4. **Fronteira Limpa de Fase para Cache Incremental (Preparação da Ideia 7):**
   - Como o `job_system` já isola `parse`, `typecheck`, `lower` por módulo, calcular um **`interface_hash`** (só declarações públicas, sem corpos nem números de linha) desde o início permite *early cutoff* futuro quase de graça.
5. **Diagnósticos Ricos com Snippet Visual:**
   - Aproveitando o `std::cout()`/`std::cerr()` com `lock` e `status`, emitir diagnósticos com linha do código-fonte, sublinhado `~~~^^^`, código `[E0XXX]`, dica (`help:`) e agrupamento por módulo sem intercalação entre threads do `job_system`.
6. **Geração Automática do Header C ABI / Teste de Layout:**
   - Um pequeno comando/teste de sanidade valida `sizeof`/`offsetof` de cada struct em `emux_backend.h` contra a visão do Emux — elimina uma classe inteira de bugs silenciosos na fronteira C++ ↔ Emux.
7. **Sem `include` textual repetido dentro da compilação:**
   - O `preprocessor` cacheia o conteúdo bruto (e resultado de header guard `#ifndef` / `#pragma once`) em memória compartilhada read-only entre workers do `job_system`, evitando reler o mesmo arquivo do disco dezenas de vezes.
8. **Modo `--verify-stages` (Differential Testing Stage 0 vs Stage 1):**
   - Durante a transição na branch `feat/self-hosted-frontend`, permitir comparar automaticamente a saída Exir / diagnósticos entre `emux_stage0` (C++) e `emux_stage1` (Emux) em qualquer teste da suíte, acelerando drasticamente a caça a regressões.
