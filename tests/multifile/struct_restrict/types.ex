[Types]

[[packed]]
global struct Pair {
    a : u16,
    b : u16
}

[[packed]]
[[restrict(off)]]
global struct Twin {
    a : u16,
    b : u16
}

// [[restrict]] propaga-se cross-module: exige a struct nominal exata.
global SumStrict([[restrict]] p : Pair) i32 {
    return p.a + p.b
}

// Sem [[restrict]], aceita uma struct estruturalmente equivalente ([[restrict(off)]]).
global SumLoose(p : Pair) i32 {
    return p.a + p.b
}