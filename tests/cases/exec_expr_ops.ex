// case: casts (exit 42)
[Case_casts]

global value : i32
global address : uptr

global Start() i32 {
    value = 42
    address = reinterpret_cast<uptr>(&value)
    return static_cast<i32>(value)
}


// case: comparison_int (exit 6)
[Case_comparison_int]

global r : i32

global Start() i32 {
    r = 0
    r = r + (5 == 5)
    r = r + (5 != 6)
    r = r + (5 < 6)
    r = r + (6 > 5)
    r = r + (5 <= 5)
    r = r + (6 >= 5)
    r = r + (5 == 6)
    r = r + (5 < 4)
    return r
}


// case: comparison_signed (exit 1)
[Case_comparison_signed]

global a : i32
global b : i32
global r : i32

global Start() i32 {
    a = -1
    b = 1
    r = 0
    r = r + (a < b)
    r = r + (a > b)
    return r
}


// case: compound_assign (exit 51)
[Case_compound_assign]

global x : i32

global Start() i32 {
    x = 60
    x += 6
    x *= 2
    x -= 30
    x /= 2
    x %= 100
    return x
}


// case: deref_compound (exit 66)
[Case_deref_compound]

global values : B5
global p : u8*

global Start() i32 {
    values = "ABCD"
    p = values
    *p += 1
    return *p
}


// case: index_compound (exit 66)
[Case_index_compound]

global text : B4

global Start() i32 {
    text = "ABC"
    text[0] += 1
    return text[0]
}


// case: integer_increment (exit 65)
[Case_integer_increment]

global x : i32

global Start() i32 {
    x = 64
    x++
    x++
    x--
    return x
}


// case: lnot (exit 1)
[Case_lnot]
global x : u32

global Start() u8 {
    x = 0
    x = !x
    return x
}


// case: null_pointer (exit 7)
[Case_null_pointer]

global p : u8*

global Start() i32 {
    // 0 e a unica constante inteira que converte implicitamente para ponteiro.
    p = 0
    if (reinterpret_cast<uptr>(p) == 0) {
        return 7
    }
    return 1
}


// case: shift64_left (exit 0)
[Case_shift64_left]

global a : i64
global n : i64

global Start() i32 {
    a = 1
    n = 32
    a = a << n
    return a
}


// case: shift64_right (exit 1)
[Case_shift64_right]

global a : i64
global n : i64

global Start() i32 {
    a = 4294967296
    n = 32
    a = static_cast<i64>(a >> n)
    return a
}


// case: signed_literal_fit (exit 0)
[Case_signed_literal_fit]

global a : i64

global Start() i32 {
    // O literal positivo e inferido como u64, mas cabe em i64: nao ha
    // reinterpretacao e o valor pode entrar sem cast.
    a = 5000000000
    return static_cast<i32>(a & 63)
}


// case: signed_widen (exit 251)
[Case_signed_widen]
global a : u8
global b : u32
global c : i8

global Start() u8 {
    a = 200
    b = a
    c = -5
    b = c
    return b & 0xFF
}


// case: truncate (exit 44)
[Case_truncate]
global w : u32
global b : u8

global Start() i32 {
    w = 300
    b = w
    return b
}


// case: hex (exit 8)
[Case_hex]
global x : u32
global y : u32

global Start() u8 {
    x = 0xFF
    y = 1 << 3
    return y
}


[Main]
import Case_casts
import Case_comparison_int
import Case_comparison_signed
import Case_compound_assign
import Case_deref_compound
import Case_hex
import Case_index_compound
import Case_integer_increment
import Case_lnot
import Case_null_pointer
import Case_shift64_left
import Case_shift64_right
import Case_signed_literal_fit
import Case_signed_widen
import Case_truncate

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_casts::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_comparison_int::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_comparison_signed::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_compound_assign::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_deref_compound::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_index_compound::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_integer_increment::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_lnot::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_null_pointer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_shift64_left::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_shift64_right::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_signed_literal_fit::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_signed_widen::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_truncate::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_hex::Start()) & 255)) % 251
    return acc
}
