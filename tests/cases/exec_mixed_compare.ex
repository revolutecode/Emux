// case: mixed_compare
// Comparacoes mistas: ponteiro vs inteiro nulo (null check) e inteiros wide
// unsigned (>64 bits).

[Main]

global buf : B32
global p : u8*
global q : u8*
global x : u128
global y : u128

global Start() i32 {
    local total : i32 = 0

    // Null pointer checks: ponteiro vs inteiro constante 0
    p = 0             // null pointer constant atribuida a ponteiro
    total = total + (p == 0)     // 1
    total = total + (0 == p)     // 1
    total = total + (p != 0)     // 0

    q = static_cast<u8*>(buf)    // ponteiro nao nulo (buffer decai para ponteiro)
    total = total + (q == 0)     // 0
    total = total + (q != 0)     // 1
    total = total + (0 == q)     // 0
    total = total + (0 != q)     // 1

    // Wide unsigned comparisons (>64 bits)
    x = 100
    y = 200
    total = total + (x < y)      // 1
    total = total + (x > y)      // 0
    total = total + (x == y)     // 0
    total = total + (x <= y)     // 1
    total = total + (x >= y)     // 0

    return total
}
