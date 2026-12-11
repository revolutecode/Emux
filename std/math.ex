// STD - Utilidades Matematicas e Aritmetica Inteira para Emux

#ifndef EMUX_STD_MATH
#define EMUX_STD_MATH

[std]

// Retorna o valor absoluto de x. A largura vem do argumento (i8..i128).
// Em complemento de dois -INT_MIN == INT_MIN, por isso a negacao ja produz o
// padrao de bits correto para a magnitude 2^(n-1); nao e preciso caso especial.
global abs(x : i(auto)) i(auto) {
    if (x < 0) {
        return -x
    }
    return x
}

// Retorna o menor entre a e b
global min(a : i(auto), b : i(auto)) i(auto) {
    if (a < b) {
        return a
    }
    return b
}

// Retorna o maior entre a e b
global max(a : i(auto), b : i(auto)) i(auto) {
    if (a > b) {
        return a
    }
    return b
}

// Limita o valor ao intervalo [low, high]
global clamp(x : i(auto), low : i(auto), high : i(auto)) i(auto) {
    if (x < low) {
        return low
    }
    if (x > high) {
        return high
    }
    return x
}

// Retorna o sinal do numero (-1, 0 ou 1)
global sign(x : i(auto)) i32 {
    if (x > 0) {
        return 1
    }
    if (x < 0) {
        return -1
    }
    return 0
}

// Exponenciacao inteira rapida por quadrado
global pow(base : i(auto), exp : u32) i(auto) {
    local res : i(auto) = 1
    local b : i(auto) = base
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
global sqrt(n : u(auto)) u(auto) {
    if (n == 0) {
        return 0
    }
    if (n <= 3) {
        return 1
    }

    local x0 : u(auto) = n / 2
    local x1 : u(auto) = (x0 + (n / x0)) / 2

    while (x1 < x0) {
        x0 = x1
        x1 = (x0 + (n / x0)) / 2
    }

    return x0
}

// Maximo divisor comum (Algoritmo de Euclides), recursivo e generico.
// A largura e a mesma dos argumentos; a inferencia das chamadas internas usa
// a especializacao concreta (ex.: gcd$i64 chama gcd$i64).
global gcd(a : i(auto), b : i(auto)) i(auto) {
    if (b == 0) {
        return abs(a)
    }
    return gcd(b, a % b)
}

// Minimo multiplo comum. Generico: aceita qualquer inteiro com sinal.
global lcm(a : i(auto), b : i(auto)) i(auto) {
    if (a == 0 || b == 0) {
        return 0
    }
    return abs(a / gcd(a, b) * b)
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
