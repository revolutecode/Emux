// STD - Manipulacao de Cadeias de Caracteres (Strings) para Emux
// Trabalha com buffers bN (sem NUL terminator).
// Funcoes que leem recebem b(auto); funcoes que escrevem recebem u8*.

#ifndef EMUX_STD_STR
#define EMUX_STD_STR

[std]

// Retorna o comprimento da cadeia (numero de bytes no buffer)
global len(s : b(auto)) usize {
    return bytesof(s)
}

global str_len(s : b(auto)) usize {
    return len(s)
}

// Compara lexicograficamente duas cadeias (estilo strcmp)
// Retorna < 0 se s1 < s2, 0 se s1 == s2, > 0 se s1 > s2
global str_cmp(s1 : b(auto), s2 : b(auto)) i32 {
    local n1 : usize = bytesof(s1)
    local n2 : usize = bytesof(s2)
    local i : usize = 0
    local limit : usize = n1
    if (n2 < n1) { limit = n2 }

    while (i < limit) {
        local c1 : i32 = static_cast<i32>(s1[i])
        local c2 : i32 = static_cast<i32>(s2[i])
        if (c1 != c2) { return c1 - c2 }
        i = i + 1
    }

    // Mesmo tamanho e mesmo conteudo: iguais
    if (n1 == n2) { return 0 }
    return static_cast<i32>(n1 - n2)
}

// Retorna 1 se ambas as cadeias forem identicas, 0 caso contrario
global str_equal(s1 : b(auto), s2 : b(auto)) bool {
    return str_cmp(s1, s2) == 0
}

global streq(s1 : b(auto), s2 : b(auto)) bool {
    return str_equal(s1, s2)
}

// Verifica se a cadeia comeca com o prefixo indicado
global starts_with(s : b(auto), prefix : b(auto)) bool {
    local n : usize = bytesof(s)
    local p : usize = bytesof(prefix)
    if (p > n) { return 0 }
    local i : usize = 0
    while (i < p) {
        if (s[i] != prefix[i]) { return 0 }
        i = i + 1
    }
    return 1
}

// Verifica se a cadeia termina com o sufixo indicado
global ends_with(s : b(auto), suffix : b(auto)) bool {
    local n : usize = bytesof(s)
    local p : usize = bytesof(suffix)
    if (p > n) { return 0 }
    local offset : usize = n - p
    local i : usize = 0
    while (i < p) {
        if (s[offset + i] != suffix[i]) { return 0 }
        i = i + 1
    }
    return 1
}

// Copia de src para dst ate no maximo max_len bytes.
// dst recebe um ponteiro porque e modificado.
global str_copy(dst : u8*, src : b(auto), max_len : usize) usize {
    local m : usize = bytesof(src)
    local limit : usize = max_len
    if (m < limit) { limit = m }

    local i : usize = 0
    while (i < limit) {
        dst[i] = src[i]
        i = i + 1
    }
    return limit
}

// Verifica se o caractere e digito decimal '0'-'9'
global is_digit(c : u8) bool {
    return static_cast<bool>(c >= 48 && c <= 57)
}

// Converte caractere para maiusculo
global to_upper(c : u8) u8 {
    if (c >= 97 && c <= 122) {
        return c - 32
    }
    return c
}

// Converte caractere para minusculo
global to_lower(c : u8) u8 {
    if (c >= 65 && c <= 90) {
        return c + 32
    }
    return c
}

// Converte string decimal para inteiro i64 (com suporte a sinal negativo)
global atoi(s : b(auto)) i64 {
    local n : usize = bytesof(s)
    local i : usize = 0
    local sign : i64 = 1

    if (i < n && s[i] == 45) { // '-'
        sign = -1
        i = i + 1
    } else {
        if (i < n && s[i] == 43) { // '+'
            i = i + 1
        }
    }

    local res : i64 = 0
    while (i < n && is_digit(s[i])) {
        local digit : i64 = static_cast<i64>(s[i] - 48)
        res = (res * 10) + digit
        i = i + 1
    }

    return res * sign
}

// Converte inteiro i64 para representacao decimal ASCII em buf
// buf e um ponteiro porque e modificado.
// Retorna a quantidade de caracteres gravados
global itoa(val : i64, buf : u8*, buf_len : usize) usize {
    if (buf_len < 1) { return 0 }

    if (val == 0) {
        buf[0] = 48 // '0'
        return 1
    }

    // A magnitude calcula-se em u64: -INT64_MIN nao cabe em i64.
    local is_neg : u8 = 0
    local mag : u64
    if (val < 0) {
        is_neg = 1
        mag = 0 - static_cast<u64>(val)
    } else {
        mag = static_cast<u64>(val)
    }

    // Gera digitos invertidos
    local temp : B32
    local count : usize = 0

    while (mag > 0 && count < 30) {
        local rem : u64 = mag % 10
        temp[count] = static_cast<u8>(48 + rem)
        mag = mag / 10
        count = count + 1
    }

    if (is_neg != 0) {
        temp[count] = 45 // '-'
        count = count + 1
    }

    // Inverte para o buffer de destino
    local written : usize = 0
    local limit : usize = count
    if (buf_len < limit) { limit = buf_len }
    while (written < limit) {
        buf[written] = temp[count - 1 - written]
        written = written + 1
    }

    return written
}

#endif
