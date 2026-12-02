#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

// Etapa que transforma objetos relocaveis no executavel final. O gerador so
// produz objetos; a escolha do linker decide tambem o formato desses objetos
// (COFF para o gcc, ELF para o libtcc).
enum class LinkerKind
{
    Gcc,
    Tcc,
    Builtin
};

inline std::optional<LinkerKind> LinkerKindFromString(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (lower == "gcc")
    {
        return LinkerKind::Gcc;
    }
    if (lower == "tcc" || lower == "tinycc")
    {
        return LinkerKind::Tcc;
    }
    if (lower == "builtin" || lower == "emux" || lower == "native")
    {
        return LinkerKind::Builtin;
    }

    return std::nullopt;
}

inline const char* LinkerKindName(LinkerKind kind)
{
    switch (kind)
    {
        case LinkerKind::Tcc: return "tcc";
        case LinkerKind::Builtin: return "builtin";
        case LinkerKind::Gcc:
        default: return "gcc";
    }
}

} // namespace Emux
