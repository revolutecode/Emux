// STD - Utilidades Matematicas e Aritmetica Inteira para Emux

#ifndef EMUX_STD_MATH
#define EMUX_STD_MATH

[std]

// Retorna o valor absoluto de x.
// INT64_MIN nao tem representacao positiva em i64 (2^63 nao cabe): devolve-se
// o proprio INT64_MIN, que e o padrao de bits correto para a magnitude 2^63.
global abs(x : i64) i64 {
    if (x < 0) {
        if (x == -9223372036854775807 - 1) {
            return x
        }
        return -x
    }
    return x
}

// Retorna o menor entre a e b
global min(a : i64, b : i64) i64 {
    if (a < b) {
        return a
    }
    return b
}

// Retorna o maior entre a e b
global max(a : i64, b : i64) i64 {
    if (a > b) {
        return a
    }
    return b
}

// Limita o valor ao intervalo [low, high]
global clamp(x : i64, low : i64, high : i64) i64 {
    if (x < low) {
        return low
    }
    if (x > high) {
        return high
    }
    return x
}

// Retorna o sinal do numero (-1, 0 ou 1)
global sign(x : i64) i32 {
    if (x > 0) {
        return 1
    }
    if (x < 0) {
        return -1
    }
    return 0
}

// Exponenciacao inteira rapida por quadrado
global pow(base : i64, exp : u32) i64 {
    local res : i64 = 1
    local b : i64 = base
    local e : u32 = exp

    while (e > 0) {
        if ((e % 2) != 0) {
            res = res * b
        }
        b = b * b
        e = e / 2
    }

    return res
}

// Raiz quadrada inteira (metodo babilonico / Newton)
global sqrt(n : u64) u64 {
    if (n == 0) {
        return 0
    }
    if (n <= 3) {
        return 1
    }

    local x0 : u64 = n / 2
    local x1 : u64 = (x0 + (n / x0)) / 2

    while (x1 < x0) {
        x0 = x1
        x1 = (x0 + (n / x0)) / 2
    }

    return x0
}

// Maximo divisor comum (Algoritmo de Euclides)
global gcd(a : i64, b : i64) i64 {
    local x : i64 = abs(a)
    local y : i64 = abs(b)

    while (y != 0) {
        local temp : i64 = y
        y = x % y
        x = temp
    }

    return x
}

// Minimo multiplo comum
global lcm(a : i64, b : i64) i64 {
    if (a == 0 || b == 0) {
        return 0
    }
    return abs(a * (b / gcd(a, b)))
}

// Rotacao de bits para a esquerda (64-bit)
global rol64(val : u64, shift : u32) u64 {
    local s : u32 = shift % 64
    if (s == 0) {
        return val
    }
    return (val << s) | (val >> (64 - s))
}

// Rotacao de bits para a direita (64-bit)
global ror64(val : u64, shift : u32) u64 {
    local s : u32 = shift % 64
    if (s == 0) {
        return val
    }
    return (val >> s) | (val << (64 - s))
}

#endif
