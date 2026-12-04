// case: abi_local (exit 42)
[Case_abi_local]

[[fastcall]]
global Add3(u32 a, u32 b, u32 c) u32 {
    return a + b + c
}

[[stdcall]]
global Mul(i32 a, i32 b) i32 {
    return a * b
}

global Start() i32 {
    return Mul(2, 3) + Add3(10, 20, 6)
}


// case: abi_mixed (exit 42)
[Case_abi_mixed]

global r : i64

[[fastcall]]
global Mix(i64 a, u32 b) i64 {
    return a + b
}

global Start() i64 {
    r = Mix(5000000000, 7)
    return r / 1000000000 + 37
}


// case: native_abi (exit 42)
[Case_native_abi]

[[dllimport("kernel32")]]
[[stdcall]]
global Sleep(u32 milliseconds) void

[[dllimport("kernel32")]]
[[stdcall]]
global GetLastError() u32

global Start() i32 {
    Sleep(0)
    GetLastError()
    return 42
}


// case: native_fastcall (exit 42)
[Case_native_fastcall]

[[dllimport("kernel32")]]
[[fastcall]]
global GetTickCount() u32

global Start() i32 {
    GetTickCount()
    return 42
}


// case: native_import (exit 42)
[Case_native_import]

[[dllimport("kernel32")]]
global Sleep(u32 milliseconds) void

global Start() i32 {
    Sleep(0)
    return 42
}


// case: call_with_arg (exit 42)
[Case_call_with_arg]
global x : u32

global AddOne(i32 a) i32 {
    return a + 1
}

global Start() i32 {
    x = static_cast<u32>(AddOne(41))
    return static_cast<i32>(x)
}


// case: attr_group (exit 42)
[Case_attr_group]

[[dllimport("kernel32")],[stdcall]]
global Sleep(u32 milliseconds) void

[[fastcall][frame]]
global Add(i32 a, i32 b) i32 {
    return a + b
}

[[cdecl],[export("emux_entry_point")]]
global Start() i32 {
    Sleep(0)
    return Add(20, 22)
}


[Main]
import Case_abi_local
import Case_abi_mixed
import Case_attr_group
import Case_call_with_arg
import Case_native_abi
import Case_native_fastcall
import Case_native_import

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_abi_local::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_abi_mixed::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_native_abi::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_native_fastcall::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_native_import::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_call_with_arg::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_attr_group::Start()) & 255)) % 251
    return acc
}
