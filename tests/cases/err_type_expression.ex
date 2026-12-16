// case: type_expression_errors
// Expressoes de tipo que nao resolvem para um tipo concreto (classe livre
// i(auto) isolada sem inicializador, ou alternativas sem ramo valido)
// produzem erro semantico claro. i(auto) com inicializador infere a largura
// do ponto de uso.

[Main]

global Start() i32 {
    local b : i(auto)
    local c : UnknownA || UnknownB = 1
    return 0
}
