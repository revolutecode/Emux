#include "std.ex"

// Inferencia implicita de largura (i(auto)/u(auto)) e ABI de escalares largos.
// Cada caso devolve 42; o [Main] consolida o checksum usado pelo suite.json.

// case: implicit_abs (exit 42)
[Case_implicit_abs]
import std

global Start() i32 {
    local m8 : i8 = static_cast<i8>(-128)
    local m32 : i32 = static_cast<i32>(-2147483647 - 1)
    local m64 : i64 = -9223372036854775807 - 1
    local m128 : i128 = static_cast<i128>(
        -170141183460469231731687303715884105727 - 1)

    // INT_MIN de cada largura: -x volta ao proprio padrao de bits.
    if (std::abs(m8) != m8) { return 1 }
    if (std::abs(m32) != m32) { return 2 }
    if (std::abs(m64) != m64) { return 3 }
    if (std::abs(m128) != m128) { return 4 }

    // A largura vem do argumento, nao de um i64 fixo.
    if (std::abs(static_cast<i8>(-42)) != 42) { return 5 }
    if (std::abs(static_cast<i32>(-42)) != 42) { return 6 }
    if (std::abs(static_cast<i128>(-12345678901234567890)) != 12345678901234567890) {
        return 7
    }
    return 42
}


// case: implicit_int_ops (exit 42)
[Case_implicit_int_ops]
import std

global Start() i32 {
    if (std::min(static_cast<i8>(-3), static_cast<i8>(7)) != -3) { return 1 }
    if (std::max(static_cast<i16>(-3), static_cast<i64>(7)) != 7) { return 2 }
    if (std::clamp(static_cast<i8>(50), static_cast<i8>(0), static_cast<i8>(10)) != 10) {
        return 3
    }
    if (std::clamp(static_cast<i64>(-5), static_cast<i64>(0), static_cast<i64>(10)) != 0) {
        return 4
    }
    if (std::sign(static_cast<i8>(-5)) != -1) { return 5 }
    if (std::sign(static_cast<i64>(0)) != 0) { return 6 }
    if (std::sign(static_cast<i128>(7)) != 1) { return 7 }
    return 42
}


// case: implicit_gcd_lcm (exit 42)
[Case_implicit_gcd_lcm]
import std

global Start() i32 {
    // gcd e recursivo no proprio template concreto (gcd$i8, gcd$i64, ...).
    if (std::gcd(static_cast<i8>(-12), static_cast<i8>(18)) != 6) { return 1 }
    if (std::gcd(static_cast<i16>(-12), static_cast<i16>(18)) != 6) { return 2 }
    if (std::gcd(static_cast<i64>(-12), static_cast<i64>(18)) != 6) { return 3 }
    if (std::gcd(static_cast<i128>(-12345678901234567890),
                 static_cast<i128>(7)) != 1) { return 4 }

    if (std::lcm(static_cast<i8>(4), static_cast<i8>(6)) != 12) { return 5 }
    if (std::lcm(static_cast<i64>(21), static_cast<i64>(6)) != 42) { return 6 }
    if (std::lcm(static_cast<i64>(-4), static_cast<i64>(6)) != 12) { return 7 }
    return 42
}


// case: implicit_pow_sqrt (exit 42)
[Case_implicit_pow_sqrt]
import std

global Start() i32 {
    if (std::pow(static_cast<i8>(-3), 3) != -27) { return 1 }
    if (std::pow(static_cast<i64>(2), 10) != 1024) { return 2 }
    if (std::sqrt(static_cast<u32>(144)) != 12) { return 3 }
    if (std::sqrt(static_cast<u64>(1000000)) != 1000) { return 4 }
    return 42
}


// case: implicit_unsigned_class (exit 42)
[Case_implicit_unsigned_class]
import std

global Twice(x : u(auto)) u(auto) {
    return x + x
}

global SameI(x : i(auto)) i(auto) {
    return x
}

global Start() i32 {
    local a : u8 = Twice(static_cast<u8>(100))
    if (a != 200) { return 1 }

    local b : u16 = Twice(static_cast<u16>(30000))
    if (b != 60000) { return 2 }

    // i(auto) escolhe a classe com sinal e a largura do argumento: u8 200
    // passa a i8 -56.
    if (SameI(static_cast<u8>(200)) != static_cast<i8>(-56)) { return 3 }
    return 42
}


// case: implicit_wide_generic (exit 42)
[Case_implicit_wide_generic]
import std

global TwiceW(x : u(auto)) u(auto) {
    return x + x
}

global SumW(a : i(auto), b : i(auto)) i(auto) {
    return a + b
}

global Start() i32 {
    // u128 por byval/sret no template implicito (twice dobra 2^64).
    local w : u128 = TwiceW(static_cast<u128>(18446744073709551616))
    if (w != 36893488147419103232) { return 1 }

    local s : i128 = SumW(static_cast<i128>(-5000000000000000000),
                          static_cast<i128>(-5000000000000000000))
    if (s != static_cast<i128>(-10000000000000000000)) { return 2 }
    return 42
}


[Main]
import Case_implicit_abs
import Case_implicit_int_ops
import Case_implicit_gcd_lcm
import Case_implicit_pow_sqrt
import Case_implicit_unsigned_class
import Case_implicit_wide_generic

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_implicit_abs::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_implicit_int_ops::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_implicit_gcd_lcm::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_implicit_pow_sqrt::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_implicit_unsigned_class::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_implicit_wide_generic::Start()) & 255)) % 251
    return acc
}
