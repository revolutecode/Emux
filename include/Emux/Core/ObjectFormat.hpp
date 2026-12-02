#pragma once

namespace Emux
{

// Formato do objeto relocavel produzido pelos generators. O linker gcc consome
// COFF (win64/win32); o libtcc so le ELF, mesmo quando o alvo final e PE.
enum class ObjectFormat
{
    Coff,
    Elf
};

} // namespace Emux
