// case: type_expression_errors
// As expressoes de tipo sao reconhecidas pelo parser e classificadas pelo
// TypeAnalyzer(1). Ate existir resolucao (TypeAnalyzer(2)/ComptimeResolver),
// a semantica recusa-as com uma mensagem clara em vez de um erro de sintaxe.

[Case_type_expression_error]

global Start() i32 {
    local a : typeof(1) = 1
    local b : i(auto) = 1
    local c : u8 || u16 = 1
    return 0
}
