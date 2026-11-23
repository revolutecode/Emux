[Main]

local add(i32 a, i32 b) i32 {
    return a + b
}

local square(i32 x) i32 {
    return x * x
}

global Start() i32 {
    local sum : i32 = add(10, 20)
    local sq : i32 = square(sum - 25)
    return sq + 17
}
