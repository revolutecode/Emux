#pragma once

#include "Emux/Core/Arch.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace Emux
{

enum class Abi
{
    Cdecl,
    Stdcall,
    Fastcall,
    SysV,   // Convenção System V AMD64 (x86_64) / i386 System V
};

inline std::string_view AbiName(Abi abi)
{
    switch (abi)
    {
        case Abi::Stdcall:  return "stdcall";
        case Abi::Fastcall: return "fastcall";
        case Abi::SysV:     return "sysv";
        default:            return "cdecl";
    }
}

inline std::optional<Abi> AbiFromString(std::string_view name)
{
    if (name == "cdecl")    return Abi::Cdecl;
    if (name == "stdcall")  return Abi::Stdcall;
    if (name == "fastcall") return Abi::Fastcall;
    if (name == "sysv")     return Abi::SysV;
    return std::nullopt;
}

// Bytes que o próprio chamado remove da pilha ao retornar (ret N).
// Em x64 a limpeza é sempre do chamador (cdecl/sysv).
// Em x86 sysv/cdecl a limpeza é do chamador; fastcall usa registros para os
// dois primeiros argumentos de 32 bits.
inline std::size_t AbiStackBytes(
    Abi abi,
    const std::vector<std::uint32_t>& parameterBytes,
    Architecture arch
)
{
    if (arch == Architecture::X86_64)
    {
        return 0; // x64: chamador limpa a pilha em todas as convenções
    }

    if (abi == Abi::Cdecl || abi == Abi::SysV)
    {
        return 0; // x86 cdecl/sysv: chamador limpa
    }

    std::size_t total = 0;
    int registerSlots = 0;

    for (const std::uint32_t bytes : parameterBytes)
    {
        if (abi == Abi::Fastcall && registerSlots < 2 && bytes <= 4)
        {
            ++registerSlots;
            continue;
        }

        total += bytes <= 4 ? 4 : 8;
    }

    return total;
}

}
