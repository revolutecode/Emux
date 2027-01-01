#pragma once

#include "Emux/Core/Arch.hpp"
#include "Emux/Core/ObjectFormat.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

// Alvo unificado de compilacao (estilo Clang): arquitetura + formato/OS.
// Triplos canonicos: x86_64-windows-pe, x86-windows-pe, x86_64-linux-elf e
// x86-linux-elf. Os tokens de arquitetura seguem os aliases de Arch.hpp.
struct TargetTriple
{
    Architecture Arch = Architecture::X86_64;
    TargetFormat Format = DefaultTargetFormat();
};

inline std::string_view ArchitectureName(Architecture arch)
{
    return arch == Architecture::X86 ? "x86" : "x86_64";
}

inline std::string TargetTripleName(Architecture arch, TargetFormat format)
{
    std::string name(ArchitectureName(arch));
    name += format == TargetFormat::Elf ? "-linux-elf" : "-windows-pe";
    return name;
}

inline std::string TargetTripleName(const TargetTriple& triple)
{
    return TargetTripleName(triple.Arch, triple.Format);
}

inline std::string TargetTripleCanonicalList()
{
    return "x86_64-windows-pe, x86-windows-pe, x86_64-linux-elf or x86-linux-elf";
}

// Aceita os triplos canonicos, aliases de arquitetura (i386, x64, amd64, 32,
// 64, ...) e os atalhos de formato `pe`/`elf` (ou `windows`/`linux`) para
// x86_64. Devolve nullopt para valores invalidos.
inline std::optional<TargetTriple> TargetTripleFromString(std::string_view text)
{
    std::string lower;
    lower.reserve(text.size());
    for (const char ch : text)
    {
        if (!std::isspace(static_cast<unsigned char>(ch)))
        {
            lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    if (lower.empty())
    {
        return std::nullopt;
    }

    if (lower == "pe" || lower == "win" || lower == "windows")
    {
        return TargetTriple{ Architecture::X86_64, TargetFormat::Pe };
    }
    if (lower == "elf" || lower == "linux")
    {
        return TargetTriple{ Architecture::X86_64, TargetFormat::Elf };
    }

    // Alias apenas de arquitetura: usa o formato por omissao do anfitriao.
    if (const auto arch = TryArchFromString(lower))
    {
        return TargetTriple{ *arch, DefaultTargetFormat() };
    }

    // Triplo completo <arch>-<os>-<format>. Os candidatos mais longos vem
    // primeiro para que `x86-64-windows-pe` nao seja lido como `x86`.
    static constexpr std::string_view kArchTokens[] = {
        "x86_64", "x86-64", "amd64", "x86", "i386", "x64", "64", "32"
    };
    for (const std::string_view token : kArchTokens)
    {
        if (lower.size() <= token.size() + 1 || lower.compare(0, token.size(), token) != 0 ||
            lower[token.size()] != '-')
        {
            continue;
        }
        const std::string_view rest(lower.data() + token.size() + 1, lower.size() - token.size() - 1);
        TargetFormat format;
        if (rest == "windows-pe" || rest == "win-pe")
        {
            format = TargetFormat::Pe;
        }
        else if (rest == "linux-elf")
        {
            format = TargetFormat::Elf;
        }
        else
        {
            continue;
        }
        const auto arch = TryArchFromString(token);
        if (!arch) continue;
        return TargetTriple{ *arch, format };
    }

    return std::nullopt;
}

} // namespace Emux
