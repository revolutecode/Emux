// struct_replacement_assign.ex
// Replacement (ideia 2): atribuicao de Derived para Base (slice copy).
// Uma variavel Base recebe os primeiros SizeBytes de Derived -- semanticamente
// identico a copiar o bloco inicial. Resultado esperado: 10 + 20 = 30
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

global ReadBase(Base b) i32 {
    return b.x + b.y
}

global Start() i32 {
    local d : Derived
    d.x = 10
    d.y = 20
    d.z = 99
    // Atribuicao de Derived a Base: valida porque Derived deriva de Base
    local b : Base = d
    return ReadBase(b)
}
