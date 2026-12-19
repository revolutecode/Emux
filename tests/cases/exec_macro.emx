// case: macro_fn_basic (exit 42)
[Case_macro_fn_basic]

#define ADD(a, b) (a + b)

global Start() i32 {
    return ADD(20, 22)
}


// case: macro_fn_chain (exit 42)
[Case_macro_fn_chain]

#define INC(x) (x + 1)
#define DOUBLE(x) INC(INC(x))

global Start() i32 {
    return DOUBLE(40)
}


// case: macro_fn_multiline (exit 42)
[Case_macro_fn_multiline]

#define ADD(a, b) (a + b)

global Start() i32 {
    return ADD
    (20, 22)
}


// case: macro_fn_nested (exit 42)
[Case_macro_fn_nested]

#define N 6
#define MUL(a, b) (a * b)

global Start() i32 {
    return MUL(N, 7)
}


// case: macro_obj_paren (exit 42)
[Case_macro_obj_paren]

// Espaco antes de '(': macro OBJETO cujo corpo comeca por '(' (semantica C).
// Nao e uma macro com parametros; o corpo e substituido textualmente.
#define X (20 + 22)

global Start() i32 {
    return X
}


// case: preprocessor_neq (exit 7)
[Case_preprocessor_neq]

#if 1 != 1
global Start() i32 {
    return 42
}
#else
global Start() i32 {
    return 7
}
#endif


[Main]
import Case_macro_fn_basic
import Case_macro_fn_chain
import Case_macro_fn_multiline
import Case_macro_fn_nested
import Case_macro_obj_paren
import Case_preprocessor_neq

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_macro_fn_basic::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_macro_fn_chain::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_macro_fn_multiline::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_macro_fn_nested::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_macro_obj_paren::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_preprocessor_neq::Start()) & 255)) % 251
    return acc
}
