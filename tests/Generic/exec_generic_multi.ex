// case: generic_multi
// Templates com varios parametros de tipo, parametro ponteiro (T*), array
// local (T[N]) e o mesmo template instanciado com tipos diferentes.

[Main]

global First<A, B>(a : A, b : B) A {
    return a
}

global Read<T>(p : T*) T {
    return *p
}

global Plus<T>(a : T, b : T) T {
    return a + b
}

global Twice2<T>(x : T) T {
    local buf : T[2]
    buf[0] = x
    buf[1] = x
    return buf[0] + buf[1]
}

global Start() i32 {
    local x : i32 = 7
    local y : u8 = 9
    local a : i32 = First<i32, u8>(x, y)   // 7
    local b : i32 = Read<i32>(&x)          // 7
    local c : i32 = Plus<i32>(1, 2)        // 3
    local d : u8 = Plus<u8>(3, 4)          // 7
    local e : i32 = Twice2<i32>(5)         // 10

    return a + b + c + d + e + 8           // 42
}
