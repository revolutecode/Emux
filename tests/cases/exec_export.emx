// case: export_symbol (exit 3)
[Case_export_symbol]

[[export("emux_entry_point")]]
global Start() i32 {
    return 3
}


[Main]
import Case_export_symbol

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_export_symbol::Start()) & 255)) % 251
    return acc
}
