// case: subbyte_i24 (exit 255)
[Case_subbyte_i24]
global a : i24

global Start() i32 {
    a = 8388607
    a = a + a
    a = a >> 23
    return static_cast<i32>(a & 255)
}


// case: subbyte_i40 (exit 255)
[Case_subbyte_i40]
global s : i40

global Start() i32 {
    s = 549755813887
    s = s + s
    s = s >> 39
    return static_cast<i32>(s & 255)
}


// case: subbyte_i7 (exit 42)
[Case_subbyte_i7]
global a : i7

global Start() i32 {
    a = 20
    a = a * 10
    return static_cast<i32>(a) + 98
}


// case: subbyte_u1 (exit 42)
[Case_subbyte_u1]
global a : u1

global Start() i32 {
    a = 1
    a = a + 1
    return static_cast<i32>(a) + 42
}


// case: subbyte_u24 (exit 0)
[Case_subbyte_u24]
global a : u24

global Start() i32 {
    a = 16777215
    a = a + 1
    return static_cast<i32>(a >> 23)
}


// case: subbyte_u33 (exit 0)
[Case_subbyte_u33]
global a : u33

global Start() i32 {
    a = 8589934591
    a = a + 1
    return static_cast<i32>(a >> 32)
}


[Main]
import Case_subbyte_i24
import Case_subbyte_i40
import Case_subbyte_i7
import Case_subbyte_u1
import Case_subbyte_u24
import Case_subbyte_u33

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_subbyte_i24::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_subbyte_i40::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_subbyte_i7::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_subbyte_u1::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_subbyte_u24::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_subbyte_u33::Start()) & 255)) % 251
    return acc
}
