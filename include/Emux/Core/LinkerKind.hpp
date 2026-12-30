#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

// Etapa que transforma objetos relocaveis no executavel final. O BuiltinLinker
// e o unico linker; produz objetos COFF/ELF diretamente, sem linker externo.
enum class LinkerKind
{
    Builtin
};

inline std::optional<LinkerKind> LinkerKindFromString(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (lower == "builtin" || lower == "emux" || lower == "native")
    {
        return LinkerKind::Builtin;
    }

    return std::nullopt;
}

inline const char* LinkerKindName(LinkerKind kind)
{
    (void)kind;
    return "builtin";
}

} // namespace Emux
