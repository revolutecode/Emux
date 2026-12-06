// case: import_with_body
[Case_import_with_body]

[[dllimport("kernel32")]]
global Sleep(milliseconds : u32) void {
    return 0
}

global Start() i32 {
    return 0
}

// case: struct_aggregate_global_error
[Case_struct_aggregate_global_error]

[[packed]]
struct Pair {
    a : u16,
    b : u16
}

global g : Pair = { 1, 2 }

global Start() i32 {
    return g.a
}

// case: global_in_function_error
[Case_global_in_function_error]

global Start() i32 {
    global x : i32 = 5
    return x
}

// case: var_in_function_error
[Case_var_in_function_error]

global Start() i32 {
    global r : i32 = 5
    return r
}

// case: exir_unimplemented_error
[Case_exir_unimplemented_error]

global Start() i32 {
    exir {
        %t0 = add i32 1, 2
    }
    return 42
}

// case: attr_local_error
[Case_attr_local_error]

[[local]] global x : i32 = 1

global Start() i32 {
    return x
}

// case: attr_global_error
[Case_attr_global_error]

[[global]] local helper() i32 {
    return 42
}

global Start() i32 {
    return helper()
}

// case: import_attr_renamed_error
[Case_import_attr_renamed_error]

[[import("kernel32")]]
global x : i32 = 0

global Start() i32 {
    return x
}

[Main]

global Start() i32 {
    return 0
}
