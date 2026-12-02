#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace Emux
{

struct CoffObjRelocation
{
    std::uint32_t VirtualAddress = 0;
    std::uint32_t SymbolIndex = 0;
    std::uint16_t Type = 0;
};

struct CoffObjSection
{
    std::string Name;
    std::uint32_t VirtualSize = 0;
    std::uint32_t Characteristics = 0;
    std::vector<std::uint8_t> Data;
    std::vector<CoffObjRelocation> Relocations;
};

struct CoffObjSymbol
{
    std::string Name;
    std::uint32_t Value = 0;
    std::int16_t SectionNumber = 0; // 0 = undefined, >0 = 1-based section, -1 = abs, -2 = debug
    std::uint16_t Type = 0;
    std::uint8_t StorageClass = 0;  // 2 = external, 3 = static, 105 = weak external
    std::uint32_t WeakDefaultSymbol = 0;
    bool IsValid = false;
};

struct CoffObject
{
    std::uint16_t Machine = 0;
    std::vector<CoffObjSection> Sections;
    // Indexado pelo indice bruto da tabela de simbolos COFF (auxiliares ficam com IsValid = false).
    std::vector<CoffObjSymbol> Symbols;
};

bool ParseCoffObject(
    std::span<const std::uint8_t> bytes,
    CoffObject& out,
    std::string& error
);

bool ReadCoffObjectFile(
    const std::filesystem::path& path,
    CoffObject& out,
    std::string& error
);

} // namespace Emux
