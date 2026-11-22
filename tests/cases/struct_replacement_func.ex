// struct_replacement_func.ex
// Replacement (ideia 2): funcao que aceita Base aceita tambem Derived por valor.
// Funções de replacement nunca sao inline; a verificação e so comptime.
// Resultado esperado: 7 + 8 = 15
[Main]

[[packed]]
struct Base {
    x : u8,
    y : u8
}

[[packed]]
struct Derived : Base {
    z : u8
}

// Funcao sobre Base -- nao [[inline]] (replacement function nunca inline)
global SumBase(Base b) i32 {
    return b.x + b.y
}

global Start() i32 {
    local d : Derived
    d.x = 7
    d.y = 8
    d.z = 42
    // Passa Derived onde Base e esperado; comptime OK, sem custo runtime
    return SumBase(d)
}
