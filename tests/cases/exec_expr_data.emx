// case: const_fold (exit 6)
[Case_const_fold]

global x : i32
global y : i32

global Start() i32 {
    [[const]] x = 2
    y = x * 3
    return y
}


// case: const_reassign (exit 2)
[Case_const_reassign]

global x : i32

global Start() i32 {
    [[const]] x = 1
    x = 2
    return x
}


// case: const_scalar (exit 42)
[Case_const_scalar]

[[const]] global answer : i32 = -42

global Start() i32 {
    return 0 - answer
}


// case: copy_memory (exit 9)
[Case_copy_memory]
global a : u8
global b : u8

global Start() u8 {
    a = 9
    b = a
    return b
}


// case: global_init_scalar (exit 5)
[Case_global_init_scalar]

global counter : u32 = 7
global big : i64 = -3

global Start() i32 {
    counter += 1
    return counter + big
}


// case: prepared_types (exit 0)
[Case_prepared_types]
global big : u65536
global d : f128
global f : q32.16

global Start() i32 {
    return 0
}


// case: semicolons (exit 42)
[Case_semicolons];

global value : u32;

global Start() i32 {
    value = 40;
    value = value + 2;
    return value;
};


// case: underscore_start (exit 7)
[Case_underscore_start]

global _Start() u8 {
    return 7
}


// case: using_types (exit 42)
[Case_using_types]

[[restrict(off)]]
using Number = u32

using Counter = u32

global count : Counter
global plain : Number
global raw : u32

global Echo(value : u32) u32 {
    return value
}

global Start() i32 {
    count = 40
    plain = count + 2
    raw = plain
    return Echo(raw)
}


// case: using_unrestrict_param (exit 42)
[Case_using_unrestrict_param]

using Counter = u32
using Offset = u32

global offset : Offset

global Echo([[restrict(off)]] value : Counter) Counter {
    return value
}

global Start() i32 {
    offset = 42
    return Echo(offset)
}


[Main]
import Case_const_fold
import Case_const_reassign
import Case_const_scalar
import Case_copy_memory
import Case_global_init_scalar
import Case_prepared_types
import Case_semicolons
import Case_underscore_start
import Case_using_types
import Case_using_unrestrict_param

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_const_fold::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_const_reassign::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_const_scalar::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_copy_memory::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_global_init_scalar::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_prepared_types::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_semicolons::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_underscore_start::_Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_using_types::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_using_unrestrict_param::Start()) & 255)) % 251
    return acc
}
