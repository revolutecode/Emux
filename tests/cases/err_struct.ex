// case: struct_nominal_error
[Case_struct_nominal_error]

struct A {
    x : u32
}

struct B {
    x : u32
}

global Start() i32 {
    local a : A
    local b : B
    a = b
    return 0
}

// case: struct_aggregate_count_error
[Case_struct_aggregate_count_error]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

global Start() i32 {
    local p : Pair = { 1 }
    return p.a
}

// case: struct_aggregate_range_error
[Case_struct_aggregate_range_error]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

global Start() i32 {
    local p : Pair = { 70000, 2 }
    return p.a
}

// case: struct_byval_size_error
[Case_struct_byval_size_error]

struct Big {
    a : u32,
    b : u32,
    c : u32
}

global Use(b : Big) i32 {
    return b.a
}

global Start() i32 {
    local x : Big
    return Use(x)
}

// case: struct_byval_import_error
[Case_struct_byval_import_error]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

[[dllimport("kernel32")]]
global Native(p : Pair) i32

global Start() i32 {
    local p : Pair
    return Native(p)
}

// case: struct_restrict_layout_error
[Case_struct_restrict_layout_error]

[[packed]] struct A { x : u16, y : u16 }
[[packed]] [[unrestrict]] struct B { x : u16, y : u16 }

// [[restrict]] rejeita uma struct apenas com o mesmo layout: exige o tipo
// nominal exato, mesmo que B seja estruturalmente equivalente via [[unrestrict]].
global Take([[restrict]] a : A) i32 {
    return a.x + a.y
}

global Start() i32 {
    local b : B = { 10, 20 }
    return Take(b)
}

// case: struct_restrict_aggregate_error
[Case_struct_restrict_aggregate_error]

[[packed]] struct Pair { a : u16, b : u16 }

// [[restrict]] exige identidade nominal: um literal agregado anonimo nao tem
// nome de tipo, pelo que e rejeitado como argumento.
global Sum([[restrict]] p : Pair) i32 {
    return p.a + p.b
}

global Start() i32 {
    return Sum({ 10, 20 })
}

// case: struct_to_buffer_error
[Case_struct_to_buffer_error]

[[packed]] struct Pair { a : u16, b : u16 }

// O buffer alvo tem de ser de tamanho igual ou superior ao da struct:
// B2 (2 bytes) nao cabe a struct de 4 bytes -> erro de compilacao.
global Start() i32 {
    local s : Pair = { 258, 513 }
    local buf : B2 = s
    return buf[0]
}

// case: struct_replacement_cycle_error
// struct_replacement_cycle_error.ex
// Replacement (ideia 2): ciclo de heranca deve ser rejeitado como erro de
// compilacao. 'A : B' e 'B : A' cria um ciclo. O compilador deteta o ciclo
// com a mesma logica de m_ComputingStructs ja usada para campos aninhados.
[Case_struct_replacement_cycle_error]

struct A : B {
    x : u8
}

struct B : A {
    y : u8
}

global Start() i32 {
    return 0
}

[Main]

global Start() i32 {
    return 0
}
