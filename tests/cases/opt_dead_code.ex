[Main]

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
