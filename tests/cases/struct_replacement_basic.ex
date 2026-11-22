// struct_replacement_basic.ex
// Replacement (ideia 2): hierarquia sem vtable.
// Derived herda todos os campos de Base nos mesmos offsets; os campos proprios
// de Derived seguem logo a seguir. Zero Runtime Bloat: sem vtable, sem ponteiro
// oculto. Resultado esperado: 1+2 + 3+4+5 = 15
[Main]

[[packed]]
struct Base {
    a : u8,
    b : u8
}

[[packed]]
struct Derived : Base {
    c : u8,
    d : u8,
    e : u8
}

global Start() i32 {
    local d : Derived
    d.a = 1
    d.b = 2
    d.c = 3
    d.d = 4
    d.e = 5
    return d.a + d.b + d.c + d.d + d.e
}
