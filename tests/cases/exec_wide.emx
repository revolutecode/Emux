// case: wide_const_global (exit 135)
[Case_wide_const_global]
[[const]] global g : u128 = 48775891622776987783

global Start() i32 {
    return static_cast<i32>(g & 255)
}


// case: wide_immediate (exit 37)
[Case_wide_immediate]
global q : u64

global Start() i64 {
    q = 5000000037
    return q
}


// case: wide_math (exit 42)
[Case_wide_math]

global a : i64
global b : i64
global q : i64

global Start() i64 {
    a = 5000000000
    b = 1000000000
    q = (a / b) * 8 + 2
    return q
}


// case: wide_params (exit 42)
[Case_wide_params]

global r : i64

global AddShift(a : i64, b : i64) i64 {
    return (a + b) * 2
}

global Start() i64 {
    r = AddShift(5000000000, 1000000000)
    return r / 1000000000 + 30
}


// case: wide_runtime_cast (exit 5)
[Case_wide_runtime_cast]
global w : i128

global Start() i32 {
    w = static_cast<i128>(static_cast<i8>(-5))
    w = w + 10
    return static_cast<i32>(w)
}


// case: wide_runtime_div (exit 255)
[Case_wide_runtime_div]
global a : u128
global b : u128
global r : u128

global Start() i32 {
    a = 1267650600228229401496703205376
    b = 18446744073709551617
    r = a / b
    r = r & 255
    return static_cast<i32>(r)
}


// case: wide_runtime_mul (exit 43)
[Case_wide_runtime_mul]
global a : u128
global b : u128
global r : u128

global Start() i32 {
    a = 18446744073709551658
    b = 18446744073709551617
    r = a * b
    r = r >> 64
    return static_cast<i32>(r)
}


// case: wide_runtime_pointer (exit 5)
[Case_wide_runtime_pointer]
global v : u128
global p : u128*

global Start() i32 {
    v = 18446744073709551616
    p = &v
    *p = *p + 5
    return static_cast<i32>(v & 255)
}


// case: wide_runtime_sar (exit 255)
[Case_wide_runtime_sar]
global s : i128

global Start() i32 {
    s = static_cast<i128>(170141183460469231731687303715884105727)
    s = s + 1
    s = s >> 127
    s = s & 255
    return static_cast<i32>(s)
}


// case: wide_runtime_shift (exit 4)
[Case_wide_runtime_shift]
global a : u128
global c : u128

global Start() i32 {
    a = 1
    c = 100
    a = a << c
    c = 98
    a = a >> c
    return static_cast<i32>(a)
}


// case: wide_runtime_signed (exit 42)
[Case_wide_runtime_signed]
global s : i128
global t : i128

global Start() i32 {
    s = -100000000000000000000
    t = 7
    s = s / t
    s = s + 14285714285714285714
    s = s + 42
    return static_cast<i32>(s)
}


// case: wide_runtime_u256 (exit 255)
[Case_wide_runtime_u256]
global a : u256
global b : u256
global r : u256

global Start() i32 {
    a = 115792089237316195423570985008687907853269984665640564039457584007913129639935
    b = 18446744073709551617
    r = a / b
    r = r & 255
    return static_cast<i32>(r)
}


// case: wide_runtime_u72 (exit 212)
[Case_wide_runtime_u72]
global a : u72
global b : u72
global r : u72

global Start() i32 {
    a = 2361183241434822606901
    b = 68719476739
    r = a * b
    r = r + a
    return static_cast<i32>(r & 255)
}


// case: wide_subbyte_i129 (exit 255)
[Case_wide_subbyte_i129]
global s : i129

global Start() i32 {
    s = 340282366920938463463374607431768211455
    s = s + s
    s = s >> 128
    return static_cast<i32>(s & 255)
}


// case: wide_subbyte_u100 (exit 0)
[Case_wide_subbyte_u100]
global a : u100

global Start() i32 {
    a = 1267650600228229401496703205375
    a = a + 1
    return static_cast<i32>(a >> 99)
}


// case: wide_subbyte_u65 (exit 0)
[Case_wide_subbyte_u65]
global a : u65

global Start() i32 {
    a = 36893488147419103231
    a = a + 1
    return static_cast<i32>(a >> 64)
}


// case: wide_param_return (exit 42)
[Case_wide_param_return]
global WideAddSub(a : u128, b : u128) u128 {
    return (a + b) - b
}

global Start() i32 {
    local v : u128 = WideAddSub(18446744073709551616, 7)
    if (v != 18446744073709551616) {
        return 1
    }
    return 42
}


// case: wide_scalar_abi_mixed (exit 42)
[Case_wide_scalar_abi_mixed]
global WideNeg(v : i128) i128 {
    return -v
}

global AddF(a : f64, b : f64) f64 {
    return a + b
}

global Start() i32 {
    local n : i128 = WideNeg(-9876543210987654321)
    if (n != 9876543210987654321) {
        return 1
    }
    local f : f64 = AddF(1.5, 2.25)
    if (f != 3.75) {
        return 2
    }
    return 42
}


// case: wide_signed_compare (exit 42)
[Case_wide_signed_compare]
global a : i128

global Start() i32 {
    a = -12345678901234567890
    if (a >= 0) {
        return 1
    }
    if (a < 0) {
        a = a + 1
    } else {
        return 2
    }
    a = 12345678901234567890
    if (a < 0) {
        return 3
    }
    if (a >= 0) {
        a = a - 1
    } else {
        return 4
    }
    return 42
}


[Main]
import Case_wide_const_global
import Case_wide_immediate
import Case_wide_math
import Case_wide_params
import Case_wide_runtime_cast
import Case_wide_runtime_div
import Case_wide_runtime_mul
import Case_wide_runtime_pointer
import Case_wide_runtime_sar
import Case_wide_runtime_shift
import Case_wide_runtime_signed
import Case_wide_runtime_u256
import Case_wide_runtime_u72
import Case_wide_subbyte_i129
import Case_wide_subbyte_u100
import Case_wide_subbyte_u65
import Case_wide_param_return
import Case_wide_scalar_abi_mixed
import Case_wide_signed_compare

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_wide_const_global::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_immediate::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_math::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_params::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_cast::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_div::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_mul::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_pointer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_sar::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_shift::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_signed::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_u256::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_runtime_u72::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_subbyte_i129::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_subbyte_u100::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_subbyte_u65::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_param_return::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_scalar_abi_mixed::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_wide_signed_compare::Start()) & 255)) % 251
    return acc
}
