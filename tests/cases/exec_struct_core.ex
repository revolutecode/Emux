// case: struct_aggregate (exit 112)
[Case_struct_aggregate]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

[[packed]]
struct Wrap {
    inner : Pair,
    tag : u8
}

global g : Pair

global Start() i32 {
    local p : Pair = { 5, 7 }
    p = { 10, 20 }
    g = { 1, 2 }
    local w : Wrap = { { 3, 4 }, 9 }
    w.inner = { 30, 40 }
    return p.a + p.b + g.a + g.b + w.inner.a + w.inner.b + w.tag
}


// case: struct_aggregate_natural (exit 4)
[Case_struct_aggregate_natural]

struct Rec {
    a : u8,
    b : u32
}

global Start() i32 {
    local r : Rec = { 1, 512 }
    r.a = 2
    return r.a + r.b / 256
}


// case: struct_aggregate_nested_copy (exit 18)
[Case_struct_aggregate_nested_copy]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

[[packed]]
struct Wrap {
    inner : Pair,
    tag : u8
}

global Start() i32 {
    local q : Pair = { 8, 9 }
    local w : Wrap = { q, 1 }
    return w.inner.a + w.inner.b + w.tag
}


// case: struct_align (exit 5)
[Case_struct_align]

[[align(16)]]
struct Aligned {
    a : u8,
    b : u8
}

global g : Aligned

global Start() i32 {
    g.a = 2
    g.b = 3
    return g.a + g.b
}


// case: struct_basic (exit 54)
[Case_struct_basic]

[[packed]]
struct Teste {
    x : u24,
    y : u8
}

global g : Teste

global Start() i32 {
    local s : Teste
    s.x = 5
    s.y = 7
    g.x = 10
    g.y = 20
    local t : Teste = s
    return s.x + s.y + g.x + g.y + t.x + t.y
}


// case: struct_byval (exit 37)
[Case_struct_byval]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

global Sum(p : Pair) i32 {
    return p.a + p.b
}

global Make() Pair {
    local r : Pair = { 3, 4 }
    return r
}

global Start() i32 {
    local p : Pair = { 10, 20 }
    local q : Pair = Make()
    return Sum(p) + Sum(q)
}


// case: struct_byval_mutate (exit 104)
[Case_struct_byval_mutate]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

global Mutate(p : Pair) i32 {
    p.a = 99
    return p.a
}

global Start() i32 {
    local p : Pair = { 5, 6 }
    local m : i32 = Mutate(p)
    return p.a + m
}


// case: struct_byval_natural (exit 3)
[Case_struct_byval_natural]

struct Rec {
    a : u32,
    b : u32
}

global GetB(r : Rec) i32 {
    return r.b / 256
}

global Make() Rec {
    local r : Rec = { 1, 512 }
    return r
}

global Start() i32 {
    local r : Rec = Make()
    return r.a + GetB(r)
}


// case: struct_local (exit 7)
[Case_struct_local]

local struct Secret {
    a : u8,
    b : u8
}

global Start() i32 {
    local s : Secret = { 3, 4 }
    return s.a + s.b
}


// case: struct_natural (exit 112)
[Case_struct_natural]

struct Inner {
    a : u8,
    b : u32
}

struct Outer {
    inner : Inner,
    c : u8
}

global Start() i32 {
    local o : Outer
    o.inner.a = 3
    o.inner.b = 100
    o.c = 9
    return o.inner.a + o.inner.b + o.c
}


// case: struct_replacement_assign (exit 30)
// struct_replacement_assign.ex
// Replacement (ideia 2): atribuicao de Derived para Base (slice copy).
// Uma variavel Base recebe os primeiros SizeBytes de Derived -- semanticamente
// identico a copiar o bloco inicial. Resultado esperado: 10 + 20 = 30
[Case_struct_replacement_assign]

[[packed]]
struct Base {
    x : u8,
    y : u8
}

[[packed]]
struct Derived : Base {
    z : u8
}

global ReadBase(b : Base) i32 {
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


// case: struct_replacement_basic (exit 15)
// struct_replacement_basic.ex
// Replacement (ideia 2): hierarquia sem vtable.
// Derived herda todos os campos de Base nos mesmos offsets; os campos proprios
// de Derived seguem logo a seguir. Zero Runtime Bloat: sem vtable, sem ponteiro
// oculto. Resultado esperado: 1+2 + 3+4+5 = 15
[Case_struct_replacement_basic]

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


// case: struct_replacement_func (exit 15)
// struct_replacement_func.ex
// Replacement (ideia 2): funcao que aceita Base aceita tambem Derived por valor.
// Funções de replacement nunca sao inline; a verificação e so comptime.
// Resultado esperado: 7 + 8 = 15
[Case_struct_replacement_func]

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
global SumBase(b : Base) i32 {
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


// case: struct_replacement_ptr (exit 105)
// struct_replacement_ptr.ex
// Replacement (ideia 2): ponteiro Base* sobre regiao Derived.
// Derived ocupa o mesmo endereco que Base; funcoes sobre Base* funcionam
// diretamente sobre &Derived sem vtable ou runtime bloat.
// Leitura e escrita atraves de ponteiro Base* refletem-se em Derived.
// Resultado esperado: (11 + 22) + (50 + 22) = 33 + 72 = 105
[Case_struct_replacement_ptr]

[[packed]]
struct Base {
    x : u8,
    y : u8
}

[[packed]]
struct Derived : Base {
    z : u8
}

global SumBasePtr(p : Base*) i32 {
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


// case: struct_restrict_nominal (exit 30)
[Case_struct_restrict_nominal]

[[packed]] struct Pair { a : u16, b : u16 }

// [[restrict]] exige a identidade nominal exata: o argumento e do mesmo tipo.
global Sum([[restrict]] p : Pair) i32 {
    return p.a + p.b
}

global Start() i32 {
    local p : Pair = { 10, 20 }
    return Sum(p)
}


// case: struct_unrestrict (exit 10)
[Case_struct_unrestrict]

[[restrict(off)]]
struct A {
    x : u32,
    y : u32
}

struct B {
    x : u32,
    y : u32
}

global Start() i32 {
    local a : A
    local b : B
    b.x = 4
    b.y = 6
    a = b
    return a.x + a.y
}


// case: struct_unrestrict_arg (exit 30)
[Case_struct_unrestrict_arg]

[[packed]] struct A { x : u16, y : u16 }
[[packed]] [[restrict(off)]] struct B { x : u16, y : u16 }

// Sem [[restrict]], o parametro aceita uma struct estruturalmente equivalente
// ([[restrict(off)]] de qualquer dos lados), tal como na copia por bloco.
global Take(a : A) i32 {
    return a.x + a.y
}

global Start() i32 {
    local b : B = { 10, 20 }
    return Take(b)
}


[Main]
import Case_struct_aggregate
import Case_struct_aggregate_natural
import Case_struct_aggregate_nested_copy
import Case_struct_align
import Case_struct_basic
import Case_struct_byval
import Case_struct_byval_mutate
import Case_struct_byval_natural
import Case_struct_local
import Case_struct_natural
import Case_struct_replacement_assign
import Case_struct_replacement_basic
import Case_struct_replacement_func
import Case_struct_replacement_ptr
import Case_struct_restrict_nominal
import Case_struct_unrestrict
import Case_struct_unrestrict_arg

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_struct_aggregate::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_aggregate_natural::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_aggregate_nested_copy::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_align::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_basic::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_byval::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_byval_mutate::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_byval_natural::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_local::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_natural::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_replacement_assign::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_replacement_basic::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_replacement_func::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_replacement_ptr::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_restrict_nominal::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_unrestrict::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_unrestrict_arg::Start()) & 255)) % 251
    return acc
}
