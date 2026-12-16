// case: abi_attr - teste do atributo [[abi]]
// Testa [[abi(0)]], [[abi("cdecl")]] e [[stdcall]] sem conflito.
[Main]

[[abi(0)]]
global f0() i32 {
    return 1
}

[[abi("cdecl")]]
global f1() i32 {
    return 2
}

[[stdcall]]
global f2() i32 {
    return 3
}

global Start() i32 {
    return f0() + f1() + f2()
}
