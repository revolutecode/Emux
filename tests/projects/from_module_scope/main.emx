// case: from_module_scope_func
// 'from' dentro de [Main]: renomeacao com escopo de modulo.
// 'foo' é declarado primeiro, depois renomeado para 'bar' dentro da secao.
[Main]

global foo() i32 {
    return 42
}

from foo to bar

global Start() i32 {
    return bar()
}
