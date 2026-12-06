[Case_exir_opt]

global side_acc : i32 = 0

global bump_side(v : i32) i32 {
    side_acc = side_acc + v
    return side_acc
}

[[always_inline]]
global fast_add(a : i32, b : i32) i32 {
    return a + b
}

[[noinline]]
global keep_call(a : i32, b : i32) i32 {
    return a * b + 1
}

[[always_inline]]
global clamp_pos(v : i32) i32 {
    if (v > 0) {
        return v
    } else {
        return 0
    }
}

[Main]
import Case_exir_opt

global Start() i32 {
    local x : i32 = 10
    local dead_var : i32 = 999
    [[frame]] local pinned : i32 = 5
    [[volatile]] local vol : i32 = 2

    if (0) {
        x = 777
    }
    while (0) {
        x = 888
    }

    // Efeito secundario deve ser preservado mesmo com retorno descartado
    Case_exir_opt::bump_side(3)

    local a : i32 = Case_exir_opt::fast_add(x, 4)
    local b : i32 = Case_exir_opt::keep_call(2, 3)
    local c : i32 = Case_exir_opt::clamp_pos(3)

    if (1) {
        return a + b + c + pinned + vol + Case_exir_opt::side_acc
    } else {
        return 0
    }
}
