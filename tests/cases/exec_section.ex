// case: section_attr_func (exit 3)
// Um atributo de funcao aplicado a seccao propaga-se as funcoes do escopo.
// [[frame(off)] Main] exige que as funcoes nao criem locais; Start nao cria.
[[frame(off)] Case_section_attr_func]

global Start() i32 {
    return 3
}


// case: section_attr_inline (exit 5)
// Propriedades: a seccao [nome] aceita atributos inline. [[const] Main]
// aplica [[const]] a todas as globais do escopo (aqui, x fica imutavel).
[[const] Case_section_attr_inline]

global x : i32 = 5

global Start() i32 {
    return x
}


// case: section_attr_multi (exit 7)
// Varios atributos inline separados por virgula: [[const],[volatile] Main].
[[const],[volatile] Case_section_attr_multi]

global x : i32 = 7

global Start() i32 {
    return x
}


[Main]
import Case_section_attr_func
import Case_section_attr_inline
import Case_section_attr_multi

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_section_attr_func::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_section_attr_inline::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_section_attr_multi::Start()) & 255)) % 251
    return acc
}
