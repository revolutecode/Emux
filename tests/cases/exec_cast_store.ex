// case: cast_store
// Escrita larga através de static_cast<T>(buffer + K) = v
// e static_cast<T*>(buffer + K) = v.

[Main]

global buf : B32

global Start() i32 {
    // Escreve u32 no offset 4 do buffer
    static_cast<u32>(buf + 4) = 0x12345678

    // Escreve u16 no offset 12 via ponteiro
    static_cast<u16*>(buf + 12) = 0xABCD

    // Escreve u8 no offset 20
    static_cast<u8>(buf + 20) = 0x42

    // Volta a ler para verificar
    local a : u32 = static_cast<u32>(buf + 4)
    local b : u16 = *static_cast<u16*>(buf + 12)
    local c : u8 = static_cast<u8>(buf + 20)

    return (a == 0x12345678) + (b == 0xABCD) * 2 + (c == 0x42) * 4
}
