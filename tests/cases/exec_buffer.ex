// case: buffer_block (exit 65)
[Case_buffer_block]

global text : B8

global Start() i32 {
    text = "AB"
    return text[0]
}


// case: buffer_cast_read (exit 65)
[Case_buffer_cast_read]

[[const]] global word : B8 = "ABCD"

global Start() i32 {
    return static_cast<u32>(word) % 256
}


// case: buffer_cast_slice_read (exit 68)
[Case_buffer_cast_slice_read]

[[const]] global word : B8 = "ABCD"

global Start() i32 {
    return static_cast<u16>(word + 2) >> 8
}


// case: buffer_const (exit 65)
[Case_buffer_const]

[[const]] global text : B8 = "AB"

global Start() i32 {
    return text[0]
}


// case: buffer_const_zero (exit 0)
[Case_buffer_const_zero]

[[const]] global text : B8

global Start() i32 {
    return text[0]
}


// case: buffer_convert_pointer (exit 65)
[Case_buffer_convert_pointer]

global text : B8
global p : u8*

global Start() i32 {
    text = "AB"
    p = text
    return *p
}


// case: buffer_copy (exit 104)
[Case_buffer_copy]

global source : B16
global destination : B16

global Start() i32 {
    source = "hello"
    destination = source
    return destination[0]
}


// case: buffer_data_init (exit 65)
[Case_buffer_data_init]

global text : B8 = "AB"
global copy : B8

global Start() i32 {
    copy = text
    text = "CD"
    return copy[0]
}


// case: buffer_deref_store (exit 66)
[Case_buffer_deref_store]

global text : B4

global Start() i32 {
    text = "A"
    text[0] = 66
    return text[0]
}


// case: buffer_index (exit 66)
[Case_buffer_index]

global text : B8

global Start() i32 {
    text = "ABC"
    return text[1]
}


// case: buffer_index_write (exit 66)
[Case_buffer_index_write]

global text : B4

global Start() i32 {
    text = "A"
    text[1] = 66
    return text[1]
}


// case: buffer_param (exit 90)
[Case_buffer_param]

global text : B4

global First(data : u8*) u8 {
    return *data
}

global Start() i32 {
    text = "Z"
    return First(text)
}


// case: buffer_pointer (exit 65)
[Case_buffer_pointer]

global text : B4
global cursor : u8*

global Start() i32 {
    text = "A"
    cursor = static_cast<u8*>(&text)
    return *cursor
}


// case: buffer_restrict_cast (exit 65)
[Case_buffer_restrict_cast]

[[restrict]] global text : B4
global p : u8*

global Start() i32 {
    text = "AB"
    p = static_cast<u8*>(&text)
    return *p
}


// case: buffer_restrict_index (exit 131)
[Case_buffer_restrict_index]

[[restrict]] global text : B4

global Start() i32 {
    text = "AB"
    return text[1] + text[0]
}


// case: buffer_return (exit 81)
[Case_buffer_return]

global text : B8

global Get() B8 {
    return text
}

global Start() i32 {
    text = "Q"
    return Get()[0]
}


// case: buffer_slice (exit 87)
[Case_buffer_slice]

[[const]] global text : B13 = "Hello, World"

global Start() i32 {
    return (text + 7)[0]
}


// case: buffer_slice_chain (exit 87)
[Case_buffer_slice_chain]

[[const]] global text : B13 = "Hello, World"

global Start() i32 {
    return (text + 3 + 4)[0]
}


// case: buffer_slice_compound (exit 132)
[Case_buffer_slice_compound]

global text : B8 = "ABCD"

global Start() i32 {
    (text + 1)[0] += 1
    return text[0] + (text + 1)[0]
}


// case: buffer_slice_write (exit 90)
[Case_buffer_slice_write]

global text : B8 = "ABCD"

global Start() i32 {
    (text + 3)[0] = 90
    return (text + 3)[0]
}


[Main]
import Case_buffer_block
import Case_buffer_cast_read
import Case_buffer_cast_slice_read
import Case_buffer_const
import Case_buffer_const_zero
import Case_buffer_convert_pointer
import Case_buffer_copy
import Case_buffer_data_init
import Case_buffer_deref_store
import Case_buffer_index
import Case_buffer_index_write
import Case_buffer_param
import Case_buffer_pointer
import Case_buffer_restrict_cast
import Case_buffer_restrict_index
import Case_buffer_return
import Case_buffer_slice
import Case_buffer_slice_chain
import Case_buffer_slice_compound
import Case_buffer_slice_write

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_block::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_cast_read::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_cast_slice_read::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_const::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_const_zero::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_convert_pointer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_copy::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_data_init::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_deref_store::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_index::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_index_write::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_param::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_pointer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_restrict_cast::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_restrict_index::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_return::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_slice::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_slice_chain::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_slice_compound::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_slice_write::Start()) & 255)) % 251
    return acc
}
