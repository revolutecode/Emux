// case: bytesof_primitives
// bytesof(T) retorna usize (largura de ponteiro, sem sinal) com o numero de bytes.

[Main]

global g8 : u8
global g32 : i32
global g64 : u64
global gptr : u8*
global gbuf : B13

global Start() i64 {
    local total : i64 = 0

    // Primitivos
    total = total + bytesof(u8)      // 1
    total = total + bytesof(i8)      // 1
    total = total + bytesof(i16)     // 2
    total = total + bytesof(u32)     // 4
    total = total + bytesof(i64)     // 8
    total = total + bytesof(u64)     // 8
    total = total + bytesof(usize)   // 8 (x64)

    // Ponteiros
    total = total + bytesof(u8*)     // 8 (x64)
    total = total + bytesof(i32*)    // 8 (x64)
    total = total + bytesof(void*)   // 8 (x64)

    // Blocos (B maiusculo = tamanho em bytes)
    total = total + bytesof(B1)      // 1
    total = total + bytesof(B8)      // 8
    total = total + bytesof(B13)     // 13
    total = total + bytesof(B256)    // 256

    // Expressoes / variaveis
    total = total + bytesof(g8)      // 1
    total = total + bytesof(g32)     // 4
    total = total + bytesof(gbuf)    // 13
    total = total + bytesof(gptr)    // 8 (x64)

    // Variavel local
    local x : i32 = 5
    total = total + bytesof(x)       // 4

    return total
}
