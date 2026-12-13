// case: mixed_compare
// Comparacoes mistas completas: null pointer, wide signed/unsigned, float, fixed.
// Total esperado: 14. O 15 historico vinha de um bug de ABI no runtime C, que
// lia o 'spec' de __emux_f_cmp de um registo errado e tratava qualquer
// comparacao float como igual.

[Main]

global buf : B32
global p : u8*
global q : u8*
global x : u128
global y : u128
global xs : i128
global ys : i128
global fa : f32
global fb : f32
global ga : q32.16
global gb : q32.16

global Start() i32 {
    local total : i32 = 0

    // ---- Null pointer checks ----
    p = 0
    total = total + (p == 0)     // 1
    total = total + (0 == p)     // 1
    total = total + (p != 0)     // 0

    q = static_cast<u8*>(buf)
    total = total + (q == 0)     // 0
    total = total + (q != 0)     // 1
    total = total + (0 == q)     // 0
    total = total + (0 != q)     // 1

    // ---- Wide unsigned (>64 bits) ----
    x = 100
    y = 200
    total = total + (x < y)      // 1
    total = total + (x > y)      // 0
    total = total + (x == y)     // 0
    total = total + (x <= y)     // 1
    total = total + (x >= y)     // 0

    // ---- Wide signed (>64 bits) ----
    xs = -200
    ys = -100
    total = total + (xs < ys)    // 1
    total = total + (xs > ys)    // 0
    total = total + (xs == ys)   // 0
    total = total + (xs <= ys)   // 1
    total = total + (xs >= ys)   // 0

    // ---- Float ----
    fa = 1.5
    fb = 2.5
    total = total + (fa < fb)    // 1
    total = total + (fa > fb)    // 0
    total = total + (fa == fb)   // 0
    total = total + (fa <= fb)   // 1
    total = total + (fa >= fb)   // 0

    fb = 1.5
    total = total + (fa == fb)   // 1
    total = total + (fa != fb)   // 0

    // ---- Fixed (q32.16) ----
    ga = 1.25
    gb = 2.5
    total = total + (ga < gb)    // 1
    total = total + (ga > gb)    // 0
    total = total + (ga == gb)   // 0
    total = total + (ga <= gb)   // 1
    total = total + (ga >= gb)   // 0

    gb = 1.25
    total = total + (ga == gb)   // 1
    total = total + (ga != gb)   // 0

    return total
}
