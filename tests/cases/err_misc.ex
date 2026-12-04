// case: macro_fn_recursion
[Case_macro_fn_recursion]

// Auto-referencia: o guarda activeMacros tem de terminar a expansao (sem loop
// infinito). O resultado nao expande Case_macro_fn_recursion_F, logo a chamada falha na semantica.
#define Case_macro_fn_recursion_F(x) (Case_macro_fn_recursion_F(x) + 0)

global Start() i32 {
    return Case_macro_fn_recursion_F(1)
}

// case: undefined_function
[Case_undefined_function]

global Start() u8 {
    Missing(0)
    return 0
}

// case: big_literal_error
[Case_big_literal_error]

global Start() i64 {
    return 999999999999999999999999999999
}

// case: bigint_arg_error
[Case_bigint_arg_error]

global Take(u8 value) u8 {
    return value
}

global Start() i32 {
    return Take(0x10000000000000000)
}

// case: wide_param_error
[Case_wide_param_error]
global F(u128 v) i32 {
    return 0
}

global Start() i32 {
    return F(1)
}

// case: wide_return_error
[Case_wide_return_error]
global F() u128 {
    return 1
}

global Start() i32 {
    return 0
}

// case: wide_width_error
[Case_wide_width_error]
global x : u4294967296

global Start() i32 {
    return 0
}

// case: fixed_width_error
[Case_fixed_width_error]
global x : q32.32

global Start() i32 {
    return 0
}

// case: float_param_error
[Case_float_param_error]

[[dllimport("kernel32")]]
global Native(f32 v) i32

global Start() i32 {
    return Native(1)
}

// case: float_return_error
[Case_float_return_error]

[[dllimport("kernel32")]]
global Native() f32

global Start() i32 {
    return 0
}

// case: void_value_error
[Case_void_value_error]

global x : i32

global Noop() void {
}

global Start() i32 {
    x = Noop()
    return 0
}

// case: invalid_type_width
[Case_invalid_type_width]

global x : u4294967296

global Start() i32 {
    x = 1
    return 0
}

// case: duplicate_symbol_error
[Case_duplicate_symbol_error]

global Foo : i32

global Foo() i32 {
    return 1
}

global Start() i32 {
    return 0
}

// case: export_collision_error
[Case_export_collision_error]

[[export("dup")]]
global A() i32 {
    return 1
}

[[export("dup")]]
global B() i32 {
    return 2
}

global Start() i32 {
    return A() + B()
}

// case: using_restrict_error
[Case_using_restrict_error]

using Counter = u32
using Offset = u32

global offset : Offset

global Bump(Counter value) Counter {
    return value
}

global Start() i32 {
    offset = 40
    return Bump(offset)
}

// case: bool_literal_error
[Case_bool_literal_error]

global Take(bool flag) i32 {
    return 0
}

global Start() i32 {
    return Take(2)
}

// case: builtin_redefine_error
[Case_builtin_redefine_error]

using usize = u32

global Start() i32 {
    return 0
}

// case: compound_assign_error
[Case_compound_assign_error]

global values : B5
global p : u8*

global Start() i32 {
    values = "ABCD"
    p = values
    p *= 2
    return 0
}

// case: pointer_add_error
[Case_pointer_add_error]

global values : B5
global p : u8*

global Start() i32 {
    values = "ABCD"
    p = values
    p = p + p
    return 0
}

// case: increment_const_error
[Case_increment_const_error]

[[const]] global x : i32 = 1

global Start() i32 {
    x++
    return x
}

// case: decimal_int_error
[Case_decimal_int_error]
global x : i32

global Start() i32 {
    x = 1.5
    return x
}

// case: const_reassign_error
[Case_const_reassign_error]

[[const]] global x : i32 = 1

global Start() i32 {
    x = 2
    return x
}

// case: const_fit_error
[Case_const_fit_error]

[[const]] global small : u8 = 300

global Start() i32 {
    return 0
}

// case: global_init_pointer_error
[Case_global_init_pointer_error]

global p : u8* = 5

global Start() i32 {
    return 0
}

// case: section_attr_const_error
// [[const] Main] propaga imutabilidade as globais: atribuir a x e erro.
[[const] Case_section_attr_const_error]

global x : i32 = 5

global Start() i32 {
    x = 9
    return x
}

// case: local_noframe_error
[Case_local_noframe_error]

[[noframe]] global Add(i32 a, i32 b) i32 {
    local r : i32 = a + b
    return r
}

global Start() i32 {
    return Add(2, 3)
}

// case: frame_on_var_error
[Case_frame_on_var_error]

[[frame]] global g : i32 = 1

global Start() i32 {
    return g
}

// case: noframe_on_local_error
[Case_noframe_on_local_error]

global Start() i32 {
    [[noframe]] local r : i32 = 5
    return r
}

// case: local_buffer_bounds_error
[Case_local_buffer_bounds_error]

global Start() i32 {
    local buf : B4 = "abc"
    return buf[7]
}

// case: local_const_buffer_write_error
[Case_local_const_buffer_write_error]

global Start() i32 {
    [[const]] local msg : B4 = "ab"
    msg[0] = 67
    return msg[0]
}

// case: frame_noframe_conflict_error
[Case_frame_noframe_conflict_error]

[[frame]] [[noframe]] global Stable(i32 a) i32 {
    return a
}

global Start() i32 {
    return Stable(1)
}

// case: local_export_error
[Case_local_export_error]

global Start() i32 {
    [[export("leve")]] local r : i32 = 5
    return r
}

// case: logical_bad_operand_error
[Case_logical_bad_operand_error]

[[const]] global text : B13 = "Hello, World"

global Start() i32 {
    // Um bloco nao e um condicional: o tamanho e estatico e o endereco nunca
    // e zero, por isso '&&' entre um bloco e um inteiro nao tem significado.
    if (text && 1) {
        return 1
    }

    return 0
}

// case: break_outside_loop_error
[Case_break_outside_loop_error]

global i : i32

global Start() i32 {
    i = 0
    break
    return i
}

// case: continue_outside_loop_error
[Case_continue_outside_loop_error]

global i : i32

global Start() i32 {
    for (i = 0; i < 4; i = i + 1) {
        i = i
    }
    continue
    return i
}

// case: signed_mismatch_error
[Case_signed_mismatch_error]

global Start() i32 {
    local u : u32 = 4294967295
    local s : i32 = 0
    s = u
    return s
}

// case: pointer_from_int_error
[Case_pointer_from_int_error]

global Start() i32 {
    local p : u8*
    p = 5
    return 0
}

// case: negative_unsigned_error
[Case_negative_unsigned_error]

global Start() i32 {
    local u : u32 = -1
    return static_cast<i32>(u)
}

// case: div_zero_error
[Case_div_zero_error]

global Start() i32 {
    return 10 / 0
}

// case: mod_zero_error
[Case_mod_zero_error]

global Start() i32 {
    return 10 % 0
}

// case: frame_limit_error
[Case_frame_limit_error]

global Start() i32 {
    local big : B300000
    return 0
}

// case: import_missing_error
[Case_import_missing_error]

import NoSuchModule

// case: import_cycle_error
[Case_import_cycle_a]

import Case_import_cycle_b

[Case_import_cycle_b]

import Case_import_cycle_a

// case: friend_missing_error
[Case_friend_missing_error]

friend NoSuchFriend

// case: duplicate_export_error
[Case_duplicate_export_error]

global Dup() i32 {
    return 1
}

[Case_duplicate_export_error]

global Dup() i32 {
    return 2
}

// case: multiple_entry_modules_error
[main]

[Main]

global Start() i32 {
    return 0
}
