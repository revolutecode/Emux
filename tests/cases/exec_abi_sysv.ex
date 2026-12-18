// case: abi_sysv - convencao de chamada SysV em x86_64
// chama funcao com [[abi("sysv")]] e verifica passagem de argumentos

[Main]

[[abi("sysv")]]
global sysv_add(a : i32, b : i32) i32 {
    return a + b
}

[[abi("sysv")]]
global sysv_mul(a : i32, b : i32, c : i32, d : i32, e : i32, f : i32) i32 {
    return a * b + c * d + e * f
}

global Start() i32 {
    local r : i32

    r = sysv_add(3, 4)
    if (r != 7) { return 1 }

    r = sysv_mul(2, 3, 4, 5, 6, 7)
    if (r != 2*3 + 4*5 + 6*7) { return 2 }

    return 0
}
