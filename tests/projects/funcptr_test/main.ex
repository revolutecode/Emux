// case: funcptr_type - tipo de ponteiro de função com múltiplos parâmetros
[Main]

global Start() i32 {
    local fp1 : ^(i32, i32) i32
    local fp2 : ^(i32, u64, f32) void
    local fp3 : ^() i32
    return 0
}
