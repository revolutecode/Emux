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
    Tcc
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

    return std::nullopt;
}

inline const char* LinkerKindName(LinkerKind kind)
{
    return kind == LinkerKind::Tcc ? "tcc" : "gcc";
}

} // namespace Emux
