// case: bytesof errors
// bytesof(void) e bytesof de tipo/variavel desconhecida devem falhar em compilacao.

[Main]

global Start() i32 {
    local x : i32 = 1
    return bytesof(void) + bytesof(NoSuchType) + bytesof(NoSuchVar)
}
