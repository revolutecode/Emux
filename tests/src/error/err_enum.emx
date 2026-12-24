// case: enum_restrict_error
[Case_enum_restrict_error]

using Counter = u8

enum Case_enum_restrict_error_Color : u8 {
  Red = 3,
  Green
}

global Use(value : Counter) u8 {
  return static_cast<u8>(value)
}

global Start() u8 {
  return Use(Case_enum_restrict_error_Color::Red)
}

// case: enum_duplicate_error
[Case_enum_duplicate_error]

enum Case_enum_duplicate_error_Color : u8 {
  Red,
  Red
}

global Start() u8 {
  return static_cast<u8>(Case_enum_duplicate_error_Color::Red)
}

// case: enum_no_value_error
[Case_enum_no_value_error]

[[step(off)]]
enum Case_enum_no_value_error_Flags : u8 {
  Read = 1,
  Write
}

global Start() u8 {
  return static_cast<u8>(Case_enum_no_value_error_Flags::Read)
}

// case: enum_overflow_error
[Case_enum_overflow_error]

enum Case_enum_overflow_error_Color : u8 {
  Red = 300
}

global Start() u8 {
  return static_cast<u8>(Case_enum_overflow_error_Color::Red)
}

// case: enum_autoinc_error
[Case_enum_autoinc_error]

enum Case_enum_autoinc_error_Color : u8 {
  Red = 255,
  Green
}

global Start() u8 {
  return static_cast<u8>(Case_enum_autoinc_error_Color::Red)
}

// case: enum_buffer_error
[Case_enum_buffer_error]

enum Case_enum_buffer_error_Msg : B16 {
  Hello = 1
}

global Start() u8 {
  return Case_enum_buffer_error_Msg::Hello[0]
}

// case: enum_buffer_fit_error
[Case_enum_buffer_fit_error]

enum Case_enum_buffer_fit_error_Msg : B4 {
  Hello = "troppo longo"
}

global Start() u8 {
  return Case_enum_buffer_fit_error_Msg::Hello[0]
}

// case: enum_type_error
[Case_enum_type_error]

enum Case_enum_type_error_Color : u4294967296 {
  Red
}

global Start() u8 {
  return 0
}

// case: enum_redefine_error
[Case_enum_redefine_error]

using Case_enum_redefine_error_Color = u8

enum Case_enum_redefine_error_Color : u8 {
  Red
}

global Start() u8 {
  return 0
}

// case: enum_step_value_error
[Case_enum_step_value_error]

[[step(two)]]
enum Case_enum_step_value_error_Even : u8 {
  Two,
  Four
}

global Start() u8 {
  return static_cast<u8>(Case_enum_step_value_error_Even::Two)
}

// case: enum_step_type_error
[Case_enum_step_type_error]

[[step(2)]]
enum Case_enum_step_type_error_Refs : u8* {
  First = 0
}

global Start() u8 {
  return 0
}

// case: enum_unsupported_error
[Case_enum_unsupported_error]

enum Case_enum_unsupported_error_Refs : u8* {
  First = 0
}

global Start() u8 {
  return 0
}

[Main]

global Start() i32 {
    return 0
}
