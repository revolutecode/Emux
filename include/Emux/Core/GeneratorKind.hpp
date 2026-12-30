#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

// Backend que traduz a Exir para o objeto relocavel. O AsmJit emite codigo de
// maquina diretamente e escreve COFF x64/x86, sem assembler externo.
enum class GeneratorKind
{
    AsmJit
};

inline std::optional<GeneratorKind> GeneratorKindFromString(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (lower == "asmjit")
    {
        return GeneratorKind::AsmJit;
    }

    return std::nullopt;
}

inline const char* GeneratorKindName(GeneratorKind kind)
{
    (void)kind;
    return "asmjit";
}

} // namespace Emux
