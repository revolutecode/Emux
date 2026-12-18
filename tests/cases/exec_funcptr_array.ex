// case: funcptr_array - ponteiros de funcao: chamada indireta,
// array de ponteiros de funcao e atribuicao de fp

[Main]

global double_it(x : i32) i32 {
    return x * 2
}

global triple_it(x : i32) i32 {
    return x * 3
}

global Start() i32 {
    // Chamada indireta direta via variavel fp
    local f : ^(i32) i32 = &double_it
    local r : i32
    r = f(21)
    if (r != 42) { return 1 }

    // Atribuicao de fp
    f = &triple_it
    r = f(14)
    if (r != 42) { return 2 }

    // Array de ponteiros de funcao
    local table : ^(i32) i32[2]
    table[0] = &double_it
    table[1] = &triple_it

    r = table[0](7)
    if (r != 14) { return 3 }

    r = table[1](5)
    if (r != 15) { return 4 }

    return 0
}
