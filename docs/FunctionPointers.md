# Ponteiros de Função (Exir V3.1)

## Visão Geral

Ponteiros de função permitem obter o endereço de uma função (`&função`) e
chamá-la indiretamente (`f(args)`). São implementados com a sintaxe
`^(args) tipo` (tipo à direita, sem sintaxe extra `tipo ^(args)`).

## Sintaxe

### Tipo de ponteiro de função

```
^(param1, param2, ...) retorno
```

Exemplos:
- `^(i32, i32) i32` — ponteiro para função que recebe dois i32 e devolve i32
- `^(B74, u32) i32` — ponteiro para função que recebe um buffer de 74 bytes e um u32, devolve i32
- `^() void` — ponteiro para função sem parâmetros que devolve void
- `^(b(auto), u32) i32` — template implícito com largura inferida

A regra `tipo ^(args)` está **errada**; apenas `^(args) tipo` é válida.

### Obtendo o endereço de uma função

`&nome` devolve o endereço da função `nome` como um ponteiro de função:

```emux
global println(text : b(auto), size : u32) i32 { ... }

local f : ^(B74, u32) i32 = &println
```

### Chamada indireta

Uma variável ponteiro de função pode ser chamada diretamente:

```emux
f(text, 74)
```

A chamada indireta não valida tipos de argumentos em tempo de compilação; o
tipo de retorno é o `SubType` do ponteiro de função.

### Declaração com inicializador

```emux
local f : ^(B74, u32) i32 = &println
```

### Atribuição

```emux
f = &outra_funcao
```

### Arrays de ponteiros de função

O tipo de ponteiro de função tem de ser parentizado antes do sufixo `[N]`:
`(^(args) tipo)[N]` é um array de `N` ponteiros de função.

```emux
local table : (^(i32) i32)[2]
table[0] = &double_it
table[1] = &triple_it
local r : i32 = table[0](7)   // chamada indireta pelo elemento
```

O sufixo `[N]` aplicado diretamente ao retorno (`^(args) tipo[N]`) é lido pelo
parser como um ponteiro para função que devolve `tipo[N]`, não como um array
de ponteiros de função. O teste `tests/src/exec/exec_funcptr_array.emx` cobre o
array e a chamada indireta pelo elemento.

O mesmo se aplica a `thread`:

```emux
local table : (^(i32, i32) i32)[2]
table[0] = &Add
table[1] = &Mul
local fut : future<i32> = thread table[0](10, 20)
```

Ver [Concurrency.md](Concurrency.md) e `tests/src/exec/exec_thread_funcptr.emx`.

## Templates Implícitos

Quando `&nome` refere-se a uma função com parâmetros de largura livre
(`i(auto)`, `u(auto)`, `b(auto)`, etc.), as larguras são inferidas a partir do
tipo alvo esperado (`^(params) retorno`). Por exemplo:

```emux
global println(text : b(auto), size : u32) i32 { ... }

local f : ^(B74, u32) i32 = &println
```

Aqui `b(auto)` é inferido como `B74` (74 bytes = 592 bits) a partir do tipo
alvo `^(B74, u32) i32`. A função é instanciada com o nome mangled
`Main::println$b592`.

## Representação Intermediária (Exir)

### Addr de função

O endereço de uma função é representado como `OpCode::Addr` com
`InstructionExtra::Text` contendo o símbolo resolvido (sem operandos ou
operando `None`):

```
%t0 = addr void* @Main::println$b592
```

O tipo do resultado é `void*` (ponteiro opaco).

### CallPtr

Chamada indireta via ponteiro de função é representada como `OpCode::CallPtr`:

```
%t1 = call_ptr i32 %t0 (i32 %arg0, u32 %arg1)
```

`Operands[0]` é o valor do ponteiro da função (obtido via `Addr` + `Load` da
variável ou de um elemento de array). `Extra->Arguments` contém os argumentos
da chamada. O tipo antes da lista é o tipo de retorno.

## Semântica

- `&função` é interceptado antes da análise do operando como variável,
  porque `AnalyzeVariableCall` falharia para funções não registradas como
  variáveis.
- O nome do operando é reescrito para o símbolo mangled resolvido.
- Para templates implícitos, o núcleo de `InstantiateImplicitTemplate` é
  reutilizado com os tipos de parâmetro do tipo esperado como `argumentTypes`.
- Chamada indireta tem prioridade sobre função de mesmo nome.
- Não há verificação de tipos de argumentos em chamada indireta.
- Não há registro em `FunctionCalls` para chamadas indiretas.

## Lowering

- `LowerUnary`: `AddressOf` de função emite `Addr` com `Extra->Text` =
  símbolo resolvido, registra em `calledFunctions`, `ResultTy = void*`.
- `LowerFunctionCall`: detecta callee variável `FunctionPointer`,
  obtém ponteiro via `GetValue(VariableCall)` (Addr + Load),
  emite `CallPtr` com `Operands[0]` = ponteiro do callee.
- `LookupType` tem fallback para sufixo após `::`.

## Codegen

Dois geradores (`AsmJitX64Generator` e `AsmJitX86Generator`):
- `Addr` de símbolo: `lea reg, [símbolo]`
- `CallPtr`: carrega ponteiro para registo livre, `call reg`

## Limitações

- Inicializador de ponteiro de função em globais não é suportado
  (`Global::InitialData` só tem bytes sem relocações).
- A sintaxe de array exige parênteses: `(^(args) tipo)[N]`. Sem parênteses,
  `^(args) tipo[N]` é interpretado como um ponteiro para função que devolve
  `tipo[N]`.
- Nenhuma verificação de tipo em chamada indireta.

## Exemplo

`examples/test.emx`:

```emux
global println(text : b(auto), size : u32) i32
{
  windows::console_out(text, size)
  return windows::console_out(std::Newline, 2)
}

global Start() u8 {
  local text : B74
  // ...
  local f : ^(B74, u32) i32 = &println
  f(text, 74)
  return 0
}
```
