// test: trap = ud2
[Main]

global a : i32
global b : i32

global Start() i32 {
    a = 10
    b = 0
    return a / b
}
