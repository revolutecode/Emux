// case: buffer_overflow_error
[Case_buffer_overflow_error]

global text : B2

global Start() i32 {
    text = "ABC"
    return 0
}

// case: buffer_assign_error
[Case_buffer_assign_error]

global text : B8

global Start() i32 {
    text = 65
    return 0
}

// case: buffer_index_oob_error
[Case_buffer_index_oob_error]

global text : B4

global Start() i32 {
    text = "A"
    return text[5]
}

// case: buffer_slice_oob_error
[Case_buffer_slice_oob_error]

[[const]] global text : B13 = "Hello, World"

global Start() i32 {
    return *(text + 20)
}

// case: buffer_cast_read_oob_error
[Case_buffer_cast_read_oob_error]

[[const]] global word : B8 = "ABCD"

global Start() i32 {
    return static_cast<u32>(word + 6)
}

// case: buffer_convert_size_error
[Case_buffer_convert_size_error]

global small : B2
global p : u32*

global Start() i32 {
    small = "A"
    p = small
    return 0
}

// case: buffer_cast_size_error
[Case_buffer_cast_size_error]

global small : B2
global p : u32*

global Start() i32 {
    small = "A"
    p = static_cast<u32*>(&small)
    return 0
}

// case: buffer_restrict_assign_error
[Case_buffer_restrict_assign_error]

[[restrict]] global text : B4
global p : u8*

global Start() i32 {
    text = "AB"
    p = text
    return 0
}

// case: buffer_restrict_arg_error
[Case_buffer_restrict_arg_error]

[[restrict]] global text : B4

global First(data : u8*) u8 {
    return *data
}

global Start() i32 {
    text = "AB"
    return First(text)
}

// case: buffer_restrict_return_error
[Case_buffer_restrict_return_error]

[[restrict]] global text : B4

global Address() u8* {
    return text
}

global Start() i32 {
    text = "AB"
    return 0
}

// case: buffer_const_error
[Case_buffer_const_error]

[[const]] global text : B8 = "AB"

global Start() i32 {
    text = "CD"
    return 0
}

// case: buffer_const_deref_error
[Case_buffer_const_deref_error]

[[const]] global text : B8 = "AB"

global Start() i32 {
    text[0] = 67
    return 0
}

// case: buffer_deref_error
[Case_buffer_deref_error]

global text : B4 = "AB"

global Start() i32 {
    return *text
}

// case: buffer_const_init_error
[Case_buffer_const_init_error]

[[const]] global text : B8 = 65

global Start() i32 {
    return 0
}

// case: buffer_empty_view_error
[Case_buffer_empty_view_error]

global text : B8 = "ABCD"

global Start() i32 {
    return (text + 8)[0]
}

// case: block_cmp_int_error
[Case_block_cmp_int_error]

global text : B4 = "AB"

global Start() i32 {
    local n : i32 = 1

    if (text == n) {
        return 1
    }

    return 0
}

[Main]

global Start() i32 {
    return 0
}
