// case: vla (exit 65)
// Testa Variable-Length Arrays (VLAs): local buf : T[n] e T[expr],
// escrita/leitura indexada, passagem como ponteiro e chamadas apos alloca.

[Main]

global SumPtr(p : i32*, count : i32) i32 {
    local i : i32 = 0
    local acc : i32 = 0
    while (i < count) {
        acc += p[i]
        i = i + 1
    }
    return acc
}

global FillAndSum(n : i32) i32 {
    local arr : i32[n]
    local extra : u8[n + 2]
    local i : i32 = 0
    while (i < n) {
        arr[i] = i + 1
        i = i + 1
    }
    extra[n] = 10
    extra[n + 1] = 4
    // Para n = 5: SumPtr = 1+2+3+4+5 = 15; extra[5] + extra[6] = 14 -> 29
    return SumPtr(arr, n) + extra[n] + extra[n + 1]
}

global Start() i32 {
    local a : i32 = FillAndSum(5)
    local b : i32 = FillAndSum(6)
    // a = 15 + 14 = 29; b = 21 + 14 = 35; 29 + 35 + 1 = 65
    return a + b + 1
}
