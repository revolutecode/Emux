#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

// Formato do objeto relocavel produzido pelos generators. O BuiltinLinker
// consome COFF nos alvos PE (Windows) e ELF nos alvos ELF (Linux).
enum class ObjectFormat
{
    Coff,
    Elf
};

// Formato do binario final produzido pelo linker.
enum class TargetFormat
{
    Pe,
    Elf
};

inline TargetFormat DefaultTargetFormat()
{
#ifdef _WIN32
    return TargetFormat::Pe;
#else
    return TargetFormat::Elf;
#endif
}

inline std::optional<TargetFormat> TargetFormatFromString(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "pe" || lower == "win" || lower == "windows") return TargetFormat::Pe;
    if (lower == "elf" || lower == "linux") return TargetFormat::Elf;
    return std::nullopt;
}

inline const char* TargetFormatName(TargetFormat target)
{
    return target == TargetFormat::Elf ? "elf" : "pe";
}

} // namespace Emux
