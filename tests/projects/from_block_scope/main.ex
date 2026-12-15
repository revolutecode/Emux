// case: from_block_scope_func
// 'from' dentro de um bloco {}: renomeacao so vale ate o '}'.
[Main]

global foo() i32 {
    return 42
}

global bar() i32 {
    return 99
}

global Start() i32 {
    // Dentro do bloco, 'foo' e renomeado para 'baz'
    {
        from foo to baz
        return baz()
    }
    // Fora do bloco, 'foo' volta ao nome original e 'baz' nao e valido
    return foo()
}
