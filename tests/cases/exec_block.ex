// case: block_cmp_content (exit 10)
[Case_block_cmp_content]

// O conteudo manda antes do desempate: aqui os tamanhos differentes dariam
// 'p > q', mas o terceiro byte ('B' contra 'C') decide primeiro.
global p : B5 = "ABB"
global q : B4 = "ABC"
global x : B5 = "ABZ"
global y : B4 = "ABC"

global Start() i32 {
    local r : i32 = 0

    if (p > q) { r = r + 1 }
    if (p < q) { r = r + 2 }
    if (p == q) { r = r + 4 }
    if (x > y) { r = r + 8 }
    if (x < y) { r = r + 16 }

    // 2 + 8
    return r
}


// case: block_cmp_equal (exit 43)
[Case_block_cmp_equal]

// Mesma capacidade: o tamanho nao decide nada, sao os bytes que falam.
global a : B4 = "AB"
global b : B4 = "AB"
global c : B4 = "AC"

global Start() i32 {
    local r : i32 = 0

    if (a == b) { r = r + 1 }
    if (a != c) { r = r + 2 }
    if (a == c) { r = r + 4 }
    if (a < c) { r = r + 8 }
    if (a > c) { r = r + 16 }
    if (a <= b) { r = r + 32 }

    // 1 + 2 + 8 + 32
    return r
}


// case: block_cmp_local (exit 3)
[Case_block_cmp_local]

// Blocos no frame passam pelos mesmos slots que os parametros: o cmpmem tem de
// ler enderecos de [rbp-of], nao de simbolos estaticos.
global Start() i32 {
    local a : B4 = "AB"
    local b : B4 = "AB"
    local c : B3 = "AC"

    local r : i32 = 0

    if (a == b) { r = r + 1 }
    if (a < c) { r = r + 2 }
    if (a > c) { r = r + 4 }

    return r
}


// case: block_cmp_size (exit 54)
[Case_block_cmp_size]

// Capacidades diferentes: '==' e '!=' dobram-se em compilacao porque o
// conteudo nao pode empatar. Nas restantes, os 3 bytes comuns empatam e e
// o desempate estatico (sinal de 5 - 4) que decide.
global big : B5 = "ABC"
global small : B4 = "ABC"

global Start() i32 {
    local r : i32 = 0

    if (big == small) { r = r + 1 }
    if (big != small) { r = r + 2 }
    if (big > small) { r = r + 4 }
    if (big < small) { r = r + 8 }
    if (big >= small) { r = r + 16 }
    if (small <= big) { r = r + 32 }

    // 2 + 4 + 16 + 32
    return r
}


// case: block_cmp_slice (exit 30)
[Case_block_cmp_slice]

// Slices sao blocos com a capacidade restante: 'a' tem 8 bytes, 'b + 1' tem 7,
// e o conteudo dos 7 comuns coincide byte a byte. Decide o desempate de 8 - 7.
global a : B8 = "XYZ"
global b : B8 = "QXYZ"

global Start() i32 {
    local r : i32 = 0

    if (a == (b + 1)) { r = r + 1 }
    if (a > (b + 1)) { r = r + 2 }
    if ((b + 1) < a) { r = r + 4 }
    if ((a + 1) != (b + 2)) { r = r + 8 }
    if ((a + 2) > (b + 3)) { r = r + 16 }

    // 2 + 4 + 8 + 16
    return r
}


[Main]
import Case_block_cmp_content
import Case_block_cmp_equal
import Case_block_cmp_local
import Case_block_cmp_size
import Case_block_cmp_slice

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_block_cmp_content::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_block_cmp_equal::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_block_cmp_local::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_block_cmp_size::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_block_cmp_slice::Start()) & 255)) % 251
    return acc
}
