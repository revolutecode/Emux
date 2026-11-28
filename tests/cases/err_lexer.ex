// case: unterminated_string
[Case_unterminated_string]

global x : u8

global Start() i32 {
    x = "abc
    return 0
}

// case: invalid_escape_error
[Case_invalid_escape_error]

global text : u8*

global Start() i32 {
    text = "a\q"
    return 0
}

[Main]

global Start() i32 {
    return 0
}
