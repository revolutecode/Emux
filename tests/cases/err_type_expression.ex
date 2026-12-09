// case: type_expression_errors
// Expressoes de tipo que nao resolvem para um tipo concreto (classe livre
// i(auto) isolada ou alternativas sem ramo valido) produzem erro semantico claro.

[Main]

global Start() i32 {
    local b : i(auto) = 1
    local c : UnknownA || UnknownB = 1
    return 0
}
