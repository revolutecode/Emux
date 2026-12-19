// STD - Manipulacao de Caminhos de Ficheiros (Paths) para Emux
// Suporta separadores Windows (\) e Unix (/).
// Trabalha com buffers bN (sem NUL terminator).

#ifndef EMUX_STD_PATH
#define EMUX_STD_PATH

#include "str.ex"

[std]

// Retorna 1 se o caractere for barra direta ou invertida, 0 caso contrario
global is_sep(c : u8) bool {
    return static_cast<bool>(c == 47 || c == 92) // '/' ou '\\'
}

// Retorna o indice do inicio do nome do ficheiro (apos a ultima barra)
// Retorna bytesof(p) se nao houver barra
global basename_idx(p : b(auto)) usize {
    local n : usize = bytesof(p)
    local last_slash : usize = n // indice apos o ultimo byte (sem barra)
    local i : usize = 0
    while (i < n) {
        if (is_sep(p[i])) {
            last_slash = i + 1
        }
        i = i + 1
    }
    return last_slash
}

// Devolve o indice do nome do ficheiro dentro do buffer
global basename(p : b(auto)) usize {
    return basename_idx(p)
}

// Extrai o diretorio pai para out_buf (tudo antes da ultima barra)
// Retorna o numero de bytes escritos (sem NUL)
global dirname(p : b(auto), out_buf : u8*, buf_len : usize) usize {
    local n : usize = bytesof(p)
    if (buf_len == 0) { return 0 }

    if (n == 0) {
        out_buf[0] = 46 // '.'
        local z : usize = 1
        while (z < buf_len) {
            out_buf[z] = 0
            z = z + 1
        }
        return 1
    }

    local last_idx : i64 = -1
    local i : usize = 0

    while (i < n) {
        if (is_sep(p[i])) {
            last_idx = static_cast<i64>(i)
        }
        i = i + 1
    }

    if (last_idx <= 0) {
        // Sem barra ou barra no inicio
        if (last_idx == 0) {
            out_buf[0] = p[0]
        } else {
            out_buf[0] = 46 // '.'
        }
        local z : usize = 1
        while (z < buf_len) {
            out_buf[z] = 0
            z = z + 1
        }
        return 1
    }

    local copy_len : usize = static_cast<usize>(last_idx)
    local cap : usize = buf_len
    if (copy_len > cap) {
        copy_len = cap
    }

    local j : usize = 0
    while (j < copy_len) {
        out_buf[j] = p[j]
        j = j + 1
    }
    local z : usize = j
    while (z < buf_len) {
        out_buf[z] = 0
        z = z + 1
    }
    return j
}

// Retorna o indice do '.' da extensao do ficheiro dentro do basename,
// ou bytesof(p) se nao houver ponto
global extension_idx(p : b(auto)) usize {
    local n : usize = bytesof(p)
    local base_start : usize = basename_idx(p)
    local dot_idx : usize = n // nao encontrado
    local i : usize = base_start

    while (i < n) {
        if (p[i] == 46) { // '.'
            dot_idx = i
        }
        i = i + 1
    }

    return dot_idx
}

// Verifica se o ficheiro tem a extensao fornecida (ex: ".ex")
global has_extension(p : b(auto), ext : b(auto)) bool {
    local n : usize = bytesof(p)
    local e : usize = bytesof(ext)
    if (e == 0 || e > n) { return 0 }

    local dot : usize = extension_idx(p)
    if (dot == n) { return 0 } // sem ponto

    local ext_start : usize = dot
    local ext_len : usize = n - dot
    if (ext_len != e) { return 0 }

    local i : usize = 0
    while (i < e) {
        if (p[ext_start + i] != ext[i]) { return 0 }
        i = i + 1
    }
    return 1
}

// Concatena dois caminhos garantindo uma unica barra de separacao
// out_buf recebe ponteiro porque e modificado.
global join(out_buf : u8*, buf_len : usize, p1 : b(auto), p2 : b(auto)) usize {
    local n1 : usize = bytesof(p1)
    local n2 : usize = bytesof(p2)
    local cap : usize = buf_len
    if (cap == 0) { return 0 }

    local written : usize = 0

    // Copia p1
    local i : usize = 0
    while (i < n1 && written < cap) {
        out_buf[written] = p1[i]
        written = written + 1
        i = i + 1
    }

    // Preserva o estilo de separador de p1; se nao houver nenhum, usa '\\'.
    local probe : usize = 0
    while (probe < n1 && !is_sep(p1[probe])) {
        probe = probe + 1
    }
    local sep : u8 = 92 // '\\'
    if (probe < n1) {
        sep = p1[probe]
    }

    // Adiciona separador se necessario
    if (written > 0 && !is_sep(out_buf[written - 1]) && written < cap) {
        out_buf[written] = sep
        written = written + 1
    }

    // Pula separadores no inicio de p2
    local j : usize = 0
    while (j < n2 && is_sep(p2[j])) {
        j = j + 1
    }

    // Copia p2
    while (j < n2 && written < cap) {
        out_buf[written] = p2[j]
        written = written + 1
        j = j + 1
    }

    // Zero-fill: o buffer de destino tem tamanho fixo e o comparador de
    // buffers compara a capacidade inteira.
    local z : usize = written
    while (z < cap) {
        out_buf[z] = 0
        z = z + 1
    }

    return written
}

#endif
