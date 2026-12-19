// Runtime numerico do Emux em Exir (self-hosted)
// Escrito em Emux restrito a u1..u64/i1..u64, ponteiros e buffers
// Injetado no modulo antes do ExirOptimizer para otimizacao conjunta

[Runtime]

// ============================================================================
// Constantes e macros
// ============================================================================

// RT_K = 3 bits de guarda/arredondamento/sticky
// Nao ha macros em Exir, usamos constantes

// ============================================================================
// Utilidades de bytes (little-endian)
// ============================================================================

global rt_zero(dst : u8*, n : u32) void {
    local i : u32 = 0
    while (i < n) {
        dst[i] = 0
        i = i + 1
    }
}

global rt_copy(dst : u8*, src : u8*, n : u32) void {
    local i : u32 = 0
    while (i < n) {
        dst[i] = src[i]
        i = i + 1
    }
}

global rt_is_zero(a : u8*, n : u32) u1 {
    local i : u32 = 0
    local acc : u8 = 0
    while (i < n) {
        acc = acc | a[i]
        i = i + 1
    }
    return static_cast<u1>(acc == 0)
}

global rt_cmp(a : u8*, b : u8*, n : u32) i32 {
    local i : i32 = 0
    // loop from n-1 down to 0
    local idx : u32 = n
    while (idx > 0) {
        idx = idx - 1
        if (a[idx] != b[idx]) {
            return a[idx] < b[idx] ? -1 : 1
        }
    }
    return 0
}

global rt_add(dst : u8*, a : u8*, b : u8*, n : u32) u32 {
    local i : u32 = 0
    local carry : u32 = 0
    while (i < n) {
        // Casts explicitos: em Emux 'u8 + u8' fica em u8 e perderia o
        // transporte antes de chegar ao u32 de 'sum'.
        local sum : u32 = static_cast<u32>(a[i]) + static_cast<u32>(b[i]) + carry
        dst[i] = static_cast<u8>(sum & 0xFF)
        carry = sum >> 8
        i = i + 1
    }
    return carry
}

global rt_sub(dst : u8*, a : u8*, b : u8*, n : u32) void {
    local i : u32 = 0
    local borrow : i32 = 0
    while (i < n) {
        local diff : i32 = static_cast<i32>(a[i]) - static_cast<i32>(b[i]) - borrow
        dst[i] = static_cast<u8>(diff & 0xFF)
        borrow = diff < 0 ? 1 : 0
        i = i + 1
    }
}

global rt_neg(dst : u8*, a : u8*, n : u32) void {
    local i : u32 = 0
    local carry : u32 = 1
    while (i < n) {
        local value : u32 = static_cast<u32>(~a[i]) + carry
        dst[i] = static_cast<u8>(value & 0xFF)
        carry = value >> 8
        i = i + 1
    }
}

global rt_is_negative(a : u8*, n : u32) u1 {
    return static_cast<u1>(n != 0 && (a[n - 1] & 0x80) != 0)
}

global rt_bit_get(a : u8*, index : u32) u32 {
    return (a[index >> 3] >> (index & 7)) & 1
}

global rt_bit_set(a : u8*, index : u32, value : u32) void {
    local mask : u8 = static_cast<u8>(1 << (index & 7))
    if (value != 0) {
        a[index >> 3] = a[index >> 3] | mask
    } else {
        a[index >> 3] = a[index >> 3] & ~mask
    }
}

global rt_bit_len(a : u8*, n : u32) u32 {
    local i : i32 = static_cast<i32>(n) - 1
    while (i >= 0) {
        if (a[i] != 0) {
            local bits : u32 = 0
            local value : u8 = a[i]
            while (value != 0) {
                value = value >> 1
                bits = bits + 1
            }
            return i * 8 + bits
        }
        i = i - 1
    }
    return 0
}

// d = s << count; d pode ser o mesmo buffer que s
global rt_shl(dst : u8*, src : u8*, n : u32, count : u32) void {
    if (count >= n * 8) {
        rt_zero(dst, n)
        return
    }

    local byte_shift : u32 = static_cast<u32>(count >> 3)
    local bit_shift : u32 = static_cast<u32>(count & 7)

    local i : i32 = static_cast<i32>(n) - 1
    while (i >= 0) {
        local value : u32 = 0
        local j : i32 = i - byte_shift
        if (j >= 0) {
            value = src[j] << bit_shift
            if (bit_shift != 0 && j > 0) {
                value = value | (src[j - 1] >> (8 - bit_shift))
            }
        }
        dst[i] = static_cast<u8>(value & 0xFF)
        i = i - 1
    }
}

// d = s >> count, com os bits descartados sinalizados no retorno
global rt_shr_sticky(dst : u8*, dn : u32, src : u8*, sn : u32, count : u64) u32 {
    local total : u64 = sn * 8
    local sticky : u32 = 0

    if (count >= total) {
        sticky = rt_is_zero(src, sn) ? 0 : 1
    } else {
        local byte_shift : u32 = static_cast<u32>(count >> 3)
        local bit_shift : u32 = static_cast<u32>(count & 7)

        local i : u32 = 0
        while (i < byte_shift && i < sn) {
            sticky = sticky | src[i]
            i = i + 1
        }

        if (bit_shift != 0 && byte_shift < sn) {
            sticky = sticky | (src[byte_shift] & ((1 << bit_shift) - 1))
        }
    }

    if (count >= total) {
        rt_zero(dst, dn)
        return sticky != 0
    }

    local byte_shift : u32 = static_cast<u32>(count >> 3)
    local bit_shift : u32 = static_cast<u32>(count & 7)

    local i : u32 = 0
    while (i < dn) {
        local j : u64 = i + byte_shift
        local value : u32 = j < sn ? src[j] >> bit_shift : 0
        if (bit_shift != 0 && j + 1 < sn) {
            value = value | (src[j + 1] << (8 - bit_shift))
        }
        dst[i] = static_cast<u8>(value & 0xFF)
        i = i + 1
    }

    return sticky != 0
}

// d = a * b em 2n bytes
global rt_mul_full(dst : u8*, a : u8*, b : u8*, n : u32) void {
    rt_zero(dst, 2 * n)

    local i : u32 = 0
    while (i < n) {
        local carry : u32 = 0
        local ai : u32 = a[i]

        local j : u32 = 0
        while (j < n) {
            local value : u32 = dst[i + j] + ai * b[j] + carry
            dst[i + j] = static_cast<u8>(value & 0xFF)
            carry = value >> 8
            j = j + 1
        }

        local k : u32 = i + n
        while (carry != 0 && k < 2 * n) {
            local value : u32 = dst[k] + carry
            dst[k] = static_cast<u8>(value & 0xFF)
            carry = value >> 8
            k = k + 1
        }

        i = i + 1
    }
}

// q = a / b e rem = a % b
global rt_divmod(q : u8*, rem : u8*, a : u8*, aBits : u32, b : u8*, bBytes : u32) void {
    local rem_bytes : u32 = bBytes + 1

    rt_zero(q, (aBits + 7) / 8)
    rt_zero(rem, rem_bytes)

    local i : i32 = static_cast<i32>(aBits) - 1
    while (i >= 0) {
        local k : i32 = static_cast<i32>(rem_bytes) - 1
        while (k > 0) {
            rem[k] = (rem[k] << 1) | (rem[k - 1] >> 7)
            k = k - 1
        }
        rem[0] = rem[0] << 1
        rem[0] = static_cast<u8>(rem[0] | rt_bit_get(a, i))

        local ge : i32 = (rem[bBytes] != 0 || rt_cmp(rem, b, bBytes) >= 0) ? 1 : 0

        if (ge != 0) {
            local borrow : i32 = 0
            local k2 : u32 = 0
            while (k2 < rem_bytes) {
                local bk : i32 = k2 < bBytes ? b[k2] : 0
                local diff : i32 = rem[k2] - bk - borrow
                rem[k2] = static_cast<u8>(diff & 0xFF)
                borrow = diff < 0 ? 1 : 0
                k2 = k2 + 1
            }
            rt_bit_set(q, i, 1)
        }

        i = i - 1
    }
}

global rt_add_at(x : u8*, bytes : u32, index : u32) void {
    local byte_index : u32 = index >> 3
    local add : u32 = 1 << (index & 7)

    while (byte_index < bytes) {
        local value : u32 = x[byte_index] + add
        x[byte_index] = static_cast<u8>(value & 0xFF)
        if (value <= 0xFF) {
            return
        }
        add = 1
        byte_index = byte_index + 1
    }
}

// ============================================================================
// Helpers de inteiros largos
// ============================================================================

global rt_fill(d : u8*, n : u32, value : u8) void {
    local i : u32 = 0
    while (i < n) {
        d[i] = value
        i = i + 1
    }
}

// d = s >> count com extensao de sinal
global rt_sar(dst : u8*, src : u8*, n : u32, count : u64) void {
    local sign : u8 = (n != 0 && (src[n - 1] & 0x80) != 0) ? 0xFF : 0x00
    local total : u64 = n * 8

    if (count >= total) {
        rt_fill(dst, n, sign)
        return
    }

    local byte_shift : u32 = static_cast<u32>(count >> 3)
    local bit_shift : u32 = static_cast<u32>(count & 7)

    local i : u32 = 0
    while (i < n) {
        local j : u64 = i + byte_shift
        local value : u32
        if (j < n) {
            value = src[j] >> bit_shift
            if (bit_shift != 0) {
                local hi : u8 = (j + 1 < n) ? src[j + 1] : sign
                value = value | (hi << (8 - bit_shift))
            }
        } else {
            value = sign
        }
        dst[i] = static_cast<u8>(value & 0xFF)
        i = i + 1
    }
}

// d = a * b truncado a n bytes
global rt_mul_trunc(dst : u8*, a : u8*, b : u8*, n : u32) void {
    rt_zero(dst, n)

    local i : u32 = 0
    while (i < n) {
        local carry : u32 = 0
        local ai : u32 = a[i]

        local j : u32 = 0
        while (i + j < n) {
            local value : u32 = dst[i + j] + ai * b[j] + carry
            dst[i + j] = static_cast<u8>(value & 0xFF)
            carry = value >> 8
            j = j + 1
        }

        i = i + 1
    }
}

global rt_wide_divmod(q : u8*, rem : u8*, a : u8*, b : u8*, n : u32) void {
    if (rt_is_zero(b, n) != 0) {
        trap
    }

    local rem_buf : u8[n + 1]
    rt_divmod(q, rem_buf, a, n * 8, b, n)

    if (rem != 0) {
        rt_copy(rem, rem_buf, n)
    }
}

global rt_wide_abs(dst : u8*, src : u8*, n : u32) void {
    rt_copy(dst, src, n)
    if (rt_is_negative(src, n) != 0) {
        rt_neg(dst, dst, n)
    }
}

// MIN / -1 nao cabe no tipo: trap explicito
global rt_wide_overflow(a : u8*, b : u8*, n : u32) void {
    local i : u32 = 0
    while (i < n) {
        if (b[i] != 0xFF) return
        i = i + 1
    }

    if (n == 0 || a[n - 1] != 0x80) return

    local i2 : u32 = 0
    while (i2 + 1 < n) {
        if (a[i2] != 0) return
        i2 = i2 + 1
    }

    trap
}

global __emux_wcmp(a : u8*, b : u8*, bytes : u32, sign : u32) i32 {
    if (sign != 0) {
        local sa : u8 = a[bytes - 1] & 0x80
        local sb : u8 = b[bytes - 1] & 0x80
        if (sa != sb) {
            if (sa != 0) {
                return -1
            }
            return 1
        }
    }
    return rt_cmp(a, b, bytes)
}

global __emux_wcopy(dst : u8*, src : u8*, n : u32) void {
    rt_copy(dst, src, n)
}

global __emux_wadd(dst : u8*, a : u8*, b : u8*, n : u32) void {
    rt_add(dst, a, b, n)
}

global __emux_wsub(dst : u8*, a : u8*, b : u8*, n : u32) void {
    rt_sub(dst, a, b, n)
}

global __emux_wand(dst : u8*, a : u8*, b : u8*, n : u32) void {
    local i : u32 = 0
    while (i < n) {
        dst[i] = a[i] & b[i]
        i = i + 1
    }
}

global __emux_wor(dst : u8*, a : u8*, b : u8*, n : u32) void {
    local i : u32 = 0
    while (i < n) {
        dst[i] = a[i] | b[i]
        i = i + 1
    }
}

global __emux_wxor(dst : u8*, a : u8*, b : u8*, n : u32) void {
    local i : u32 = 0
    while (i < n) {
        dst[i] = a[i] ^ b[i]
        i = i + 1
    }
}

global __emux_wneg(dst : u8*, a : u8*, n : u32) void {
    rt_neg(dst, a, n)
}

global __emux_wnot(dst : u8*, a : u8*, n : u32) void {
    local i : u32 = 0
    while (i < n) {
        dst[i] = ~a[i]
        i = i + 1
    }
}

// Mascara os bits acima da largura util do tipo: o ultimo byte fica so com
// 'bits % 8' bits e, se o tipo tem sinal, o bit de sinal propaga-se dentro
// desse byte. Espelha o antigo EmitWideMask do backend x64.
global __emux_wnorm(dst : u8*, bytes : u32, bits : u32, sign : u32) void {
    local top : u32 = bits & 7
    if (top == 0 || bytes == 0) {
        return
    }

    local mask : u32 = (1 << top) - 1
    local last : u32 = bytes - 1
    dst[last] = static_cast<u8>(static_cast<u32>(dst[last]) & mask)

    if (sign != 0 && (static_cast<u32>(dst[last]) & (1 << (top - 1))) != 0) {
        dst[last] = static_cast<u8>(static_cast<u32>(dst[last]) | (0xFF ^ mask))
    }
}

// Estende 'src' para 'dst_bytes' bytes: copia o que couber e preenche o resto
// com zero ou com o byte de sinal (o bit mais alto do ultimo byte da origem).
// Substitui o extend-fill inline que o backend x64 emitia nos casts largos.
global __emux_wext(dst : u8*, dst_bytes : u32, src : u8*, src_bytes : u32, sign : u32) void {
    if (dst_bytes == 0 || src_bytes == 0) {
        return
    }

    local copy : u32 = src_bytes < dst_bytes ? src_bytes : dst_bytes
    rt_copy(dst, src, copy)

    if (src_bytes >= dst_bytes) {
        return
    }

    local fill : u8 = 0
    if (sign != 0 && (src[src_bytes - 1] & 0x80) != 0) {
        fill = 0xFF
    }

    local i : u32 = copy
    while (i < dst_bytes) {
        dst[i] = fill
        i = i + 1
    }
}

// Contagem de shift saturada: le os 32 bits baixos e devolve 0xFFFFFFFF quando
// qualquer byte acima do quarto e nao nulo ou quando a contagem ja excede os
// bits do tipo. Os helpers de shift tratam qualquer contagem >= n*8 como
// 'preenche tudo', por isso saturar e equivalente ao que o backend fazia.
global __emux_wcount(src : u8*, bytes : u32, bits : u32) u32 {
    local low : u32 = 0
    local i : u32 = 0

    while (i < 4 && i < bytes) {
        low = low | (static_cast<u32>(src[i]) << (i * 8))
        i = i + 1
    }

    while (i < bytes) {
        if (src[i] != 0) {
            return 0xFFFFFFFF
        }
        i = i + 1
    }

    if (bytes != 0 && low >= bits) {
        return 0xFFFFFFFF
    }

    return low
}

global __emux_wshl(dst : u8*, a : u8*, count : u32, n : u32) void {
    rt_shl(dst, a, n, count)
}

global __emux_wshr(dst : u8*, a : u8*, count : u32, n : u32) void {
    rt_shr_sticky(dst, n, a, n, count)
}

global __emux_wsar(dst : u8*, a : u8*, count : u32, n : u32) void {
    rt_sar(dst, a, n, count)
}

global __emux_wmul(dst : u8*, a : u8*, b : u8*, n : u32) void {
    rt_mul_trunc(dst, a, b, n)
}

global __emux_wudiv(dst : u8*, a : u8*, b : u8*, n : u32) void {
    rt_wide_divmod(dst, 0, a, b, n)
}

global __emux_wurem(dst : u8*, a : u8*, b : u8*, n : u32) void {
    rt_wide_divmod(dst, dst, a, b, n)
}

global __emux_wsdiv(dst : u8*, a : u8*, b : u8*, n : u32) void {
    local size : u32 = n != 0 ? n : 1

    rt_wide_overflow(a, b, n)

    local a_abs : u8[size]
    local b_abs : u8[size]
    rt_wide_abs(a_abs, a, n)
    rt_wide_abs(b_abs, b, n)

    rt_wide_divmod(dst, 0, a_abs, b_abs, n)

    if (rt_is_negative(a, n) != rt_is_negative(b, n)) {
        rt_neg(dst, dst, n)
    }
}

global __emux_wsrem(dst : u8*, a : u8*, b : u8*, n : u32) void {
    local size : u32 = n != 0 ? n : 1

    rt_wide_overflow(a, b, n)

    local a_abs : u8[size]
    local b_abs : u8[size]
    rt_wide_abs(a_abs, a, n)
    rt_wide_abs(b_abs, b, n)

    rt_wide_divmod(dst, dst, a_abs, b_abs, n)

    if (rt_is_negative(a, n) != 0) {
        rt_neg(dst, dst, n)
    }
}

// ============================================================================
// Floats - structures and helpers
// ============================================================================

// rt_fmt is passed as packed spec: bits | (exponent_bits << 20)
// We decode it inline

global rt_make_fmt_exponent_bits(spec : u64) u32 {
    return static_cast<u32>((spec >> 20) & 0x3F)
}

global rt_make_fmt_precision(spec : u64) u32 {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    return bits - exp_bits
}

global rt_make_fmt_bytes(spec : u64) u32 {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    return bits / 8
}

global rt_make_fmt_bias(spec : u64) u32 {
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    return (1 << (exp_bits - 1)) - 1
}

global rt_make_fmt_exponent_max(spec : u64) u64 {
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    return (1 << exp_bits) - 1
}

// decode float - returns class (0=finite, 1=zero, 2=inf, 3=nan)
global rt_f_decode(a : u8*, spec : u64, sign : u32*, exponent : i64*, significand : u8*, significand_bytes : u32) u32 {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits

    sign[0] = rt_bit_get(a, bits - 1)

    local field : u64 = 0
    local i : u32 = 0
    while (i < exp_bits) {
        field = field | (rt_bit_get(a, precision - 1 + i) << i)
        i = i + 1
    }

    rt_zero(significand, significand_bytes)
    local i2 : u32 = 0
    while (i2 + 1 < precision) {
        rt_bit_set(significand, i2, rt_bit_get(a, i2))
        i2 = i2 + 1
    }

    local exponent_max : u64 = rt_make_fmt_exponent_max(spec)

    if (field == exponent_max) {
        local mantissa : u32 = 0
        local i3 : u32 = 0
        while (i3 + 1 < precision) {
            mantissa = mantissa | rt_bit_get(a, i3)
            i3 = i3 + 1
        }
        return mantissa != 0 ? 3 : 2
    }

    if (field == 0) {
        return 1
    }

    rt_bit_set(significand, precision - 1, 1)
    exponent[0] = static_cast<i64>(field) - static_cast<i64>(rt_make_fmt_bias(spec))
    return 0
}

// Comparacao de floats (classificacao + sinal + expoente + mantissa).
// Devolve -1, 0 ou +1; 127 quando algum operando e NaN.
global rt_f_cmp(a : u8*, b : u8*, spec : u64) i32 {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits

    local sign_a : u32 = 0
    local sign_b : u32 = 0
    local exp_a : i64 = 0
    local exp_b : i64 = 0
    local sig_a : u8[16]
    local sig_b : u8[16]
    rt_zero(sig_a, 16)
    rt_zero(sig_b, 16)

    local class_a : u32 = rt_f_decode(a, spec, &sign_a, &exp_a, sig_a, 16)
    local class_b : u32 = rt_f_decode(b, spec, &sign_b, &exp_b, sig_b, 16)

    // Qualquer NaN: codigo especial.
    if (class_a == 3 || class_b == 3) {
        return 127
    }

    // -Zero == +Zero.
    if (class_a == 1 && class_b == 1) {
        return 0
    }

    // Infinito negativo e o menor; infinito positivo o maior.
    if (class_a == 2 && class_b == 2) {
        if (sign_a == sign_b) {
            return 0
        }
        return sign_a != 0 ? -1 : 1
    }
    if (class_a == 2) {
        return sign_a != 0 ? -1 : 1
    }
    if (class_b == 2) {
        return sign_b != 0 ? 1 : -1
    }

    // Zero vs finito: o sinal do zero decide.
    if (class_a == 1) {
        return sign_b != 0 ? 1 : -1
    }
    if (class_b == 1) {
        return sign_a != 0 ? -1 : 1
    }

    // Ambos finitos: sinal primeiro.
    if (sign_a != sign_b) {
        return sign_a != 0 ? -1 : 1
    }

    // Mesmo sinal: expoente decide.
    if (exp_a != exp_b) {
        if (exp_a < exp_b) {
            return sign_a != 0 ? 1 : -1
        }
        return sign_a != 0 ? -1 : 1
    }

    // Mesmo expoente: mantissa decide. Para negativos, maior magnitude
    // corresponde a menor valor.
    local i : u32 = precision / 8
    while (i > 0) {
        i = i - 1
        if (sig_a[i] != sig_b[i]) {
            local order : i32 = sig_a[i] < sig_b[i] ? -1 : 1
            return sign_a != 0 ? -order : order
        }
    }
    return 0
}

global rt_f_write_zero(dst : u8*, spec : u64, sign : u32) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local bytes : u32 = bits / 8
    rt_zero(dst, bytes)
    rt_bit_set(dst, bits - 1, sign)
}

global rt_f_write_inf(dst : u8*, spec : u64, sign : u32) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local bytes : u32 = bits / 8
    rt_zero(dst, bytes)
    rt_bit_set(dst, bits - 1, sign)
    local i : u32 = 0
    while (i < exp_bits) {
        rt_bit_set(dst, precision - 1 + i, 1)
        i = i + 1
    }
}

global rt_f_write_nan(dst : u8*, spec : u64) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local bytes : u32 = bits / 8
    rt_zero(dst, bytes)
    local i : u32 = 0
    while (i < exp_bits) {
        rt_bit_set(dst, precision - 1 + i, 1)
        i = i + 1
    }
    rt_bit_set(dst, precision - 2, 1)
}

// Finalize normalized float value
global rt_f_finalize(dst : u8*, spec : u64, x : u8*, width : u32, base : i64, sticky : u32, tail : i32, sign : u32, scratch : u8*) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local target : u32 = precision + 3
    local exponent_max : u64 = rt_make_fmt_exponent_max(spec)
    local bias : u32 = rt_make_fmt_bias(spec)

    local length : u32 = rt_bit_len(x, width)

    if (length == 0) {
        rt_f_write_zero(dst, spec, sign)
        return
    }

    if (length > target) {
        local shift : u32 = length - target
        sticky = sticky | rt_shr_sticky(scratch, width, x, width, shift)
        rt_copy(x, scratch, width)
        base = base + shift
        length = target
    } else if (length < target) {
        local shift : u32 = target - length
        rt_shl(scratch, x, width, shift)
        rt_copy(x, scratch, width)
        base = base - shift
    }

    if (base + bias >= exponent_max) {
        rt_f_write_inf(dst, spec, sign)
        return
    }

    if (base + bias <= 0) {
        rt_f_write_zero(dst, spec, sign)
        return
    }

    local guard : u32 = rt_bit_get(x, 2)
    local round_bit : u32 = rt_bit_get(x, 1)
    local low : u32 = rt_bit_get(x, 3)
    local lost : u32 = sticky | rt_bit_get(x, 0)

    local roundUp : i32 = 0
    if (guard != 0) {
        if ((round_bit == 0 && lost == 0)) {
            roundUp = (tail > 0 || (tail == 0 && low != 0)) ? 1 : 0
        } else {
            roundUp = 1
        }
    }

    if (roundUp != 0) {
        rt_add_at(x, width, 3)
        if (rt_bit_get(x, precision + 3) != 0) {
            rt_shr_sticky(scratch, width, x, width, 1)
            rt_copy(x, scratch, width)
            base = base + 1
            if (base + bias >= exponent_max) {
                rt_f_write_inf(dst, spec, sign)
                return
            }
        }
    }

    local field : u64 = static_cast<u64>(base + bias)

    local bytes : u32 = bits / 8
    rt_zero(dst, bytes)
    rt_bit_set(dst, bits - 1, sign)

    local i : u32 = 0
    while (i < exp_bits) {
        rt_bit_set(dst, precision - 1 + i, static_cast<u32>((field >> i) & 1))
        i = i + 1
    }

    local i2 : u32 = 0
    while (i2 + 1 < precision) {
        rt_bit_set(dst, i2, rt_bit_get(x, 3 + i2))
        i2 = i2 + 1
    }
}

// Float add/sub
global rt_f_addsub(dst : u8*, a : u8*, b : u8*, spec : u64, subtract : i32) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local width : u32 = (precision + 3 + 1 + 7) / 8

    local sig_a : u8[width]
    local sig_b : u8[width]
    local op_a : u8[width]
    local op_b : u8[width]
    local x : u8[width]
    local scratch : u8[width]

    local sign_a : u32 = 0
    local sign_b : u32 = 0
    local exp_a : i64 = 0
    local exp_b : i64 = 0

    local class_a : u32 = rt_f_decode(a, spec, &sign_a, &exp_a, sig_a, width)
    local class_b : u32 = rt_f_decode(b, spec, &sign_b, &exp_b, sig_b, width)

    if (class_a == 3 || class_b == 3) {
        rt_f_write_nan(dst, spec)
        return
    }

    local sign_b_effective : u32 = sign_b ^ (subtract != 0 ? 1 : 0)

    if (class_a == 2 || class_b == 2) {
        if (class_a == 2 && class_b == 2 && sign_a != sign_b_effective) {
            rt_f_write_nan(dst, spec)
            return
        }
        rt_f_write_inf(dst, spec, class_a == 2 ? sign_a : sign_b_effective)
        return
    }

    if (class_a == 1 && class_b == 1) {
        rt_f_write_zero(dst, spec, sign_a & sign_b_effective)
        return
    }

    if (class_a == 1) {
        rt_copy(dst, b, bits / 8)
        if (sign_b_effective != sign_b) {
            dst[bits / 8 - 1] = dst[bits / 8 - 1] ^ 0x80
        }
        return
    }

    if (class_b == 1) {
        rt_copy(dst, a, bits / 8)
        return
    }

    local base : i64 = exp_a > exp_b ? exp_a : exp_b
    local sticky : u32 = 0

    rt_shl(op_a, sig_a, width, 3)
    rt_shl(op_b, sig_b, width, 3)

    local align_a : u64 = static_cast<u64>(base - exp_a)
    local align_b : u64 = static_cast<u64>(base - exp_b)

    if (align_a != 0) {
        sticky = sticky | rt_shr_sticky(op_a, width, op_a, width, align_a)
    }

    if (align_b != 0) {
        sticky = sticky | rt_shr_sticky(op_b, width, op_b, width, align_b)
    }

    if (sign_a == sign_b_effective) {
        rt_add(x, op_a, op_b, width)
        rt_f_finalize(dst, spec, x, width, base, sticky, 0, sign_a, scratch)
        return
    }

    local tail : i32 = sticky != 0 ? -1 : 0
    local order : i32 = rt_cmp(op_a, op_b, width)

    if (order == 0) {
        rt_f_write_zero(dst, spec, 0)
    } else if (order > 0) {
        rt_sub(x, op_a, op_b, width)
        rt_f_finalize(dst, spec, x, width, base, 0, tail, sign_a, scratch)
    } else {
        rt_sub(x, op_b, op_a, width)
        rt_f_finalize(dst, spec, x, width, base, 0, tail, sign_b_effective, scratch)
    }
}

// Float multiply
global rt_f_mul(dst : u8*, a : u8*, b : u8*, spec : u64) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local width : u32 = (precision + 3 + 1 + 7) / 8

    local sig_a : u8[width]
    local sig_b : u8[width]
    local product : u8[2 * width]
    local x : u8[width]
    local scratch : u8[width]

    local sign_a : u32 = 0
    local sign_b : u32 = 0
    local exp_a : i64 = 0
    local exp_b : i64 = 0

    local class_a : u32 = rt_f_decode(a, spec, &sign_a, &exp_a, sig_a, width)
    local class_b : u32 = rt_f_decode(b, spec, &sign_b, &exp_b, sig_b, width)
    local sign : u32 = sign_a ^ sign_b

    if (class_a == 3 || class_b == 3) {
        rt_f_write_nan(dst, spec)
        return
    }

    if (class_a == 2 || class_b == 2) {
        if (class_a == 1 || class_b == 1) {
            rt_f_write_nan(dst, spec)
            return
        }
        rt_f_write_inf(dst, spec, sign)
        return
    }

    if (class_a == 1 || class_b == 1) {
        rt_f_write_zero(dst, spec, sign)
        return
    }

    rt_mul_full(product, sig_a, sig_b, width)

    local top : u32 = rt_bit_len(product, 2 * width)
    local target : u32 = precision + 3
    local base : i64 = exp_a + exp_b - 2 * precision + 2 + top - 1

    local sticky : u32 = 0
    rt_zero(x, width)

    if (top > target) {
        sticky = rt_shr_sticky(x, width, product, 2 * width, top - target)
    } else if (top < target) {
        rt_shl(x, product, width, target - top)
    }

    rt_f_finalize(dst, spec, x, width, base, sticky, 0, sign, scratch)
}

// Float divide
global rt_f_div(dst : u8*, a : u8*, b : u8*, spec : u64) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local width : u32 = (precision + 3 + 1 + 7) / 8

    local sig_a : u8[width]
    local sig_b : u8[width]
    local x : u8[width]
    local scratch : u8[width]

    local sign_a : u32 = 0
    local sign_b : u32 = 0
    local exp_a : i64 = 0
    local exp_b : i64 = 0

    local class_a : u32 = rt_f_decode(a, spec, &sign_a, &exp_a, sig_a, width)
    local class_b : u32 = rt_f_decode(b, spec, &sign_b, &exp_b, sig_b, width)
    local sign : u32 = sign_a ^ sign_b

    if (class_a == 3 || class_b == 3) {
        rt_f_write_nan(dst, spec)
        return
    }

    if (class_a == 2 && class_b == 2) {
        rt_f_write_nan(dst, spec)
        return
    }

    if (class_a == 2) {
        rt_f_write_inf(dst, spec, sign)
        return
    }

    if (class_b == 2) {
        rt_f_write_zero(dst, spec, sign)
        return
    }

    if (class_b == 1) {
        if (class_a == 1) {
            rt_f_write_nan(dst, spec)
        } else {
            rt_f_write_inf(dst, spec, sign)
        }
        return
    }

    if (class_a == 1) {
        rt_f_write_zero(dst, spec, sign)
        return
    }

    local target : u32 = precision + 3
    local dividend_bits : u32 = precision + target
    local dividend_bytes : u32 = (dividend_bits + 7) / 8

    local dividend : u8[dividend_bytes]
    local quotient : u8[dividend_bytes]
    local remainder : u8[width + 1]

    rt_zero(dividend, dividend_bytes)
    rt_copy(dividend, sig_a, width)
    rt_shl(dividend, dividend, dividend_bytes, target)

    rt_divmod(quotient, remainder, dividend, dividend_bits, sig_b, width)

    local top : u32 = rt_bit_len(quotient, dividend_bytes)
    local sticky : u32 = rt_is_zero(remainder, width + 1) == 0 ? 1 : 0

    rt_zero(x, width)

    if (top > target) {
        sticky = sticky | rt_shr_sticky(x, width, quotient, dividend_bytes, top - target)
    } else {
        rt_copy(x, quotient, width)
    }

    local base : i64 = exp_a - exp_b + top - precision - 3 - 1

    if (top < target) {
        rt_shl(scratch, x, width, target - top)
        rt_copy(x, scratch, width)
        base = base - (target - top)
    }

    rt_f_finalize(dst, spec, x, width, base, sticky, 0, sign, scratch)
}

// Float convert
global rt_f_convert(dst : u8*, src : u8*, dst_spec : u64, src_spec : u64) void {
    local bits_dst : u32 = static_cast<u32>(dst_spec & 0xFFFFF)
    local exp_bits_dst : u32 = rt_make_fmt_exponent_bits(dst_spec)
    local precision_dst : u32 = bits_dst - exp_bits_dst
    local bits_src : u32 = static_cast<u32>(src_spec & 0xFFFFF)
    local exp_bits_src : u32 = rt_make_fmt_exponent_bits(src_spec)
    local precision_src : u32 = bits_src - exp_bits_src

    local width_src : u32 = (precision_src + 3 + 1 + 7) / 8
    local width_dst : u32 = (precision_dst + 3 + 1 + 7) / 8
    local width : u32 = width_src > width_dst ? width_src : width_dst

    local significand : u8[width_src]
    local x : u8[width]
    local scratch : u8[width]

    local sign : u32 = 0
    local exponent : i64 = 0

    local class_src : u32 = rt_f_decode(src, src_spec, &sign, &exponent, significand, width_src)

    if (class_src == 3) {
        rt_f_write_nan(dst, dst_spec)
        return
    }

    if (class_src == 2) {
        rt_f_write_inf(dst, dst_spec, sign)
        return
    }

    if (class_src == 1) {
        rt_f_write_zero(dst, dst_spec, sign)
        return
    }

    rt_zero(x, width)
    rt_copy(x, significand, width_src)
    rt_shl(x, x, width, 3)

    local base : i64 = exponent
    local sticky : u32 = 0

    local source_top : u32 = precision_src + 3
    local target : u32 = precision_dst + 3

    if (source_top > target) {
        local shift : u32 = source_top - target
        sticky = rt_shr_sticky(scratch, width, x, width, shift)
        rt_copy(x, scratch, width)
    } else if (source_top < target) {
        local shift : u32 = target - source_top
        rt_shl(scratch, x, width, shift)
        rt_copy(x, scratch, width)
    }

    rt_f_finalize(dst, dst_spec, x, width, base, sticky, 0, sign, scratch)
}

// Float from int
global rt_f_from_int(dst : u8*, src : u8*, src_bytes : u32, src_signed : u32, spec : u64) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local width : u32 = (precision + 3 + 1 + 7) / 8

    local magnitude : u8[src_bytes]
    local x : u8[width]
    local scratch : u8[width]

    local sign : u32 = 0

    if (src_signed != 0 && rt_is_negative(src, src_bytes) != 0) {
        rt_neg(magnitude, src, src_bytes)
        sign = 1
    } else {
        rt_copy(magnitude, src, src_bytes)
    }

    if (rt_is_zero(magnitude, src_bytes) != 0) {
        rt_f_write_zero(dst, spec, sign)
        return
    }

    local length : u32 = rt_bit_len(magnitude, src_bytes)
    local target : u32 = precision + 3
    local sticky : u32 = 0

    rt_zero(x, width)

    if (length <= target) {
        local copy_bytes : u32 = src_bytes < width ? src_bytes : width
        rt_copy(x, magnitude, copy_bytes)
        rt_shl(x, x, width, target - length)
    } else {
        sticky = rt_shr_sticky(x, width, magnitude, src_bytes, length - target)
    }

    rt_f_finalize(dst, spec, x, width, length - 1, sticky, 0, sign, scratch)
}

// Float to int
global rt_f_to_int(dst : u8*, dst_bytes : u32, src : u8*, spec : u64) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local width : u32 = (precision + 3 + 1 + 7) / 8

    local significand : u8[width]

    local sign : u32 = 0
    local exponent : i64 = 0

    local class_src : u32 = rt_f_decode(src, spec, &sign, &exponent, significand, width)

    rt_zero(dst, dst_bytes)

    if (class_src != 0) {
        return
    }

    local shift : i64 = exponent - (precision - 1)
    rt_scaled_magnitude(dst, dst_bytes, significand, width, shift)

    if (sign != 0) {
        rt_neg(dst, dst, dst_bytes)
    }
}

// Magnitude of scaled value
global rt_scaled_magnitude(dst : u8*, dst_bytes : u32, sig : u8*, sig_bytes : u32, shift : i64) void {
    rt_zero(dst, dst_bytes)

    if (shift >= 0) {
        if (shift >= dst_bytes * 8) {
            return
        }
        local copy_bytes : u32 = sig_bytes < dst_bytes ? sig_bytes : dst_bytes
        rt_copy(dst, sig, copy_bytes)
        rt_shl(dst, dst, dst_bytes, static_cast<u32>(shift))
        return
    }

    local amount : u64 = static_cast<u64>(-shift)
    if (amount >= sig_bytes * 8) {
        return
    }

    rt_shr_sticky(dst, dst_bytes, sig, sig_bytes, amount)
}

// Float from fixed
global rt_f_from_fixed(dst : u8*, src : u8*, src_bytes : u32, scale : u32, spec : u64) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local width : u32 = (precision + 3 + 1 + 7) / 8

    local magnitude : u8[src_bytes]
    local x : u8[width]
    local scratch : u8[width]

    local sign : u32 = 0

    if (rt_is_negative(src, src_bytes) != 0) {
        rt_neg(magnitude, src, src_bytes)
        sign = 1
    } else {
        rt_copy(magnitude, src, src_bytes)
    }

    if (rt_is_zero(magnitude, src_bytes) != 0) {
        rt_f_write_zero(dst, spec, sign)
        return
    }

    local length : u32 = rt_bit_len(magnitude, src_bytes)
    local target : u32 = precision + 3
    local sticky : u32 = 0

    rt_zero(x, width)

    if (length <= target) {
        local copy_bytes : u32 = src_bytes < width ? src_bytes : width
        rt_copy(x, magnitude, copy_bytes)
        rt_shl(x, x, width, target - length)
    } else {
        sticky = rt_shr_sticky(x, width, magnitude, src_bytes, length - target)
    }

    local base : i64 = length - 1 - scale
    rt_f_finalize(dst, spec, x, width, base, sticky, 0, sign, scratch)
}

// Float to fixed
global rt_f_to_fixed(dst : u8*, dst_bytes : u32, scale : u32, src : u8*, spec : u64) void {
    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local exp_bits : u32 = rt_make_fmt_exponent_bits(spec)
    local precision : u32 = bits - exp_bits
    local width : u32 = (precision + 3 + 1 + 7) / 8

    local significand : u8[width]

    local sign : u32 = 0
    local exponent : i64 = 0

    local class_src : u32 = rt_f_decode(src, spec, &sign, &exponent, significand, width)

    rt_zero(dst, dst_bytes)

    if (class_src != 0) {
        return
    }

    local shift : i64 = exponent - (precision - 1) + scale
    rt_scaled_magnitude(dst, dst_bytes, significand, width, shift)

    if (sign != 0) {
        rt_neg(dst, dst, dst_bytes)
    }
}

// ============================================================================
// Fixed point
// ============================================================================

global __emux_q_rescale(dst : u8*, src : u8*, packed : u64, shift : i32) void {
    local dst_bytes : u32 = static_cast<u32>(packed & 0xFFFF)
    local src_bytes : u32 = static_cast<u32>((packed >> 16) & 0xFFFF)
    local src_signed : u32 = static_cast<u32>((packed >> 32) & 1)

    local negative : i32 = (src_signed != 0 && rt_is_negative(src, src_bytes) != 0) ? 1 : 0
    local extra : u32 = shift > 0 ? static_cast<u32>((shift + 7) / 8 + 1) : 0
    local work_bytes : u32 = src_bytes + extra

    local work : u8[work_bytes]
    rt_zero(work, work_bytes)

    if (negative != 0) {
        rt_neg(work, src, src_bytes)
    } else {
        rt_copy(work, src, src_bytes)
    }

    if (shift > 0) {
        rt_shl(work, work, work_bytes, shift)
    } else if (shift < 0) {
        local amount : u64 = static_cast<u64>(-shift)
        if (amount >= work_bytes * 8) {
            rt_zero(work, work_bytes)
        } else {
            rt_shr_sticky(work, work_bytes, work, work_bytes, amount)
        }
    }

    rt_zero(dst, dst_bytes)
    local copy_bytes : u32 = work_bytes < dst_bytes ? work_bytes : dst_bytes
    rt_copy(dst, work, copy_bytes)

    if (negative != 0 && rt_is_zero(dst, dst_bytes) == 0) {
        rt_neg(dst, dst, dst_bytes)
    }
}

global __emux_q_mul(dst : u8*, a : u8*, b : u8*, packed : u64) void {
    local bytes : u32 = static_cast<u32>(packed & 0xFFFF)
    local scale : u32 = static_cast<u32>((packed >> 32) & 0xFFFF)

    local sign_a : i32 = rt_is_negative(a, bytes) != 0 ? 1 : 0
    local sign_b : i32 = rt_is_negative(b, bytes) != 0 ? 1 : 0

    local mag_a : u8[bytes]
    local mag_b : u8[bytes]

    if (sign_a != 0) rt_neg(mag_a, a, bytes); else rt_copy(mag_a, a, bytes)
    if (sign_b != 0) rt_neg(mag_b, b, bytes); else rt_copy(mag_b, b, bytes)

    local product : u8[2 * bytes]
    rt_mul_full(product, mag_a, mag_b, bytes)

    local result : u8[bytes]
    rt_zero(result, bytes)
    rt_shr_sticky(result, bytes, product, 2 * bytes, scale)

    if ((sign_a ^ sign_b) != 0 && rt_is_zero(result, bytes) == 0) {
        rt_neg(result, result, bytes)
    }

    rt_copy(dst, result, bytes)
}

global __emux_q_div(dst : u8*, a : u8*, b : u8*, packed : u64) void {
    local bytes : u32 = static_cast<u32>(packed & 0xFFFF)
    local scale : u32 = static_cast<u32>((packed >> 32) & 0xFFFF)

    rt_zero(dst, bytes)

    if (rt_is_zero(b, bytes) != 0) {
        trap
    }

    local sign_a : i32 = rt_is_negative(a, bytes) != 0 ? 1 : 0
    local sign_b : i32 = rt_is_negative(b, bytes) != 0 ? 1 : 0

    local mag_a : u8[bytes]
    local mag_b : u8[bytes]

    if (sign_a != 0) rt_neg(mag_a, a, bytes); else rt_copy(mag_a, a, bytes)
    if (sign_b != 0) rt_neg(mag_b, b, bytes); else rt_copy(mag_b, b, bytes)

    local numerator_bytes : u32 = bytes + (scale + 7) / 8 + 1

    local numerator : u8[numerator_bytes]
    rt_zero(numerator, numerator_bytes)
    rt_copy(numerator, mag_a, bytes)
    rt_shl(numerator, numerator, numerator_bytes, scale)

    local quotient : u8[numerator_bytes]
    local remainder : u8[bytes + 1]

    rt_zero(quotient, numerator_bytes)

    local bits : u32 = rt_bit_len(numerator, numerator_bytes)
    if (bits == 0) {
        return
    }

    rt_divmod(quotient, remainder, numerator, bits, mag_b, bytes)

    local result : u8[bytes]
    rt_zero(result, bytes)
    local copy_q : u32 = bytes < numerator_bytes ? bytes : numerator_bytes
    rt_copy(result, quotient, copy_q)

    if ((sign_a ^ sign_b) != 0 && rt_is_zero(result, bytes) == 0) {
        rt_neg(result, result, bytes)
    }

    rt_copy(dst, result, bytes)
}

// ============================================================================
// Float entry points (called by NASM)
// ============================================================================

global __emux_f_add(dst : u8*, a : u8*, b : u8*, spec : u64) void {
    rt_f_addsub(dst, a, b, spec, 0)
}

global __emux_f_sub(dst : u8*, a : u8*, b : u8*, spec : u64) void {
    rt_f_addsub(dst, a, b, spec, 1)
}

global __emux_f_mul(dst : u8*, a : u8*, b : u8*, spec : u64) void {
    rt_f_mul(dst, a, b, spec)
}

global __emux_f_div(dst : u8*, a : u8*, b : u8*, spec : u64) void {
    rt_f_div(dst, a, b, spec)
}

// Negacao de float: e so inverter o bit de sinal, o resto do padrao (incluindo
// NaN e infinitos) fica intacto. Em fN o sinal e o bit N-1, que nem sempre e o
// bit 7 do ultimo byte (f12, f20, ...).
global __emux_f_neg(dst : u8*, a : u8*, spec : u64) void {
    local bytes : u32 = rt_make_fmt_bytes(spec)
    if (bytes == 0) {
        return
    }

    rt_copy(dst, a, bytes)

    local bits : u32 = static_cast<u32>(spec & 0xFFFFF)
    local top : u32 = bytes - 1
    local sign_bit : u32 = 1 << ((bits - 1) & 7)
    dst[top] = static_cast<u8>(static_cast<u32>(dst[top]) ^ sign_bit)
}

global __emux_f_from_int(dst : u8*, src : u8*, packed : u64, spec : u64) void {
    rt_f_from_int(dst, src, static_cast<u32>(packed & 0xFFFF), static_cast<u32>((packed >> 16) & 1), spec)
}

global __emux_f_to_int(dst : u8*, dst_bytes : u32, src : u8*, spec : u64) void {
    rt_f_to_int(dst, dst_bytes, src, spec)
}

global __emux_f_convert(dst : u8*, src : u8*, dst_spec : u64, src_spec : u64) void {
    rt_f_convert(dst, src, dst_spec, src_spec)
}

global __emux_f_from_fixed(dst : u8*, src : u8*, packed : u64, spec : u64) void {
    rt_f_from_fixed(dst, src, static_cast<u32>(packed & 0xFFFF), static_cast<u32>((packed >> 16) & 0xFFFF), spec)
}

global __emux_f_to_fixed(dst : u8*, src : u8*, packed : u64, spec : u64) void {
    rt_f_to_fixed(dst, static_cast<u32>(packed & 0xFFFF), static_cast<u32>((packed >> 16) & 0xFFFF), src, spec)
}

// Comparacao IEEE 754 com a mesma convencao dos helpers nativos:
// devolve -1/0/+1, ou 127 quando algum operando e NaN.
global __emux_f_cmp(a : u8*, b : u8*, spec : u64) i32 {
    return rt_f_cmp(a, b, spec)
}
