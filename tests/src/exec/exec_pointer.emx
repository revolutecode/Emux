// case: pointer (exit 42)
[Case_pointer]

global value : i32
global slot : i32*

global Store(target : i32*, amount : i32) void {
    *target = amount
}

global Start() i32 {
    Store(&value, 40)
    slot = &value
    *slot = *slot + 2
    return value
}


// case: pointer_add (exit 67)
[Case_pointer_add]

global values : B5
global p : u8*

global Start() i32 {
    values = "ABCD"
    p = values
    p = p + 2
    return *p
}


// case: pointer_compound (exit 66)
[Case_pointer_compound]

global values : B5
global p : u8*

global Start() i32 {
    values = "ABCD"
    p = values
    p += 3
    p -= 2
    return *p
}


// case: pointer_distance (exit 3)
[Case_pointer_distance]

global values : B5
global p : u8*
global q : u8*

global Start() i32 {
    values = "ABCD"
    p = values
    q = p + 3
    return q - p
}


// case: pointer_increment (exit 66)
[Case_pointer_increment]

global values : B5
global p : u8*

global Start() i32 {
    values = "ABCD"
    p = values
    p++
    return *p
}


// case: pointer_index (exit 67)
[Case_pointer_index]

global text : B8
global p : u8*

global Start() i32 {
    text = "AB"
    p = text
    p[1] = 67
    return p[1] + text[1] - 67
}


// case: pointer_scale (exit 67)
[Case_pointer_scale]

global values : B9
global p : u16*

global Start() i32 {
    values = "ABCDEFGH"
    p = values
    p = p + 1
    return *p
}


// case: address_of_param (exit 42)
[Case_address_of_param]

global temp : i32

global Store(target : i32*, amount : i32) void {
    *target = amount
}

global Double(value : i32) i32 {
    Store(&value, value + value)
    return value
}

global Start() i32 {
    temp = 21
    return Double(temp)
}


[Main]
import Case_address_of_param
import Case_pointer
import Case_pointer_add
import Case_pointer_compound
import Case_pointer_distance
import Case_pointer_increment
import Case_pointer_index
import Case_pointer_scale

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_pointer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_pointer_add::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_pointer_compound::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_pointer_distance::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_pointer_increment::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_pointer_index::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_pointer_scale::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_address_of_param::Start()) & 255)) % 251
    return acc
}
