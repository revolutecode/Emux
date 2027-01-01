#pragma once

#include "Emux/Core/Abi.hpp"
#include "Emux/Core/Arch.hpp"
#include "Emux/Core/ObjectFormat.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace Emux
{

// Decoracao de simbolos x86 (Win32/PE): cdecl `_name`, stdcall `_name@N` e
// fastcall `@name@N`. Em x86_64 todas as convencoes coincidem com o nome cru.
// Em ELF (qualquer arquitetura) os nomes ficam crus (sem decoracao).
inline std::string MangleSymbolName(
    std::string_view name,
    Abi abi,
    Architecture arch,
    ObjectFormat fmt,
    std::uint32_t stackBytes = 0
)
{
    if (arch == Architecture::X86_64)
    {
        return std::string(name);
    }

    if (fmt == ObjectFormat::Elf)
    {
        // ELF x86: sem decoracao de convencao de chamada.
        return std::string(name);
    }

    switch (abi)
    {
        case Abi::Stdcall:
            return std::string("_") + std::string(name) + "@" + std::to_string(stackBytes);
        case Abi::Fastcall:
            return std::string("@") + std::string(name) + "@" + std::to_string(stackBytes);
        case Abi::Cdecl:
        default:
            return std::string("_") + std::string(name);
    }
}

// Simbolos exportados/aliases: em x86 PE recebem prefixo `_` quando ainda nao
// o tem; em ELF e x86_64 ficam com o nome cru.
inline std::string ExportSymbolName(std::string_view name, Architecture arch, ObjectFormat fmt)
{
    if (arch == Architecture::X86 && fmt == ObjectFormat::Coff &&
        !name.empty() && name.front() != '_')
    {
        return std::string("_") + std::string(name);
    }
    return std::string(name);
}

} // namespace Emux
