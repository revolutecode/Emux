// case: macro_fn_argcount_error
[Case_macro_fn_argcount_error]

#define Case_macro_fn_argcount_error_ADD(a, b) (a + b)

global Start() i32 {
    return Case_macro_fn_argcount_error_ADD(20)
}

// case: macro_fn_dup_param_error
[Case_macro_fn_dup_param_error]

#define Case_macro_fn_dup_param_error_BAD(a, a) (a + a)

global Start() i32 {
    return Case_macro_fn_dup_param_error_BAD(1, 2)
}

[Main]

global Start() i32 {
    return 0
}
