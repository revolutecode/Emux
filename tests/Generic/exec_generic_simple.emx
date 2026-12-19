// case: generic_simple
// Funcoes genericas com sintaxe <T>: instanciacao por tipo concreto,
// locais do tipo T e chamadas genericas aninhadas.

[Main]

global Identity<T>(x : T) T {
    local copy : T = x
    return copy
}

global Add<T>(a : T, b : T) T {
    local sum : T = a + b
    return sum
}

global Twice<T>(x : T) T {
    return Add<T>(x, x)
}

global Start() i32 {
    local a : i32 = Identity<i32>(20)
    local b : i32 = Twice<i32>(11)
    return a + b
}
