// STD - Gestao de Memoria para Emux
// Fornece alocacao dinamica no heap do processo e manipulacao de blocos de memoria.
// Funcoes que escrevem recebem u8* (ponteiro); funcoes que leem podem receber b(auto).

#ifndef EMUX_STD_MEM
#define EMUX_STD_MEM

#include "windows.ex"

[std]

import windows

// Aloca bloco no heap do processo inicializado com zeros (HEAP_ZERO_MEMORY = 0x08)
global alloc(bytes : usize) u8* {
    return windows::HeapAlloc(windows::GetProcessHeap(), 8, bytes)
}

// Libera memoria alocada no heap
global free(ptr : u8*) bool {
    if (ptr == null) {
        return static_cast<bool>(1)
    }
    return static_cast<bool>(windows::HeapFree(windows::GetProcessHeap(), 0, ptr) != 0)
}

// Copia 'count' bytes da origem para o destino.
// Ambos recebem ponteiros porque sao modificados/lidos como memoria crua.
global copy(dst : u8*, src : u8*, count : usize) void {
    local i : usize = 0
    local words : usize = count / 8

    if (words > 0) {
        local d : u64* = reinterpret_cast<u64*>(dst)
        local s : u64* = reinterpret_cast<u64*>(src)
        local w : usize = 0
        while (w < words) {
            d[w] = s[w]
            w = w + 1
        }
        i = words * 8
    }

    while (i < count) {
        dst[i] = src[i]
        i = i + 1
    }
}

global mem_copy(dst : u8*, src : u8*, count : usize) void {
    copy(dst, src, count)
}

// Preenche 'count' bytes do destino com o valor 'val'.
// dst e um ponteiro porque e modificado.
global set(dst : u8*, val : u8, count : usize) void {
    local i : usize = 0
    local words : usize = count / 8

    if (words > 0) {
        local pattern : u64 =
            static_cast<u64>(val) * static_cast<u64>(0x0101010101010101)
        local d : u64* = reinterpret_cast<u64*>(dst)
        local w : usize = 0
        while (w < words) {
            d[w] = pattern
            w = w + 1
        }
        i = words * 8
    }

    while (i < count) {
        dst[i] = val
        i = i + 1
    }
}

global mem_set(dst : u8*, val : u8, count : usize) void {
    set(dst, val, count)
}

// Compara dois blocos de memoria; retorna 1 se forem identicos, 0 caso contrario
// Ambos recebem b(auto) porque apenas leem.
global equal(a : b(auto), b : b(auto), count : usize) bool {
    local words : usize = count / 8

    if (words > 0) {
        local wa : u64* = reinterpret_cast<u64*>(static_cast<u8*>(&a))
        local wb : u64* = reinterpret_cast<u64*>(static_cast<u8*>(&b))
        local w : usize = 0
        while (w < words) {
            if (wa[w] != wb[w]) {
                return static_cast<bool>(0)
            }
            w = w + 1
        }
    }

    local i : usize = words * 8
    while (i < count) {
        if (a[i] != b[i]) {
            return static_cast<bool>(0)
        }
        i = i + 1
    }
    return static_cast<bool>(1)
}

global mem_equal(a : b(auto), b : b(auto), count : usize) bool {
    return equal(a, b, count)
}

#endif
