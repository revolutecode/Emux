// case: structure_errors
// O SemanticAnalyzer(1) valida regras que dependem apenas da forma da AST,
// antes de qualquer resolucao de tipos. Estes casos chegam a semantica com
// tipos triviais, por isso o erro vem da validacao estrutural.

[Case_struct_duplicate_field_error]

struct Dup {
    x : u32,
    x : u8
}

global Start() i32 {
    return 0
}

[Case_template_duplicate_param_error]

global Identity<T, T>(value : T) T {
    return value
}

global Start() i32 {
    return 0
}
