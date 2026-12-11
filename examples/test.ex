#include "io.ex"
#include "math.ex"

[Main]

import std

global Start() u8 {
  local x : i64 = -66
  local y : u64 = static_cast<u64>(std::abs(x))

  std::println_int(x)
  std::println_int(y)

  x = 42
  y = 42
  return static_cast<u8>(x*42 - y*42)
}