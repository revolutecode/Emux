// case: break_continue_mixed (exit 19)
[Case_break_continue_mixed]

global i : i32
global sum : i32

global Start() i32 {
    sum = 0
    for (i = 0; i < 20; i = i + 1) {
        if (i % 3 == 0) {
            continue
        }
        if (i > 7) {
            break
        }
        sum = sum + i
    }
    return sum
}


// case: break_dead_code (exit 3)
[Case_break_dead_code]

global i : i32

// Depois de um 'break' ou de um 'continue' o bloco basico fica fechado. O codigo
// que se seguir nao pode cair antes do salto: as duas somas de penalizacao abaixo
// tem de ser mortas, senao o resultado deixa de ser 3.
global Start() i32 {
    local penalty : i32 = 0

    i = 0
    while (i < 10) {
        i = i + 1
        if (i == 3) {
            continue
            penalty = penalty + 1000
        }
        if (i == 5) {
            break
            penalty = penalty + 2000
        }
        penalty = penalty + 1
    }

    return penalty
}


// case: break_for (exit 3)
[Case_break_for]

global i : i32
global sum : i32

global Start() i32 {
    sum = 0
    for (i = 0; i < 10; i = i + 1) {
        if (i == 3) {
            break
        }
        sum = sum + i
    }
    if (i != 3) {
        sum = sum + 100
    }
    return sum
}


// case: break_while (exit 10)
[Case_break_while]

global i : i32
global sum : i32

global Start() i32 {
    i = 1
    sum = 0
    while (i <= 100) {
        if (i > 4) {
            break
        }
        sum = sum + i
        i = i + 1
    }
    return sum
}


// case: continue_for (exit 20)
[Case_continue_for]

global i : i32
global sum : i32

global Start() i32 {
    sum = 0
    for (i = 0; i < 10; i = i + 1) {
        if (i % 2 == 1) {
            continue
        }
        sum = sum + i
    }
    return sum
}


// case: continue_while (exit 16)
[Case_continue_while]

global i : i32
global sum : i32

global Start() i32 {
    i = 0
    sum = 0
    while (i < 8) {
        i = i + 1
        if (i % 2 == 0) {
            continue
        }
        sum = sum + i
    }
    if (i != 8) {
        sum = sum + 100
    }
    return sum
}


// case: nested_break (exit 36)
[Case_nested_break]

global i : i32
global j : i32
global total : i32

// O 'break' interior so encerra o loop mais interior: o exterior continua.
global Start() i32 {
    total = 0
    for (i = 0; i < 3; i = i + 1) {
        for (j = 0; j < 5; j = j + 1) {
            if (j == 2) {
                break
            }
            total = total + 1
        }
        if (j != 2) {
            total = total + 1000
        }
        total = total + 10
    }
    return total
}


// case: nested_continue (exit 6)
[Case_nested_continue]

global i : i32
global j : i32
global total : i32

// O 'continue' do 'for' interior nao e o do 'while' exterior: este ultimo
// corre o corpo inteiro de cada iteracao.
global Start() i32 {
    total = 0
    i = 0
    while (i < 2) {
        for (j = 0; j < 4; j = j + 1) {
            if (j == 1) {
                continue
            }
            total = total + 1
        }
        i = i + 1
    }
    return total
}


// case: for_loop (exit 20)
[Case_for_loop]

global i : i32
global sum : i32

global Start() i32 {
    sum = 0
    for (i = 0; i < 10; i = i + 1) {
        if (i % 2 == 0) {
            sum = sum + i
        }
    }
    return sum
}


// case: while_loop (exit 15)
[Case_while_loop]

global i : i32
global sum : i32

global Start() i32 {
    i = 1
    sum = 0
    while (i <= 5) {
        sum = sum + i
        i = i + 1
    }
    return sum
}


// case: infinite_for_break (exit 5)
[Case_infinite_for_break]

global i : i32

// 'for (;;)' nao tem teste nem passo: sai apenas pelo 'break'.
global Start() i32 {
    i = 0
    for (;;) {
        i = i + 1
        if (i == 5) {
            break
        }
    }
    return i
}


[Main]
import Case_break_continue_mixed
import Case_break_dead_code
import Case_break_for
import Case_break_while
import Case_continue_for
import Case_continue_while
import Case_for_loop
import Case_infinite_for_break
import Case_nested_break
import Case_nested_continue
import Case_while_loop

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_break_continue_mixed::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_break_dead_code::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_break_for::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_break_while::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_continue_for::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_continue_while::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_nested_break::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_nested_continue::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_for_loop::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_while_loop::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_infinite_for_break::Start()) & 255)) % 251
    return acc
}
