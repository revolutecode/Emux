// case: if_else (exit 10)
[Case_if_else]

global a : i32
global r : i32

global Start() i32 {
    a = 5
    r = 0
    if (a > 3) {
        r = 10
    } else {
        r = 20
    }
    return r
}


// case: if_elseif (exit 2)
[Case_if_elseif]

global n : i32
global r : i32

global Start() i32 {
    n = 15
    r = 0
    if (n < 10) {
        r = 1
    } else if (n < 20) {
        r = 2
    } else {
        r = 3
    }
    return r
}


// case: elif_chain (exit 4)
[Case_elif_chain]

// O 'elif' tem de decidir sobre o contexto que o contem, nao sobre o IsActive
// atual: depois de um '#if' falso, o ramo alternativo ainda pode ser escolhido.
#if 0
global Start() i32 {
    return 1
}
#elif 0
global Start() i32 {
    return 2
}
#elif 1
global Start() i32 {
    return 4
}
#else
global Start() i32 {
    return 3
}
#endif


[Main]
import Case_elif_chain
import Case_if_else
import Case_if_elseif

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_if_else::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_if_elseif::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_elif_chain::Start()) & 255)) % 251
    return acc
}
