// case: sizeof_primitives
// sizeof(T) retorna usize (largura de ponteiro, sem sinal) com o numero de bytes.

[Main]

global g8 : u8
global g32 : i32
global g64 : u64
global gptr : u8*
global gbuf : B13

global Start() i64 {
    local total : i64 = 0

    // Primitivos
    total = total + sizeof(u8)      // 1
    total = total + sizeof(i8)      // 1
    total = total + sizeof(i16)     // 2
    total = total + sizeof(u32)     // 4
    total = total + sizeof(i64)     // 8
    total = total + sizeof(u64)     // 8
    total = total + sizeof(usize)   // 8 (x64)

    // Ponteiros
    total = total + sizeof(u8*)     // 8 (x64)
    total = total + sizeof(i32*)    // 8 (x64)
    total = total + sizeof(void*)   // 8 (x64)

    // Blocos (B maiusculo = tamanho em bytes)
    total = total + sizeof(B1)      // 1
    total = total + sizeof(B8)      // 8
    total = total + sizeof(B13)     // 13
    total = total + sizeof(B256)    // 256

    // Expressoes / variaveis
    total = total + sizeof(g8)      // 1
    total = total + sizeof(g32)     // 4
    total = total + sizeof(gbuf)    // 13
    total = total + sizeof(gptr)    // 8 (x64)

    // Variavel local
    local x : i32 = 5
    total = total + sizeof(x)       // 4

    return total
}
