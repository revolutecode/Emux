#include "std.ex"

// case: std_edge (exit 42)
[Case_std_edge]
import std

global Start() i32 {
    // itoa e abs com INT64_MIN.
    local text : B20
    local n : usize = std::itoa(-9223372036854775807 - 1, static_cast<u8*>(&text), 20)
    if (n != 20) {
        return 1
    }
    local expected : B20 = "-9223372036854775808"
    if (std::str_cmp(text, expected) != 0) {
        return 2
    }
    if (std::abs(-9223372036854775807 - 1) != -9223372036854775807 - 1) {
        return 3
    }
    if (std::abs(-42) != 42) {
        return 4
    }

    // join preserva o separador de p1.
    local path : B32
    local dir : B6 = "C:/dir"
    local file : B4 = "file"
    local plen : usize = std::join(static_cast<u8*>(&path), 32, dir, file)
    if (plen != 11) {
        return 5
    }
    local expected_path : B32 = "C:/dir/file"
    if (std::str_cmp(path, expected_path) != 0) {
        return 6
    }

    // mem::* com caminho de palavras e resto, em enderecos nao alinhados.
    local a : B40 = "abcdefghijklmnopqrst"
    local b : B40 = ""
    local c : B40 = ""

    std::copy(static_cast<u8*>(&b), static_cast<u8*>(&a), 20)
    if (std::equal(a, b, 20) != 1) {
        return 7
    }
    if (b[20] != 0) {
        return 8
    }

    std::set(static_cast<u8*>(&c), 65, 20)
    if (c[0] != 65) {
        return 9
    }
    if (c[1] != 65) {
        return 10
    }
    if (c[20] != 0) {
        return 11
    }
    if (std::equal(a, c, 20) != 0) {
        return 12
    }

    return 42
}


// case: std_types (exit 42)
[Case_std_types]

global count : usize
global offset : isize
global flag : bool

global Start() i32 {
    count = 40
    offset = 2
    flag = 1
    return static_cast<i32>(count + offset + (1 - flag))
}


// case: string_literal (exit 65)
[Case_string_literal]

global text : B2 = "AB"

global Start() i32 {
    return text[0]
}


// case: string_param (exit 42)
[Case_string_param]

global First(data : u8*) u8 {
    return *data
}

global Start() i32 {
    local tmp : B1 = "\x2A"
    return First(static_cast<u8*>(&tmp))
}


// case: string_shared (exit 104)
[Case_string_shared]

global first : B5 = "hello"
global second : B5 = "hello"

global Start() i32 {
    if (second[0] != first[0]) {
        return 1
    }
    return first[0]
}


[Main]
import Case_std_edge
import Case_std_types
import Case_string_literal
import Case_string_param
import Case_string_shared

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_std_edge::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_std_types::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_string_literal::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_string_param::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_string_shared::Start()) & 255)) % 251
    return acc
}
