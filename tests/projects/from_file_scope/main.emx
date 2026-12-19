// case: from_file_scope_func
// 'from' antes de qualquer secao: renomeacao com escopo de ficheiro.
// 'foo' é declarado primeiro, depois renomeado para 'bar' em todo o ficheiro.
[Main]

global foo() i32 {
    return 42
}

from foo to bar

global Start() i32 {
    return bar()
}
