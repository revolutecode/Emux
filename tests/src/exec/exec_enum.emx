// case: enum_anon (exit 2)
[Case_enum_anon]

enum {
  Ok,
  Warn = 5,
  Fail
}

enum Msg : B16 {
  Hello = "hi",
  Bye = "adeus"
}

global Start() u8 {
  return Fail - Warn + Msg::Hello[0] - 103
}


// case: enum_basic (exit 41)
[Case_enum_basic]

enum Color : u8 {
  Red,
  Green,
  Blue
}

global Value(color : Color) u8 {
  return static_cast<u8>(color)
}

global Start() u8 {
  return Value(Color::Blue) * 20 + static_cast<u8>(Color::Green)
}


// case: enum_step (exit 2)
[Case_enum_step]

[[step(2)]]
enum Even : u8 {
  Two,
  Four,
  Six
}

[[step(-1)]]
enum Down : i8 {
  High = 3,
  Mid,
  Low
}

[[step(off)]]
enum Flags : u8 {
  None = 0,
  Read = 1,
  Write = 4
}

enum Mixed : u16 {
  A = 10,
  B,
  C = A + 5,
  D = 1 << 3
}

global Start() u8 {
  return static_cast<u8>(Even::Six) +
         static_cast<u8>(Down::Low) +
         static_cast<u8>(Flags::Write) +
         static_cast<u8>(Mixed::D) -
         static_cast<u8>(Mixed::C)
}


// case: enum_unrestrict (exit 8)
[Case_enum_unrestrict]

[[restrict(off)]]
enum Level : u8 {
  Low = 7,
  High
}

global Use(value : u8) u8 {
  return value
}

global Start() u8 {
  return Use(Level::High)
}


[Main]
import Case_enum_anon
import Case_enum_basic
import Case_enum_step
import Case_enum_unrestrict

global Start() i32 {
    local acc : i32 = 0
    acc = (acc * 131 + (static_cast<i32>(Case_enum_anon::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_enum_basic::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_enum_step::Start()) & 255)) % 251
    acc = (acc * 131 + (static_cast<i32>(Case_enum_unrestrict::Start()) & 255)) % 251
    return acc
}
