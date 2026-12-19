// case: implicit_sites (exit 42)
// Ideia 17: cada ocorrencia de i(auto)/u(auto)/etc. infere a largura no seu
// proprio ponto de uso. Locais, atribuicoes posteriores, returns, usings sem
// [[const]], ternarios e call sites de template implicito nao partilham a
// largura de outras ocorrencias da mesma classe.

[Main]

using MyInt = i(auto)
[[const]] using ConstInt = i(auto)

struct Pair {
    a : i32
    b : i32
}

global Sum(a : i(auto), b : i(auto)) i(auto) {
    return a + b
}

global Start() i32 {
    // Literais usam a largura exata do valor, nao a largura minima do
    // literal como i64/u8.
    local a : i(auto) = 5
    if (bitsof(a) != 4) { return 1 }

    local b : i(auto) = 255
    if (bitsof(b) != 9) { return 2 }

    local c : u(auto) = 255
    if (bitsof(c) != 8) { return 3 }

    local d : i(auto) = -1
    if (bitsof(d) != 2) { return 4 }

    // Alternativa de classe: o sinal escolhe i.
    local e : (u || i)(auto) = -1
    if (bitsof(e) != 2) { return 5 }

    // Local sem inicializador, inferido na atribuicao posterior.
    local f : i(auto)
    f = 255
    if (bitsof(f) != 9) { return 6 }

    // Duas ocorrencias da mesma classe no mesmo escopo sao independentes.
    local g : i(auto) = 1
    local h : i(auto) = 1000
    if (bitsof(g) != 2) { return 7 }
    if (bitsof(h) != 11) { return 8 }

    // using sem [[const]]: cada uso infere independentemente.
    local i : MyInt = 42
    local j : MyInt = 42
    if (bitsof(i) != 7) { return 9 }
    if (bitsof(j) != 7) { return 10 }

    // using [[const]]: largura global inferida dos inicializadores.
    local k : ConstInt = 300
    local l : ConstInt = 10
    if (bitsof(k) != 10) { return 11 }
    if (bitsof(l) != 10) { return 12 }

    // Ternario: unifica com o tipo comum dos ramos.
    local m : i(auto) = 1 > 0 ? 7 : 9
    if (bitsof(m) != 8) { return 13 }

    // Chamadas do mesmo template implicito tem larguras independentes.
    if (bitsof(Sum(static_cast<i8>(1), static_cast<i8>(2))) != 8) { return 14 }
    if (bitsof(Sum(static_cast<i32>(1), static_cast<i32>(2))) != 32) { return 15 }

    // Struct continua a funcionar com locais inferidos no mesmo escopo.
    local p : Pair = { a, g }
    if (p.a + p.b != 6) { return 16 }

    return 42
}
