#include "io.ex"
#include "math.ex"

[Main]

import std
import windows

global print(text : b(auto)) i32
{
  return windows::console_out(text, bytesof(text))
}

/* bytesof que recebe expressões de tipo retorna 8 invés do tamanho final decidido
global println(text : b(auto)) i32
{
  local size : usize = bytesof(text)
  windows::console_out(text, static_cast<u32>(size))
  return windows::console_out(std::Newline, 2)
}
*/

global println(text : b(auto), size : u32) i32
{
  windows::console_out(text, size)
  return windows::console_out(std::Newline, 2)
}

global Start() u8 {
  local text : B74

  local i : usize
  for (i = 0; i < bytesof(text); i++)
  {
    text[i] = *"1" + i
  }
  println(text, 74)

  local f : ^(B74, u32) i32 = &println
  f(text, 74)

  return 0
}