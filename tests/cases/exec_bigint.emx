// case: bigint_assign_trunc (exit 42)
[Case_bigint_assign_trunc]
global small : u8

global Start() i32 {
    small = 0x10000000000000000
    return small + 42
}


// case: bigint_bitwise (exit 255)
[Case_bigint_bitwise]

global Start() i32 {
    return static_cast<i32>(0xFF0000000000000000000000000000 >> 112)
}


// case: bigint_cast (exit 35)
[Case_bigint_cast]

global Start() i32 {
    return static_cast<i32>(0x123456789ABCDEF0123 & 0xFF)
}


// case: bigint_div (exit 10)
[Case_bigint_div]

global Start() i32 {
    return static_cast<i32>(1000000000000000000000000000000 / 100000000000000000000000000000)
}


// case: bigint_fits (exit 63)
[Case_bigint_fits]

global value : i64

global Start() i32 {
    value = static_cast<i64>(0x10000000000000000 - 1)
    return static_cast<i32>(value & 0x3F)
}


// case: bigint_negshift (exit 17)
[Case_bigint_negshift]

global Start() i32 {
    return 0 - (-129 >> 3)
}


// case: bigint_shift (exit 64)
[Case_bigint_shift]

global Start() i32 {
    return static_cast<i32>(0x40000000000000000 >> 60)
}


// case: bigint_u64max (exit 127)
[Case_bigint_u64max]

global Start() i32 {
    return static_cast<i32>(0xFFFFFFFFFFFFFFFF >> 57)
}


[Main]
import Case_bigint_assign_trunc
import Case_bigint_bitwise
import Case_bigint_cast
import Case_bigint_div
import Case_bigint_fits
import Case_bigint_negshift
import Case_bigint_shift
import Case_bigint_u64max

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_assign_trunc::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_bitwise::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_cast::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_div::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_fits::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_negshift::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_shift::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_bigint_u64max::Start()) & 255)) % 251
    return acc
}
