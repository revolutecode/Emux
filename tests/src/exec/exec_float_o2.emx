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


[Main]
import Case_float_cast

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_float_cast::Start()) & 255)) % 251
    return acc
}
