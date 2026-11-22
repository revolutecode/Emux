// struct_replacement_cycle_error.ex
// Replacement (ideia 2): ciclo de heranca deve ser rejeitado como erro de
// compilacao. 'A : B' e 'B : A' cria um ciclo. O compilador deteta o ciclo
// com a mesma logica de m_ComputingStructs ja usada para campos aninhados.
[Main]

struct A : B {
    x : u8
}

struct B : A {
    y : u8
}

global Start() i32 {
    return 0
}
