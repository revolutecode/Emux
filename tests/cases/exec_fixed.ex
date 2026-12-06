// case: fixed_ops (exit 42)
[Case_fixed_ops]
global a : q32.16
global b : q32.16
global i : i32

global Start() i32 {
    a = 7
    b = 2
    i = static_cast<i32>(a / b)
    a = a * b
    b = 4
    b = a % b
    a = a - 4
    b = -b
    i = i + static_cast<i32>(a)
    i = i + static_cast<i32>(b)
    return i + static_cast<i32>(a + b) + 23
}


// case: fixed_param (exit 42)
[Case_fixed_param]

global Scale(v : q32.16) q32.16 {
    return v * 2
}

global Start() i32 {
    return static_cast<i32>(Scale(21))
}


// case: fixed_subbyte (exit 42)
[Case_fixed_subbyte]
global a : q24.8
global b : q24.8
global i : i32

global Start() i32 {
    a = 7
    b = 2
    i = static_cast<i32>(a / b)
    a = a * b
    b = 4
    b = a % b
    a = a - 4
    i = i + static_cast<i32>(a)
    i = i + static_cast<i32>(b)
    return i + static_cast<i32>(a - b) + 19
}


// case: fixed_uppercase (exit 42)
[Case_fixed_uppercase]
global a : Q4.2
global b : q32.16
global wide : Q32.16
global i : i32

global Start() i32 {
    a = 7
    b = 2
    i = static_cast<i32>(a / b)
    a = a * b
    b = 4
    b = a % b
    a = a - 4
    b = -b
    i = i + static_cast<i32>(a)
    i = i + static_cast<i32>(b)
    wide = 5
    return i + static_cast<i32>(a + b) + static_cast<i32>(wide) + 18
}


// case: fixed_wide (exit 42)
[Case_fixed_wide]
global a : q128.16
global b : q128.16
global i : i32

global Start() i32 {
    a = 10
    b = 4
    i = static_cast<i32>(a / b)
    a = a * b
    b = a + b
    return i + static_cast<i32>(b) - 4
}


// case: fixed_wide40 (exit 42)
[Case_fixed_wide40]
global a : q40.8
global b : q40.8
global i : i32

global Start() i32 {
    a = 300
    b = 7
    i = static_cast<i32>(a / b)
    a = a * b
    b = 9
    b = a % b
    a = a - b
    i = i + static_cast<i32>(a) - 2097
    return i
}


[Main]
import Case_fixed_ops
import Case_fixed_param
import Case_fixed_subbyte
import Case_fixed_uppercase
import Case_fixed_wide
import Case_fixed_wide40

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_fixed_ops::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_fixed_param::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_fixed_subbyte::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_fixed_uppercase::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_fixed_wide::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_fixed_wide40::Start()) & 255)) % 251
    return acc
}
