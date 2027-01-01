#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

enum class Architecture
{
    X86,
    X86_64
};

inline constexpr std::uint32_t PointerBits(Architecture arch)
{
    return arch == Architecture::X86 ? 32u : 64u;
}

inline std::optional<Architecture> TryArchFromString(std::string_view text)
{
    std::string str;
    str.reserve(text.size());
    for (const char ch : text)
    {
        str.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }

    if (str == "x86" || str == "32" || str == "i386")
    {
        return Architecture::X86;
    }
    if (str == "x86_64" || str == "x86-64" || str == "x64" || str == "64" || str == "amd64")
    {
        return Architecture::X86_64;
    }

    return std::nullopt;
}

// Compatibilidade: devolve X86 (o valor 0 historico) para entradas invalidas.
// Codigo novo deve preferir TryArchFromString ou TargetTripleFromString.
inline Architecture ArchFromString(std::string str)
{
    return TryArchFromString(str).value_or(static_cast<Architecture>(0));
}

}