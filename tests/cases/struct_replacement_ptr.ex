// struct_replacement_ptr.ex
// Replacement (ideia 2): ponteiro Base* sobre regiao Derived.
// Derived ocupa o mesmo endereco que Base; funcoes sobre Base* funcionam
// diretamente sobre &Derived sem vtable ou runtime bloat.
// Leitura e escrita atraves de ponteiro Base* refletem-se em Derived.
// Resultado esperado: (11 + 22) + (50 + 22) = 33 + 72 = 105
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

global SumBasePtr(Base* p) i32 {
    return p.x + p.y
}

global Start() i32 {
    local d : Derived
    d.x = 11
    d.y = 22
    d.z = 33
    local ptr : Base* = &d
    local s1 : i32 = SumBasePtr(&d)
    // Mutacao atraves de Base* reflete-se em Derived:
    ptr.x = 50
    local s2 : i32 = SumBasePtr(ptr)
    return s1 + s2
}
