// case: buffer_cast_read (exit 65)
[Case_buffer_cast_read]

[[const]] global word : B8 = "ABCD"

global Start() i32 {
    return static_cast<u32>(word) % 256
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


// case: buffer_pointer (exit 65)
[Case_buffer_pointer]

global text : B4
global cursor : u8*

global Start() i32 {
    text = "A"
    cursor = static_cast<u8*>(&text)
    return *cursor
}


// case: buffer_slice_write (exit 90)
[Case_buffer_slice_write]

global text : B8 = "ABCD"

global Start() i32 {
    (text + 3)[0] = 90
    return (text + 3)[0]
}


// case: buffer_slice (exit 87)
[Case_buffer_slice]

[[const]] global text : B13 = "Hello, World"

global Start() i32 {
    return (text + 7)[0]
}


[Main]
import Case_buffer_cast_read
import Case_buffer_data_init
import Case_buffer_pointer
import Case_buffer_slice
import Case_buffer_slice_write

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_cast_read::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_data_init::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_pointer::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_slice_write::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_buffer_slice::Start()) & 255)) % 251
    return acc
}
