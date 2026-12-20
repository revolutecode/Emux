# Ponteiros de Função (Exir V3.2)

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
%t0 = addr @Main_println$b592
```

O tipo do resultado é `void*` (ponteiro opaco).

### CallPtr

Chamada indireta via ponteiro de função é representada como `OpCode::CallPtr`:

```
%t1 = callptr %t0(i32, u32)
```

`Operands[0]` é o valor do ponteiro da função (obtido via `Addr` + `Load` da
variável). `Extra->Arguments` contém os argumentos da chamada.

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

Quatro geradores (x64/x86 NASM, AsmJit x64/x86):
- `Addr` de símbolo: `lea reg, [símbolo]`
- `CallPtr`: carrega ponteiro para registo livre, `call reg`

## Limitações

- Inicializador de ponteiro de função em globais não é suportado
  (`Global::InitialData` só tem bytes sem relocações).
- Arrays de function pointers `(^(args) tipo)[N]` não são implementados.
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
