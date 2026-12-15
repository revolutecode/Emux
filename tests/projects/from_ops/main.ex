// case: from_ops_addsx
// 'from' com operador addsx: adiciona sufixo ao nome do destino.
[Main]

global foo() i32 {
    return 42
}

from foo addsx _bar

global Start() i32 {
    return foo_bar()
}
