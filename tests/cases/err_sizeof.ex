// case: sizeof errors
// sizeof(void) e sizeof de tipo/variavel desconhecida devem falhar em compilacao.

[Main]

global Start() i32 {
    local x : i32 = 1
    return sizeof(void) + sizeof(NoSuchType) + sizeof(NoSuchVar)
}
