// case: comptime_types (exit 52)
// Testa resolucao de tipos em tempo de compilacao (ComptimeResolver):
// typeof(expr), A || B (fallback em comptime), e 'if' com condicoes de
// tipo em funcoes genericas (onde apenas o ramo escolhido e analisado).

[Main]

global PickWidth<T>(x : T) i32 {
    if (T > 32) {
        return 10
    } else {
        return 5
    }
}

global ClassifySigned<T>(x : T) i32 {
    if (T == i(auto)) {
        if (sizeof(T) >= 8) {
            return 20
        }
        return 12
    } else {
        return 3
    }
}

global FallbackType<T>(x : T) i32 {
    local y : T || u16 = 4
    return sizeof(y)
}

global Start() i32 {
    local base : i32 = 10
    local same : typeof(base + 1) = 7
    local alt : u8 || u16 = 3
    local fb : MissingType || u16 = 2

    local a : i32 = PickWidth<i64>(1)
    local b : i32 = PickWidth<i32>(1)
    local c : i32 = ClassifySigned<i64>(1)
    local d : i32 = ClassifySigned<u32>(1)
    local e : i32 = FallbackType<i32>(1)
    local f : i32 = FallbackType<i64>(1)

    // 7 + 3 + 2 + 10 + 5 + 20 + 3 + 4 + 8 = 62 -> 62 - 10 = 52
    return same + alt + fb + a + b + c + d + e + f - 10
}
