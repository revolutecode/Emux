// case: noframe_frameless
// Funcao [[noframe]] com locais e parametros: deve usar prologo frameless rsp-relative.

[Main]

[[noframe]]
global Add(i32 a, i32 b) i32 {
    local r : i32 = a + b
    return r
}

[[noframe]]
global Mul(i32 a, i32 b) i32 {
    local r : i32 = a * b
    local s : i32 = r + 1
    return s
}

global Start() i32 {
    return Add(3, 4) + Mul(5, 6)
}
