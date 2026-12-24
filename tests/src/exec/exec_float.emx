// case: float_bits (exit 42)
[Case_float_bits]
global a : f32
global u : u32
global i : i32

global Start() i32 {
    a = 1
    u = reinterpret_cast<u32>(a)
    i = static_cast<i32>((u >> 23) & 255)
    return i - 85
}


// case: float_cast (exit 42)
[Case_float_cast]
global f : f32
global q : q32.16
global i : i32

global Start() i32 {
    q = 3
    f = static_cast<f32>(q)
    q = static_cast<q32.16>(f)
    i = static_cast<i32>(q)
    return i + 39
}


// case: float_half (exit 42)
[Case_float_half]
global a : f16

global Start() i32 {
    a = 10
    a = a / 4
    a = a * 8
    return static_cast<i32>(a) + 22
}


// case: float_inf (exit 42)
[Case_float_inf]
global a : f32
global i : i32

global Start() i32 {
    a = 10000000000000000000000000000000000000000
    i = static_cast<i32>(a)
    return i + 42
}


// case: float_ops (exit 42)
[Case_float_ops]
global a : f32
global b : f32
global i : i32

global Start() i32 {
    a = 10
    b = 4
    i = static_cast<i32>(a / b)
    a = a + b
    b = a * 2
    a = b - 20
    b = -b
    i = i + static_cast<i32>(a)
    i = i + static_cast<i32>(b)
    return i + 60
}


// case: float_param (exit 42)
[Case_float_param]

global Half(v : f32) f32 {
    return v / 2
}

global Start() i32 {
    return static_cast<i32>(Half(84))
}


// case: float_subbyte (exit 42)
[Case_float_subbyte]
global a : f24
global b : f24

global Start() i32 {
    a = 10
    b = 4
    a = a / b
    b = a * 8
    return static_cast<i32>(b) + 22
}


// case: float_wide (exit 42)
[Case_float_wide]
global a : f128
global b : f128
global i : i32

global Start() i32 {
    a = 10
    b = 4
    i = static_cast<i32>(a / b)
    a = a + b
    b = a * 3
    return i + static_cast<i32>(b) - 2
}


[Main]
import Case_float_bits
import Case_float_cast
import Case_float_half
import Case_float_inf
import Case_float_ops
import Case_float_param
import Case_float_subbyte
import Case_float_wide

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_float_bits::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_float_cast::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_float_half::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_float_inf::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_float_ops::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_float_param::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_float_subbyte::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_float_wide::Start()) & 255)) % 251
    return acc
}
