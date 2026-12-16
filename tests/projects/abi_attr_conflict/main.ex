// case: abi_attr_conflict - teste de conflito de atributos ABI
// [[stdcall]] + [[abi(1)]] sao atributos de ABI contraditórios -> deve gerar erro.
[Main]

[[stdcall]]
[[abi(1)]]
global conflicting() i32 {
    return 1
}

global Start() i32 {
    return conflicting()
}
