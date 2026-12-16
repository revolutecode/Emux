// case: comptime_types (exit 85)
// Testa resolucao de tipos em tempo de compilacao (ComptimeResolver):
// typeof(expr), bitsof(T/expr), A || B, [[pattern]] using Integer = (i || u)(auto),
// [[const]] using MinorInteger = u(auto), e 'if' com condicoes de tipo.

[Main]

using Integer = (i || u)(auto)
[[const]] using MinorInteger = u(auto)

global PickWidth<T>(x : T) i32 {
    if (T > 32) {
        return 10
    } else {
        return 5
    }
}

global ClassifySigned<T>(x : T) i32 {
    if (typeof(x) == i(auto)) {
        if (bitsof(T) >= 64) {
            return 20
        }
        return 12
    } else {
        return 3
    }
}

global CheckTypeofWidth<T>(x : T) i32 {
    if (typeof(x) > 32) {
        return 12
    } else {
        return 4
    }
}

global IsIntFamily<T>(x : T) i32 {
    if (T == Integer) {
        return 8
    } else {
        return 0
    }
}

global FallbackType<T>(x : T) i32 {
    local y : T || u16 = 4
    return bytesof(y)
}

global Start() i32 {
    local base : i32 = 10
    local same : typeof(base + 1) = 7
    local alt : u8 || u16 = 3
    local fb : MissingType || u16 = 2
    local bits : i32 = bitsof(u12) + bitsof(base) - 36

    local m1 : MinorInteger = 10
    local m2 : MinorInteger = 300
    local mBits : i32 = bitsof(MinorInteger) - m1

    local a : i32 = PickWidth<i64>(1)
    local b : i32 = PickWidth<i32>(1)
    local c : i32 = ClassifySigned<i64>(1)
    local d : i32 = ClassifySigned<u32>(1)
    local e : i32 = FallbackType<i32>(1)
    local f : i32 = FallbackType<i64>(1)
    local g : i32 = CheckTypeofWidth<i64>(1)
    local h : i32 = CheckTypeofWidth<i16>(1)
    local i1 : i32 = IsIntFamily<i32>(1)
    local i2 : i32 = IsIntFamily<u64>(1)
    local i3 : i32 = IsIntFamily<f32>(1.0)

    // 7 + 3 + 2 + 8 + (12 + 32 - 36 = 8) + (bitsof(MinorInteger) - 10 = 9 - 10 = -1)
    //   + 10 + 5 + 20 + 3 + 4 + 8 + 12 + 4 + 8 + 8 + 0 = 101 -> 101 - 16 = 85
    return same + alt + fb + bits + mBits + a + b + c + d + e + f + g + h + i1 + i2 + i3 - 16
}
