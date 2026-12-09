// case: local_basic (exit 36)
[Case_local_basic]

global Start() i32 {
    local r : i32 = 3
    local acc : i32
    local i : i32 = 0

    acc = r * 10
    while (i < 4) {
        acc += i
        i = i + 1
    }

    if (acc > 36) {
        local inner : i32 = 1
        acc -= inner
    }

    return acc
}


// case: local_buffer (exit 66)
[Case_local_buffer]

global Start() i32 {
    local buf : B8 = "abc"
    buf[0] = 66
    return buf[0]
}


// case: local_buffer_arg (exit 215)
[Case_local_buffer_arg]

global Third(p : u8*) u8 {
    return p[2]
}

global Start() i32 {
    local buf : B32 = "hello, world"
    buf[31] = 7
    local sum : i32 = buf[31]
    sum = sum + Third(buf)
    local view : u8* = buf + 1
    if (view[0] == 101) {
        sum = sum + 100
    }
    return sum % 256
}


// case: local_buffer_copy (exit 32)
[Case_local_buffer_copy]

global src : B4 = "ab"

global Start() i32 {
    local dst : B8 = src
    dst[3] = 33
    return dst[1] + dst[3] - 99
}


// case: local_buffer_zero (exit 0)
[Case_local_buffer_zero]

global Start() i32 {
    local zero : B8
    local name : B8 = "ab"
    return zero[0] + name[1] - 98
}


// case: local_frame_attrs (exit 42)
[Case_local_frame_attrs]

[[frame]] global Stable(a : i32, b : i32) i32 {
    local r : i32 = a * b
    local p : i32* = &r
    return *p
}

[[frame(off)]] global Sum(a : i32, b : i32) i32 {
    return a + b
}

global Start() i32 {
    local base : i32 = Stable(6, 7)
    return base + Sum(base, 0) - 42
}


// case: local_init_expr (exit 42)
[Case_local_init_expr]

global Add(a : i32, b : i32) i32 {
    return a + b
}

global Start() i32 {
    local base : i32 = 40
    local r : i32 = Add(1, 1)
    return base + r
}


// case: local_ptr (exit 7)
[Case_local_ptr]

global Start() i32 {
    local q : i32 = 1
    local p : i32* = &q
    *p = 7
    return *p
}


// case: local_recursion (exit 120)
[Case_local_recursion]

global Fact(n : i32) i32 {
    local r : i32 = 1
    if (n > 1) {
        local sub : i32 = Fact(n - 1)
        r = sub * n
    }
    return r
}

global Start() i32 {
    return Fact(5) % 256
}


[Main]
import Case_local_basic
import Case_local_buffer
import Case_local_buffer_arg
import Case_local_buffer_copy
import Case_local_buffer_zero
import Case_local_frame_attrs
import Case_local_init_expr
import Case_local_ptr
import Case_local_recursion

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_local_basic::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_buffer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_buffer_arg::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_buffer_copy::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_buffer_zero::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_frame_attrs::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_init_expr::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_ptr::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_local_recursion::Start()) & 255)) % 251
    return acc
}
