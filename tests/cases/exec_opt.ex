// case: opt_dead_code (exit 42)
[Case_opt_dead_code]

global Start() i32 {
    local r : i32 = 42

    if (0) {
        r = 999
    }

    while (0) {
        r = 888
    }

    if (1) {
        return r
    } else {
        return 0
    }

    r = 777
    return r
}


// case: opt_inline_basic (exit 42)
[Case_opt_inline_basic]

local add(a : i32, b : i32) i32 {
    return a + b
}

local square(x : i32) i32 {
    return x * x
}

global Start() i32 {
    local sum : i32 = add(10, 20)
    local sq : i32 = square(sum - 25)
    return sq + 17
}


// case: opt_useless_elim (exit 42)
[Case_opt_useless_elim]

local pure_helper(a : i32, b : i32) i32 {
    return a * b + 1
}

global Start() i32 {
    local x : i32 = 42
    local unused : i32 = 100

    x = x

    1 + 2
    pure_helper(3, 4)

    return x
}


[Main]
import Case_opt_dead_code
import Case_opt_inline_basic
import Case_opt_useless_elim

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_opt_dead_code::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_opt_inline_basic::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_opt_useless_elim::Start()) & 255)) % 251
    return acc
}
