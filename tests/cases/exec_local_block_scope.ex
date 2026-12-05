// case: local_block_scope
// Locais com escopo de bloco: um 'local' declarado dentro de {} so e visivel
// ate o fechamento da chave. Blocos aninhados podem fazer shadowing.
// Blocos soltos { ... } tambem abrem escopo lexical.

[Main]

global Start() i32 {
    local x : i32 = 10          // escopo da funcao

    if (x > 0) {
        local x : i32 = 100     // shadowing dentro do bloco do if
    }

    // x ainda vale 10 aqui (o x do if nao escapa)
    {
        local y : i32 = 42      // bloco solto: y so vive aqui
        return y                // deve retornar 42
    }
}
