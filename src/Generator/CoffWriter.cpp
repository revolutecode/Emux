#include "Emux/Generator/CoffWriter.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <unordered_map>

namespace Emux
{

namespace
{

constexpr std::size_t kFileHeaderSize = 20;
constexpr std::size_t kSectionHeaderSize = 40;
constexpr std::size_t kSymbolSize = 18;
constexpr std::size_t kRelocationSize = 10;

void Append16(std::vector<std::uint8_t>& out, std::uint16_t value)
{
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void Append32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

void Write32(std::vector<std::uint8_t>& out, std::size_t offset, std::uint32_t value)
{
    out[offset + 0] = static_cast<std::uint8_t>(value & 0xFF);
    out[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    out[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    out[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

std::uint32_t ClampSize(std::size_t size)
{
    return size > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<std::uint32_t>(size);
}

void Align4(std::vector<std::uint8_t>& out)
{
    while ((out.size() & 3u) != 0)
    {
        out.push_back(0);
    }
}

// Nome COFF: ate 8 bytes cabem no campo; acima disso guarda-se a referencia
// (4 bytes a zero + offset) para a string table.
void WriteName(
    std::uint8_t* field,
    std::string_view name,
    const std::unordered_map<std::string, std::uint32_t>& stringOffsets)
{
    std::memset(field, 0, 8);

    if (name.size() <= 8)
    {
        std::memcpy(field, name.data(), name.size());
        return;
    }

    const auto it = stringOffsets.find(std::string(name));
    if (it == stringOffsets.end())
    {
        return;
    }

    const std::uint32_t offset = it->second;
    field[4] = static_cast<std::uint8_t>(offset & 0xFF);
    field[5] = static_cast<std::uint8_t>((offset >> 8) & 0xFF);
    field[6] = static_cast<std::uint8_t>((offset >> 16) & 0xFF);
    field[7] = static_cast<std::uint8_t>((offset >> 24) & 0xFF);
}

} // namespace

std::size_t CoffWriter::AddSection(CoffSection section)
{
    m_Sections.push_back(std::move(section));
    return m_Sections.size() - 1;
}

void CoffWriter::AddSymbol(CoffSymbol symbol)
{
    m_Symbols.push_back(std::move(symbol));
}

void CoffWriter::AddUndefinedSymbol(std::string name)
{
    if (HasSymbol(name))
    {
        return;
    }

    CoffSymbol symbol;
    symbol.Name = std::move(name);
    symbol.Section = 0;
    symbol.StorageClass = 2;
    m_Symbols.push_back(std::move(symbol));
}

bool CoffWriter::HasSymbol(std::string_view name) const
{
    return std::any_of(m_Symbols.begin(), m_Symbols.end(),
        [name](const CoffSymbol& symbol) { return symbol.Name == name; });
}

bool CoffWriter::Write(const std::filesystem::path& path, std::string& error) const
{
    if (m_Sections.size() > 0xFFFF)
    {
        error = "too many COFF sections";
        return false;
    }

    // Indice de simbolos por nome; a primeira definicao ganha.
    std::unordered_map<std::string, std::uint32_t> symbolIndices;
    for (std::size_t i = 0; i < m_Symbols.size(); ++i)
    {
        symbolIndices.emplace(m_Symbols[i].Name, static_cast<std::uint32_t>(i));
    }

    // String table: 4 bytes de tamanho + nomes terminados em NUL.
    std::vector<std::uint8_t> stringTable;
    Append32(stringTable, 0);
    std::unordered_map<std::string, std::uint32_t> stringOffsets;

    auto addString = [&](const std::string& name)
    {
        if (name.size() <= 8 || stringOffsets.contains(name))
        {
            return;
        }

        stringOffsets.emplace(name, static_cast<std::uint32_t>(stringTable.size()));
        stringTable.insert(stringTable.end(), name.begin(), name.end());
        stringTable.push_back(0);
    };

    for (const CoffSymbol& symbol : m_Symbols)
    {
        addString(symbol.Name);
    }
    for (const CoffSection& section : m_Sections)
    {
        addString(section.Name);
    }

    std::vector<std::uint8_t> out;
    out.resize(kFileHeaderSize + m_Sections.size() * kSectionHeaderSize, 0);

    struct Placement
    {
        std::uint32_t RawPointer = 0;
        std::uint32_t RelocPointer = 0;
    };

    std::vector<Placement> placements(m_Sections.size());

    for (std::size_t i = 0; i < m_Sections.size(); ++i)
    {
        const CoffSection& section = m_Sections[i];

        if (!section.Data.empty())
        {
            Align4(out);
            placements[i].RawPointer = ClampSize(out.size());
            out.insert(out.end(), section.Data.begin(), section.Data.end());
        }
    }

    for (std::size_t i = 0; i < m_Sections.size(); ++i)
    {
        const CoffSection& section = m_Sections[i];

        if (section.Relocations.empty())
        {
            continue;
        }

        Align4(out);
        placements[i].RelocPointer = ClampSize(out.size());

        for (const CoffRelocation& relocation : section.Relocations)
        {
            const auto it = symbolIndices.find(relocation.Symbol);
            if (it == symbolIndices.end())
            {
                error = "COFF relocation references unknown symbol '" + relocation.Symbol + "'";
                return false;
            }

            Append32(out, relocation.Offset);
            Append32(out, it->second);
            Append16(out, static_cast<std::uint16_t>(relocation.Type));
        }
    }

    Align4(out);
    const std::uint32_t symbolTablePointer = ClampSize(out.size());
    for (const CoffSymbol& symbol : m_Symbols)
    {
        std::uint8_t nameField[8];
        WriteName(nameField, symbol.Name, stringOffsets);
        out.insert(out.end(), nameField, nameField + 8);

        Append32(out, symbol.Value);
        Append16(out, static_cast<std::uint16_t>(symbol.Section));
        Append16(out, symbol.Type);
        out.push_back(symbol.StorageClass);
        out.push_back(0); // NumberOfAuxSymbols
    }

    Write32(stringTable, 0, ClampSize(stringTable.size()));
    out.insert(out.end(), stringTable.begin(), stringTable.end());

    // File header.
    Write32(out, 0, 0); // placeholder for pointer, filled below
    const std::size_t headerBase = 0;
    const std::uint16_t machine = static_cast<std::uint16_t>(m_Machine);
    out[headerBase + 0] = static_cast<std::uint8_t>(machine & 0xFF);
    out[headerBase + 1] = static_cast<std::uint8_t>((machine >> 8) & 0xFF);
    out[headerBase + 2] = static_cast<std::uint8_t>(m_Sections.size() & 0xFF);
    out[headerBase + 3] = static_cast<std::uint8_t>((m_Sections.size() >> 8) & 0xFF);
    Write32(out, 4, 0); // TimeDateStamp
    Write32(out, 8, symbolTablePointer);
    Write32(out, 12, static_cast<std::uint32_t>(m_Symbols.size()));
    out[16] = 0;
    out[17] = 0; // SizeOfOptionalHeader
    out[18] = 0;
    out[19] = 0; // Characteristics

    // Section headers.
    for (std::size_t i = 0; i < m_Sections.size(); ++i)
    {
        const CoffSection& section = m_Sections[i];
        const std::size_t base = kFileHeaderSize + i * kSectionHeaderSize;

        WriteName(out.data() + base, section.Name, stringOffsets);
        Write32(out, base + 8, 0);  // VirtualSize
        Write32(out, base + 12, 0); // VirtualAddress

        const std::uint32_t rawSize = !section.Data.empty()
            ? ClampSize(section.Data.size())
            : section.VirtualSize;
        Write32(out, base + 16, rawSize);
        Write32(out, base + 20, placements[i].RawPointer);
        Write32(out, base + 24, placements[i].RelocPointer);
        Write32(out, base + 28, 0); // PointerToLinenumbers
        out[base + 32] = static_cast<std::uint8_t>(section.Relocations.size() & 0xFF);
        out[base + 33] = static_cast<std::uint8_t>((section.Relocations.size() >> 8) & 0xFF);
        out[base + 34] = 0;
        out[base + 35] = 0; // NumberOfLinenumbers
        Write32(out, base + 36, section.Characteristics);
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
    {
        error = "could not open '" + path.string() + "'";
        return false;
    }

    file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!file)
    {
        error = "could not write '" + path.string() + "'";
        return false;
    }

    return true;
}

} // namespace Emux
