// case: decimal_cast (exit 3)
[Case_decimal_cast]
global x : q8.4

global Start() i32 {
    x = static_cast<q8.4>(1.5)
    return static_cast<i32>(x * 2)
}


// case: decimal_fixed_add (exit 2)
[Case_decimal_fixed_add]
global x : q8.4

global Start() i32 {
    x = 1.5 + 0.5
    return static_cast<i32>(x)
}


// case: decimal_fixed_assignment (exit 1)
[Case_decimal_fixed_assignment]
global x : q32.16

global Start() i32 {
    x = 1.5
    return static_cast<i32>(x)
}


// case: decimal_fixed_func (exit 2)
[Case_decimal_fixed_func]

global AddHalf(v : q8.4) q8.4 {
    return v + 0.5
}

global Start() i32 {
    return static_cast<i32>(AddHalf(1.5))
}


// case: decimal_float_assignment (exit 2)
[Case_decimal_float_assignment]
global x : f32

global Start() i32 {
    x = 2.5
    return static_cast<i32>(x)
}


// case: decimal_float_func (exit 3)
[Case_decimal_float_func]

global Twice(v : f32) f32 {
    return v * 2.0
}

global Start() i32 {
    return static_cast<i32>(Twice(1.75))
}


[Main]
import Case_decimal_cast
import Case_decimal_fixed_add
import Case_decimal_fixed_assignment
import Case_decimal_fixed_func
import Case_decimal_float_assignment
import Case_decimal_float_func

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_decimal_cast::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_decimal_fixed_add::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_decimal_fixed_assignment::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_decimal_fixed_func::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_decimal_float_assignment::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_decimal_float_func::Start()) & 255)) % 251
    return acc
}
