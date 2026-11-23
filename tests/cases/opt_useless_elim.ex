[Main]

local pure_helper(i32 a, i32 b) i32 {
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
