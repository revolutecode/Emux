// case: mod_const (exit 2)
[Case_mod_const]

global Start() i32 {
    return 1000000000000000000000000000000 % 7 + 1
}


// case: mod_i128 (exit 7)
[Case_mod_i128]
global w : i128
global r : i128

global Start() i32 {
    w = -18446744073709551623
    r = w % 10
    return static_cast<i32>(r) + 10
}


// case: mod_i32 (exit 32)
[Case_mod_i32]
global a : i32
global b : i32

global Start() i32 {
    a = 17
    b = 5
    return a % b + 30
}


// case: mod_i64 (exit 28)
[Case_mod_i64]
global a : i64

global Start() i32 {
    a = -17
    a = a % 5
    return static_cast<i32>(a) + 30
}


// case: mod_signed (exit 28)
[Case_mod_signed]
global a : i32

global Start() i32 {
    a = -17
    return a % 5 + 30
}


// case: mod_u128 (exit 13)
[Case_mod_u128]
global w : u128
global r : u128

global Start() i32 {
    w = 18446744073709551623
    r = w % 10
    return static_cast<i32>(r) + 10
}


// case: mod_u3 (exit 3)
[Case_mod_u3]
global a : u3

global Start() i32 {
    a = 7
    a = a % 4
    return static_cast<i32>(a)
}


// case: mod_u65 (exit 3)
[Case_mod_u65]
global w : u65
global r : u65

global Start() i32 {
    w = 18446744073709551623
    r = w % 10
    return static_cast<i32>(r)
}


[Main]
import Case_mod_const
import Case_mod_i128
import Case_mod_i32
import Case_mod_i64
import Case_mod_signed
import Case_mod_u128
import Case_mod_u3
import Case_mod_u65

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_mod_const::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_mod_i128::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_mod_i32::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_mod_i64::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_mod_signed::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_mod_u128::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_mod_u3::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_mod_u65::Start()) & 255)) % 251
    return acc
}
