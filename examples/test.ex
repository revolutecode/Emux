#include "io.ex"

[Main]

import std

global Start() u8 {
  local x : u8 = 0
  local y : u8 = 0

  std::println_int(x)
  std::println_int(y)

  x = 42
  y = 42
  return x*42 - y*42
}