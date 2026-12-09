// case: noframe_frameless
// Funcoes [[frame(off)]] com parametros em registradores (<=4): prologo frameless rsp-relative.
// Funcoes com 5+ parametros (empilhados) usam frame pointer como fallback.

[Main]

[[frame(off)]]
global Add(a : i32, b : i32) i32 {
    local r : i32 = a + b
    return r
}

[[frame(false)]]
global Mul(a : i32, b : i32) i32 {
    local r : i32 = a * b
    local s : i32 = r + 1
    return s
}

global Start() i32 {
    return Add(3, 4) + Mul(5, 6)
}
