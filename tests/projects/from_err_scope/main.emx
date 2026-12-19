// case: from_err_scope
// Usar o nome original dentro do escopo onde o rename esta ativo deve gerar erro.
[Main]

from foo to bar

global bar() i32 {
    return 42
}

// ERRO: 'foo' é o nome original, proibido dentro do escopo do rename.
global foo() i32 {
    return 99
}

global Start() i32 {
    return bar()
}
