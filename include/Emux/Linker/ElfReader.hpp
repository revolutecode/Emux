#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace Emux
{

struct ElfObjRelocation
{
    std::uint64_t Offset = 0;
    std::uint32_t SymbolIndex = 0;
    std::uint32_t Type = 0;
    std::int64_t Addend = 0;
};

struct ElfObjSection
{
    std::string Name;
    std::uint32_t Type = 0;
    std::uint64_t Flags = 0;
    std::uint64_t Size = 0;
    std::uint64_t Align = 1;
    std::vector<std::uint8_t> Data;
    std::vector<ElfObjRelocation> Relocations;
};

struct ElfObjSymbol
{
    std::string Name;
    std::uint8_t Bind = 0; // 0 = LOCAL, 1 = GLOBAL, 2 = WEAK
    std::uint8_t Type = 0;
    std::uint16_t SectionIndex = 0; // 0 = SHN_UNDEF, 0xFFF1 = ABS, 0xFFF2 = COMMON
    std::uint64_t Value = 0;
    std::uint64_t Size = 0;
};

struct ElfObject
{
    std::uint16_t Type = 0;
    std::uint16_t Machine = 0;
    std::vector<ElfObjSection> Sections;
    std::vector<ElfObjSymbol> Symbols;
};

bool ParseElfObject(
    std::span<const std::uint8_t> bytes,
    ElfObject& out,
    std::string& error
);

bool ReadElfObjectFile(
    const std::filesystem::path& path,
    ElfObject& out,
    std::string& error
);

} // namespace Emux
