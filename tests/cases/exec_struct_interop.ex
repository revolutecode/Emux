// case: struct_to_buffer (exit 24)
[Case_struct_to_buffer]

[[packed]] struct Pair { a : u16, b : u16 }

// Conversao struct->buffer: copia o layout em bytes para um buffer maior.
// a=258 (0x0102) -> bytes 2,1 ; b=513 (0x0201) -> bytes 1,2 ; resto zero.
global Start() i32 {
    local s : Pair = { 258, 513 }
    local buf : B8 = s
    return buf[0] + buf[1]*2 + buf[2]*4 + buf[3]*8 + buf[4]*16
}


// case: struct_to_buffer_assign (exit 5)
[Case_struct_to_buffer_assign]

[[packed]] struct Pair { a : u16, b : u16 }

// Atribuicao (nao so init) de uma struct a um buffer copia os bytes.
global Start() i32 {
    local s : Pair = { 258, 513 }
    local buf : B8
    buf = s
    return buf[1] + buf[3]*2
}


// case: struct_to_buffer_copy (exit 2)
[Case_struct_to_buffer_copy]

[[packed]] struct Pair { a : u16, b : u16 }

// A conversao e uma COPIA: mutar o buffer nao altera a struct de origem.
global Start() i32 {
    local s : Pair = { 258, 513 }
    local buf : B4 = s
    buf[0] = 9
    return s.a
}


// case: struct_to_buffer_member (exit 50)
[Case_struct_to_buffer_member]

[[packed]] struct Inner { x : u16, y : u16 }
[[packed]] struct Outer { inner : Inner, z : u8 }

// Um membro struct tambem se converte para buffer: expoe so os bytes do
// membro (x=10, y=20), nao os campos seguintes de Outer.
global Start() i32 {
    local o : Outer = { { 10, 20 }, 7 }
    local buf : B8 = o.inner
    return buf[0] + buf[2]*2 + buf[4]*3
}


// case: struct_to_buffer_return (exit 6)
[Case_struct_to_buffer_return]

[[packed]] struct Pair { a : u16, b : u16 }

// Uma chamada que retorna a struct por valor tambem se converte para buffer.
global Make() Pair {
    local p : Pair = { 258, 513 }
    return p
}

global Start() i32 {
    local buf : B8 = Make()
    return buf[0] + buf[2]*4
}


[Main]
import Case_struct_to_buffer
import Case_struct_to_buffer_assign
import Case_struct_to_buffer_copy
import Case_struct_to_buffer_member
import Case_struct_to_buffer_return

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_struct_to_buffer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_to_buffer_assign::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_to_buffer_copy::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_to_buffer_member::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_struct_to_buffer_return::Start()) & 255)) % 251
    return acc
}
