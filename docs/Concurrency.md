# Concorrência: atómicas, threads, futures e mutexes

Emux expõe concorrência directamente na linguagem, sem biblioteca externa:
`atomic<T>`, `thread`, `future<T>`, `lock`/`unlock` e `yield` são baixados para
instruções atómicas e helpers de runtime injectados por módulo.

## 1. Atómicas (`atomic<T>`)

`atomic<T>` usa a representação de `T` (sem cabeçalho escondido). Larguras
suportadas:

- x86_64: 1, 2, 4 e 8 bytes (`u8`/`i8`, `u16`/`i16`, `u32`/`i32`,
  `u64`/`i64`).
- x86: 1, 2 e 4 bytes directamente; 8 bytes por laço `cmpxchg8b`.

Operações:

```emux
local a : atomic<i32> = 0
local antigo : i32 = a.exchange(42)   // grava 42, devolve o valor antigo
local ganhou : u1 = a.cas(42, 100)    // compara com 42 e troca por 100
```

- `.cas(esperado, novo)` devolve `u1`: `1` se a troca ocorreu, `0` caso
  contrário; é baixado para `AtomicCas` (`lock cmpxchg`/`cmpxchg8b`).
- `.exchange(novo)` devolve o valor anterior e é uma única leitura-escrita
  atómica (RMW), baixada para `AtomicExchange`: `xchg` com memória em x86_64 e
  em x86 de 1/2/4 bytes (implicitamente atómico, sem `lock` explícito), e um
  ciclo `lock cmpxchg8b` em x86 para 8 bytes.
- A leitura/escrita directa de uma variável `atomic<T>` usa as instruções
  atómicas do backend (`AtomicLoad`/`AtomicStore`).
- `LOCK` é emitido explicitamente em `cmpXchg`/`cmpxchg`/`cmpxchg8b`; `xchg`
  com memória é implicitamente atómico e `mov`/`movzx` atómicos não usam
  `LOCK`.

## 2. Threads e futures

```emux
[Main]

global soma(a : i32, b : i32) i32 {
    return a + b
}

global Start() i32 {
    local f : future<i32> = thread soma(41, 1)
    return f.join() - 42
}
```

- `thread f(args)` avalia os argumentos, aloca um estado de future, cria uma
  thread de sistema e devolve `future<T>`, onde `T` é o retorno de `f`. Os
  argumentos são copiados para o estado antes de lançar a thread.
- O callee pode ser uma função direta (`thread soma(41, 1)`), uma variável
  ponteiro de função (`thread fp(2, 3)`) ou um elemento de array de ponteiros
  de função (`thread table[0](10, 20)`). O tipo de retorno de `future<T>` vem
  do tipo de retorno da função/ponteiro. O parser aplica `ParsePostfix` ao
  callee no ramo de `thread`, pelo que `table[0](args)` produz uma chamada
  indireta e o codegen usa `CallPtr`. O teste
  `tests/src/exec/exec_thread_funcptr.emx` cobre `thread fp` e
  `thread table[0]`; `tests/src/exec/exec_thread_direct_test.emx` cobre o
  spawn direto (`thread Add(2, 3)`). Ver
  [FunctionPointers.md](FunctionPointers.md).
- `future<T>.join()` espera que a thread termine, fecha o handle, devolve o
  resultado e **liberta o estado**. O future fica consumido: uma segunda
  chamada a `.join()` ou `.try_join()` sobre o mesmo future é inválida.
- `future<T>.try_join(timeout : u32) u1` espera até `timeout` milissegundos
  (`0xFFFFFFFF` = infinito). Devolve `1` se a thread terminou (e fecha o
  handle), `0` em caso de timeout; em caso de timeout o future continua válido
  e pode ser novamente esperado. Depois de um `try_join` bem-sucedido o estado
  e o resultado continuam guardados até `.join()` (que os lê e liberta).
- O tipo de retorno `T` pode ser escalar (incluindo escalares maiores que a
  palavra nativa), ponteiro, struct, array ou buffer. Os argumentos de `f`
  podem ser escalares, ponteiros, structs, arrays ou buffers, de qualquer
  tamanho:
  - structs que cabem numa palavra nativa viajam no carrier inteiro (como nas
    chamadas normais);
  - structs maiores, arrays, buffers e escalares largos viajam por ponteiro:
    o argumento é copiado para a área de dados do estado (*byval*) e o
    resultado é escrito numa área do estado cujo ponteiro fica em `state[1]`
    (*sret*).
- O estado do future tem o layout de palavras `usize`:
  `[0]` handle da thread, `[1]` resultado inline (escalar/ponteiro que cabe na
  palavra ou struct pequena em carrier) ou ponteiro para a área de resultado
  no próprio bloco, seguido de N slots de 8 bytes para os argumentos, a partir
  de `alignUp(2 * sizeof(usize), 8)`, e de uma área de dados alinhada a 8 bytes
  com as cópias *byval* e o resultado indirecto. Cada slot *byval* guarda um
  ponteiro para a cópia na área de dados. O lowering gera um thunk único
  `__emux_thread_thunk_<Modulo>_<n>` que carrega os argumentos, acrescenta o
  ponteiro de retorno oculto quando necessário, chama `f`, guarda o resultado
  (ou o ponteiro do resultado) em `state[1]` e termina.
- O estado é alocado com `GetProcessHeap`/`HeapAlloc` zerado e libertado por
  `__emux_future_free` (`HeapFree`) no fim de `.join()`, depois de o resultado
  ser copiado ou carregado para o chamador. Para resultados agregados,
  `.join()` copia os bytes para uma região local do chamador; para escalares
  largos, carrega o valor dessa região antes de libertar o estado.

## 3. Mutex e `yield`

```emux
[Main]

global mutex : atomic<u32> = 0
global contador : atomic<u32> = 0

global trabalho(n : i32) i32 {
    local i : i32 = 0
    while (i < n) {
        lock mutex {
            contador = contador + 1
        }
        i = i + 1
    }
    return n
}
```

- `lock mtx { ... }` adquire o mutex com `cas(0, 1)` em laço, cedendo o
  processador com `SwitchToThread()` entre tentativas; o bloco é executado com
  o mutex adquirido.
- `unlock mtx` liberta com `cas(1, 0)`.
- O mutex é uma variável/expressão lvalue inteira de 32 bits (habitualmente
  `atomic<u32>`), inicializada a `0`.
- `yield` chama `SwitchToThread()`, funcionando como dica não-bloqueante para
  o escalonador do sistema.

## 4. Runtime e plataformas

No Windows (PE), os helpers de runtime usam `kernel32`:

- `CreateThread`, `WaitForSingleObject`, `CloseHandle`;
- `GetProcessHeap`, `HeapAlloc`, `HeapFree`;
- `SwitchToThread`.

As declarações `[[dllimport("kernel32")]]` e `[[abi(stdcall)]]` vivem em
`runtime/runtime.emx`. O `CompilerDriver` carrega o runtime uma vez, preserva
os imports nativos e, ao injectar helpers clonados por módulo, propaga para
esse módulo apenas os imports realmente chamados pelas funções clonadas. O
mesmo módulo pode assim usar threads/mutex sem declarar `kernel32` à mão.

Os helpers disponíveis são:

- `__emux_thread_yield()`
- `__emux_mutex_lock(mtx : atomic<u32>*)` / `__emux_mutex_unlock(mtx : atomic<u32>*)`
- `__emux_future_alloc(bytes : usize) usize*`
- `__emux_future_free(handle : usize*)`
- `__emux_thread_create(thunk, state) usize*`
- `__emux_future_join(handle : usize*) usize`
- `__emux_future_try_join(handle : usize*, timeout : u32) u1`

Notas de portabilidade:

- Em x86 (32 bits), os agregados e resultados/argumentos por ponteiro seguem o
  mesmo ABI; o código gerado x86 foi validado por emissão de assembly/objecto
  (a ligação PE32 requer uma toolchain MinGW 32-bit não disponível neste
  ambiente). Escalares largos acima do suporte x86 do compilador continuam
  sujeitos às restantes regras de tipo da linguagem.
- `yield` é uma chamada de sistema (`SwitchToThread`), não uma suspensão de
  corrotina/fibra; o modelo actual é 1 thread de sistema por `thread`.
