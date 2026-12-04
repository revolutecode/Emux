// case: logical_bitwise (exit 117)
[Case_logical_bitwise]

global Start() i32 {
    local a : i32 = 6
    local b : i32 = 3

    // '&' e '|' continuam bit-a-bit: 6 & 3 = 2, 4 | 1 = 5
    local mask : i32 = a & b
    local join : i32 = 4 | 1

    // misturados com logicos: (mask != 0) && (join > 4) = 1
    local ok : i32 = mask != 0 && join > 4

    // '||' com um bitwise: (mask == 0) || (join == 5) = 1
    local either : i32 = mask == 0 || join == 5

    // 2 + 5 + 100 + 10 (os codigos de saida so observam o byte baixo)
    return mask + join + ok * 100 + either * 10
}


// case: logical_loops (exit 26)
[Case_logical_loops]

global Start() i32 {
    local i : i32 = 0
    local n : i32 = 0
    local guard : i32 = 1

    // O curto-circuito tambem serve de guarda do loop: quando guard passa a 0
    // o lado direito nao e mais avaliado e o ciclo para.
    while (guard != 0 && i < 10) {
        i = i + 1

        if (i == 4) {
            guard = 0
        }

        n = n + i
    }

    local j : i32 = 0
    local total : i32 = 0

    for (j = 0; j < 8; j = j + 1) {
        if (j % 2 != 0 || j == 8) {
            total = total + j
        }
    }

    // n = 1+2+3+4 = 10, total = 1+3+5+7 = 16
    return n + total
}


// case: logical_shortcircuit (exit 12)
[Case_logical_shortcircuit]

global calls : i32 = 0

global Touch() i32 {
    calls = calls + 1
    return 1
}

global Start() i32 {
    local zero : i32 = 0
    local one : i32 = 1

    // '&&' com esquerdo falso: o direito nao corre e o ramo nao e tomado.
    if (zero != 0 && Touch() != 0) {
        calls = calls + 100
    }

    // '||' com esquerdo verdadeiro: o direito nao corre. Aqui o ramo E tomado,
    // porque a condicao e mesmo verdadeira — por isso marca com +10.
    if (one != 0 || Touch() != 0) {
        calls = calls + 10
    }

    // Nenhum dos dois lados decide: Touch corre nas duas vezes.
    if (one != 0 && Touch() != 0) {
    }

    if (zero != 0 || Touch() != 0) {
    }

    // Em contexto de valor tambem se curto-circuita: Touch nao corre e os
    // resultados sao os esperados (a = 0, b = 1).
    local a : i32 = zero != 0 && Touch() != 0
    local b : i32 = one != 0 || Touch() != 0

    if (a == 0 && b == 1) {
    } else {
        calls = calls + 1000
    }

    return calls
}


// case: logical_values (exit 5)
[Case_logical_values]

global Start() i32 {
    local a : i32 = 1
    local b : i32 = 0
    local c : i32 = 2

    local x : i32 = a != 0 && c > 1
    local y : i32 = b != 0 || c > 5
    local z : i32 = a != 0 && (b != 0 || c > 1)
    local w : i32 = b != 0 || a == 0 && c == 2

    // x=1, y=0, z=1, w=0  =>  1 + 0 + 4 + 0
    return x + y * 2 + z * 4 + w * 8
}


[Main]
import Case_logical_bitwise
import Case_logical_loops
import Case_logical_shortcircuit
import Case_logical_values

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_logical_bitwise::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_logical_loops::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_logical_shortcircuit::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_logical_values::Start()) & 255)) % 251
    return acc
}
