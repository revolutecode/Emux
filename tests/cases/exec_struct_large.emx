// Arrays e structs de qualquer tamanho por valor.
// Agregados que nao cabem na palavra nativa viajam por ponteiro oculto:
// o chamador passa uma copia propria (byval) e o retorno usa o ponteiro do
// chamador (sret). O callee trabalha sempre sobre uma regiao sua, por isso
// mutacoes nao chegam ao chamador. Structs ate a palavra mantem o carrier.
//
// Resultado esperado: 237.

[Main]

struct Big {
    a : u32,
    b : u32,
    c : u32
}

[[packed]]
struct Wide {
    a : u64,
    b : u64,
    c : u64
}

struct Row {
    vals : i32[4]
}

struct Box {
    inner : Big,
    tag : u32
}

global ReadBig(v : Big) i32 {
    return v.a + v.b + v.c
}

global MutateBig(v : Big) i32 {
    v.a = 100
    return v.a
}

// Quatro inteiros mais o ponteiro de retorno oculto: o sret cai na pilha.
global MakeBig(a : u32, b : u32, c : u32, tag : u32) Big {
    local r : Big
    r.a = a
    r.b = b
    r.c = c + tag
    return r
}

global PassThrough(v : Big) Big {
    v.b = v.b + 1
    return v
}

global SumArr(v : i32[4]) i32 {
    return v[0] + v[1] + v[2] + v[3]
}

global MakeArr(base : i32) i32[4] {
    local r : i32[4]
    r[0] = base
    r[1] = base + 1
    r[2] = base + 2
    r[3] = base + 3
    return r
}

global SumRow(r : Row) i32 {
    return r.vals[0] + r.vals[3]
}

global MakeRow(a : i32, b : i32) Row {
    local r : Row
    r.vals[0] = a
    r.vals[1] = 0
    r.vals[2] = 0
    r.vals[3] = b
    return r
}

global ReadBox(b : Box) i32 {
    return ReadBig(b.inner) + b.tag
}

global SumWide(a : Wide, b : Wide) u64 {
    return a.a + b.c
}

global MakeWide(v : u64) Wide {
    local r : Wide
    r.a = v
    r.b = v + 1
    r.c = v + 2
    return r
}

global Start() i32 {
    local x : Big
    x.a = 1
    x.b = 2
    x.c = 3

    local r1 : i32 = ReadBig(x)      // 6
    local r2 : i32 = MutateBig(x)    // 100
    if (x.a != 1) { return 210 }     // copia isolada no callee

    local y : Big = MakeBig(10, 20, 30, 5)  // {10, 20, 35}
    if (y.a != 10) { return 211 }
    if (y.b != 20) { return 212 }
    if (y.c != 35) { return 213 }

    local z : Big = PassThrough(MakeBig(1, 2, 3, 0))  // {1, 3, 3}
    if (z.a != 1) { return 214 }
    if (z.b != 3) { return 215 }
    if (z.c != 3) { return 216 }

    local v : i32[4]
    v[0] = 1
    v[1] = 2
    v[2] = 3
    v[3] = 4

    local r3 : i32 = SumArr(v)       // 10
    if (v[0] != 1) { return 217 }    // array passado por copia

    local w : i32[4] = MakeArr(7)    // {7, 8, 9, 10}
    if (w[0] != 7) { return 218 }
    if (w[1] != 8) { return 219 }
    if (w[2] != 9) { return 220 }
    if (w[3] != 10) { return 221 }

    local r4 : u64 = SumWide(MakeWide(5), MakeWide(9))  // 5 + 11 = 16
    if (r4 != 16) { return 222 }

    local big : Wide = MakeWide(20)  // {20, 21, 22}
    if (big.a != 20) { return 223 }
    if (big.b != 21) { return 224 }
    if (big.c != 22) { return 225 }

    local row : Row = MakeRow(6, 9)
    if (SumRow(row) != 15) { return 226 }

    local box : Box
    box.inner.a = 2
    box.inner.b = 3
    box.inner.c = 4
    box.tag = 5
    if (ReadBox(box) != 14) { return 227 }

    // Chamada encadeada: o resultado array e logo argumento de outra chamada.
    if (SumArr(MakeArr(1)) != 10) { return 228 }

    return r1 + r2 + r3 + static_cast<i32>(r4) +
        y.c + z.a + z.b + z.c + v[3] + w[3] +
        SumRow(row) + row.vals[0] + row.vals[3] +
        ReadBox(box) - box.tag + SumArr(MakeArr(1))
}
