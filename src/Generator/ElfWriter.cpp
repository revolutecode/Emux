#include "Emux/Generator/ElfWriter.hpp"

#include <algorithm>
#include <fstream>
#include <unordered_map>

namespace Emux
{

namespace
{

constexpr std::uint16_t kElfTypeRel = 1;
constexpr std::uint16_t kElfMachineX8664 = 62;
constexpr std::size_t kElfHeaderSize = 64;
constexpr std::size_t kSectionHeaderSize = 64;
constexpr std::size_t kSymbolSize = 24;
constexpr std::size_t kRelaSize = 24;

constexpr std::uint32_t kSectionNull = 0;
constexpr std::uint32_t kSectionProgBits = 1;
constexpr std::uint32_t kSectionSymTab = 2;
constexpr std::uint32_t kSectionStrTab = 3;
constexpr std::uint32_t kSectionRela = 4;
constexpr std::uint32_t kSectionNoBits = 8;

constexpr std::uint64_t kFlagWrite = 0x1;
constexpr std::uint64_t kFlagAlloc = 0x2;
constexpr std::uint64_t kFlagExecInstr = 0x4;

constexpr std::uint8_t kBindLocal = 0;
constexpr std::uint8_t kBindGlobal = 1;
constexpr std::uint8_t kTypeNoType = 0;
constexpr std::uint8_t kTypeObject = 1;
constexpr std::uint8_t kTypeFunc = 2;

void Append8(std::vector<std::uint8_t>& out, std::uint8_t value)
{
    out.push_back(value);
}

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

void Append64(std::vector<std::uint8_t>& out, std::uint64_t value)
{
    for (int i = 0; i < 8; ++i)
    {
        out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

void Write16(std::vector<std::uint8_t>& out, std::size_t offset, std::uint16_t value)
{
    out[offset + 0] = static_cast<std::uint8_t>(value & 0xFF);
    out[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

void Write32(std::vector<std::uint8_t>& out, std::size_t offset, std::uint32_t value)
{
    out[offset + 0] = static_cast<std::uint8_t>(value & 0xFF);
    out[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    out[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    out[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

void Write64(std::vector<std::uint8_t>& out, std::size_t offset, std::uint64_t value)
{
    for (int i = 0; i < 8; ++i)
    {
        out[offset + i] = static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF);
    }
}

void Align(std::vector<std::uint8_t>& out, std::uint64_t alignment)
{
    if (alignment < 1)
    {
        alignment = 1;
    }

    while ((out.size() % alignment) != 0)
    {
        out.push_back(0);
    }
}

std::uint64_t SectionAlignment(std::string_view name)
{
    if (name == ".text")
    {
        return 16;
    }
    return 8;
}

std::uint64_t SectionFlags(std::string_view name)
{
    std::uint64_t flags = kFlagAlloc;
    if (name == ".text")
    {
        flags |= kFlagExecInstr;
    }
    else if (name == ".data" || name == ".bss")
    {
        flags |= kFlagWrite;
    }
    return flags;
}

bool IsNoBits(const ElfSection& section)
{
    // .bss e sempre SHT_NOBITS, mesmo quando vazio: o TinyCC ja tem uma .bss
    // NOBITS no estado do linker e rejeita um PROGBITS com o mesmo nome.
    return section.Data.empty() &&
        (section.VirtualSize > 0 || section.Name == ".bss");
}

// Acrescenta um nome a uma string table e devolve o offset da primeira
// ocorrencia.
std::uint32_t AddString(
    std::vector<std::uint8_t>& table,
    std::unordered_map<std::string, std::uint32_t>& offsets,
    const std::string& name
)
{
    const auto it = offsets.find(name);
    if (it != offsets.end())
    {
        return it->second;
    }

    const std::uint32_t offset = static_cast<std::uint32_t>(table.size());
    table.insert(table.end(), name.begin(), name.end());
    table.push_back(0);
    offsets.emplace(name, offset);
    return offset;
}

} // namespace

void ElfWriter::AddSection(ElfSection section)
{
    m_Sections.push_back(std::move(section));
}

void ElfWriter::AddSymbol(ElfSymbol symbol)
{
    m_Symbols.push_back(std::move(symbol));
}

void ElfWriter::AddUndefinedSymbol(std::string name)
{
    if (HasSymbol(name))
    {
        return;
    }

    ElfSymbol symbol;
    symbol.Name = std::move(name);
    symbol.Section = 0;
    symbol.IsExported = true;
    m_Symbols.push_back(std::move(symbol));
}

bool ElfWriter::HasSymbol(std::string_view name) const
{
    return std::any_of(m_Symbols.begin(), m_Symbols.end(),
        [name](const ElfSymbol& symbol) { return symbol.Name == name; });
}

bool ElfWriter::Write(const std::filesystem::path& path, std::string& error) const
{
    const std::size_t sectionCount = m_Sections.size();
    if (sectionCount == 0)
    {
        error = "ELF object without sections";
        return false;
    }

    // Indice das seccoes de relocacao, na ordem em que aparecem no ficheiro.
    std::vector<std::uint32_t> relaIndex(sectionCount, 0);
    std::uint32_t relaCount = 0;
    for (std::size_t i = 0; i < sectionCount; ++i)
    {
        if (!m_Sections[i].Relocations.empty())
        {
            relaIndex[i] = static_cast<std::uint32_t>(sectionCount) + 1 + relaCount;
            ++relaCount;
        }
    }

    const std::uint32_t symtabIndex = static_cast<std::uint32_t>(sectionCount) + 1 + relaCount;
    const std::uint32_t strtabIndex = symtabIndex + 1;
    const std::uint32_t shstrtabIndex = strtabIndex + 1;
    const std::uint32_t sectionHeaderCount = shstrtabIndex + 1;

    // String table dos simbolos.
    std::vector<std::uint8_t> strtab;
    strtab.push_back(0);
    std::unordered_map<std::string, std::uint32_t> strOffsets;

    // Symbol table: locais primeiro, globais depois. sh_info aponta para o
    // primeiro global.
    std::vector<const ElfSymbol*> locals;
    std::vector<const ElfSymbol*> globals;
    for (const ElfSymbol& symbol : m_Symbols)
    {
        (symbol.IsExported ? globals : locals).push_back(&symbol);
    }

    std::unordered_map<std::string, std::uint32_t> symbolIndices;
    std::vector<std::uint8_t> symtab(kSymbolSize, 0); // simbolo nulo (indice 0)

    std::uint32_t nextIndex = 1;
    auto emitSymbol = [&](const ElfSymbol* symbol)
    {
        const std::uint32_t nameOffset = AddString(strtab, strOffsets, symbol->Name);
        const std::uint8_t bind = symbol->IsExported ? kBindGlobal : kBindLocal;
        const std::uint8_t type = symbol->IsFunction
            ? kTypeFunc
            : (symbol->Section != 0 ? kTypeObject : kTypeNoType);

        Append32(symtab, nameOffset);
        Append8(symtab, static_cast<std::uint8_t>((bind << 4) | type));
        Append8(symtab, 0); // st_other
        Append16(symtab, static_cast<std::uint16_t>(symbol->Section));
        Append64(symtab, symbol->Value);
        Append64(symtab, 0); // st_size

        symbolIndices.emplace(symbol->Name, nextIndex);
        ++nextIndex;
    };

    for (const ElfSymbol* symbol : locals)
    {
        emitSymbol(symbol);
    }
    const std::uint32_t firstGlobal = nextIndex;
    for (const ElfSymbol* symbol : globals)
    {
        emitSymbol(symbol);
    }

    // Conteudo das seccoes de relocacao.
    std::vector<std::vector<std::uint8_t>> relaData(relaCount);
    std::size_t relaCursor = 0;
    for (std::size_t i = 0; i < sectionCount; ++i)
    {
        const ElfSection& section = m_Sections[i];
        if (section.Relocations.empty())
        {
            continue;
        }

        std::vector<std::uint8_t>& data = relaData[relaCursor++];
        for (const ElfRelocation& relocation : section.Relocations)
        {
            const auto it = symbolIndices.find(relocation.Symbol);
            if (it == symbolIndices.end())
            {
                error = "ELF relocation references unknown symbol '" + relocation.Symbol + "'";
                return false;
            }

            const std::uint64_t addend =
                relocation.Type == ElfRelocationType::PcRelative32
                    ? static_cast<std::uint64_t>(static_cast<std::int64_t>(-4))
                    : 0;

            Append64(data, relocation.Offset);
            Append64(data, (static_cast<std::uint64_t>(it->second) << 32) |
                static_cast<std::uint64_t>(relocation.Type));
            Append64(data, addend);
        }
    }

    // Nomes das seccoes.
    std::vector<std::uint8_t> shstrtab;
    shstrtab.push_back(0);
    std::unordered_map<std::string, std::uint32_t> shstrOffsets;

    std::vector<std::uint32_t> sectionNameOffsets(sectionCount, 0);
    for (std::size_t i = 0; i < sectionCount; ++i)
    {
        sectionNameOffsets[i] = AddString(shstrtab, shstrOffsets, m_Sections[i].Name);
    }

    std::vector<std::uint32_t> relaNameOffsets(relaCount, 0);
    for (std::size_t i = 0; i < sectionCount; ++i)
    {
        if (relaIndex[i] == 0)
        {
            continue;
        }

        const std::uint32_t cursor = relaIndex[i] - static_cast<std::uint32_t>(sectionCount) - 1;
        relaNameOffsets[cursor] = AddString(
            shstrtab, shstrOffsets, ".rela" + m_Sections[i].Name);
    }

    const std::uint32_t symtabName = AddString(shstrtab, shstrOffsets, ".symtab");
    const std::uint32_t strtabName = AddString(shstrtab, shstrOffsets, ".strtab");
    const std::uint32_t shstrtabName = AddString(shstrtab, shstrOffsets, ".shstrtab");

    // Layout do ficheiro.
    std::vector<std::uint8_t> out(kElfHeaderSize, 0);

    struct SectionPlacement
    {
        std::uint64_t Offset = 0;
        std::uint64_t Size = 0;
    };

    std::vector<SectionPlacement> placement(sectionCount);
    for (std::size_t i = 0; i < sectionCount; ++i)
    {
        const ElfSection& section = m_Sections[i];
        Align(out, SectionAlignment(section.Name));
        placement[i].Offset = out.size();
        if (IsNoBits(section))
        {
            placement[i].Size = section.VirtualSize;
        }
        else
        {
            placement[i].Size = section.Data.size();
            out.insert(out.end(), section.Data.begin(), section.Data.end());
        }
    }

    std::vector<SectionPlacement> relaPlacement(relaCount);
    for (std::size_t i = 0; i < relaCount; ++i)
    {
        Align(out, 8);
        relaPlacement[i].Offset = out.size();
        relaPlacement[i].Size = relaData[i].size();
        out.insert(out.end(), relaData[i].begin(), relaData[i].end());
    }

    Align(out, 8);
    const std::uint64_t symtabOffset = out.size();
    out.insert(out.end(), symtab.begin(), symtab.end());

    const std::uint64_t strtabOffset = out.size();
    out.insert(out.end(), strtab.begin(), strtab.end());

    const std::uint64_t shstrtabOffset = out.size();
    out.insert(out.end(), shstrtab.begin(), shstrtab.end());

    Align(out, 8);
    const std::uint64_t sectionHeaderOffset = out.size();
    out.resize(out.size() + sectionHeaderCount * kSectionHeaderSize, 0);

    auto writeSectionHeader = [&](std::uint32_t index, std::uint32_t name,
        std::uint32_t type, std::uint64_t flags, std::uint64_t offset,
        std::uint64_t size, std::uint32_t link, std::uint32_t info,
        std::uint64_t alignment, std::uint64_t entrySize)
    {
        const std::size_t base = sectionHeaderOffset + index * kSectionHeaderSize;
        Write32(out, base + 0, name);
        Write32(out, base + 4, type);
        Write64(out, base + 8, flags);
        Write64(out, base + 16, 0); // sh_addr
        Write64(out, base + 24, offset);
        Write64(out, base + 32, size);
        Write32(out, base + 40, link);
        Write32(out, base + 44, info);
        Write64(out, base + 48, alignment);
        Write64(out, base + 56, entrySize);
    };

    // Indice 0: SHT_NULL (ja esta a zero).

    for (std::size_t i = 0; i < sectionCount; ++i)
    {
        const ElfSection& section = m_Sections[i];
        const std::uint32_t type = IsNoBits(section) ? kSectionNoBits : kSectionProgBits;
        writeSectionHeader(
            static_cast<std::uint32_t>(i) + 1,
            sectionNameOffsets[i],
            type,
            SectionFlags(section.Name),
            placement[i].Offset,
            placement[i].Size,
            0,
            0,
            SectionAlignment(section.Name),
            0);
    }

    for (std::size_t i = 0; i < relaCount; ++i)
    {
        const std::uint32_t target = static_cast<std::uint32_t>(sectionCount) + 1 + i;
        std::uint32_t targetSection = 0;
        std::size_t cursor = 0;
        for (std::size_t j = 0; j < sectionCount; ++j)
        {
            if (relaIndex[j] == target)
            {
                targetSection = static_cast<std::uint32_t>(j) + 1;
                cursor = relaIndex[j] - static_cast<std::uint32_t>(sectionCount) - 1;
                break;
            }
        }

        writeSectionHeader(
            target,
            relaNameOffsets[cursor],
            kSectionRela,
            0,
            relaPlacement[i].Offset,
            relaPlacement[i].Size,
            symtabIndex,
            targetSection,
            8,
            kRelaSize);
    }

    writeSectionHeader(symtabIndex, symtabName, kSectionSymTab, 0,
        symtabOffset, symtab.size(), strtabIndex, firstGlobal, 8, kSymbolSize);
    writeSectionHeader(strtabIndex, strtabName, kSectionStrTab, 0,
        strtabOffset, strtab.size(), 0, 0, 1, 0);
    writeSectionHeader(shstrtabIndex, shstrtabName, kSectionStrTab, 0,
        shstrtabOffset, shstrtab.size(), 0, 0, 1, 0);

    // ELF header.
    out[0] = 0x7F;
    out[1] = 'E';
    out[2] = 'L';
    out[3] = 'F';
    out[4] = 2; // ELFCLASS64
    out[5] = 1; // ELFDATA2LSB
    out[6] = 1; // EV_CURRENT
    out[7] = 0; // ELFOSABI_NONE

    Write16(out, 16, kElfTypeRel);
    Write16(out, 18, kElfMachineX8664);
    Write32(out, 20, 1); // e_version
    Write64(out, 24, 0); // e_entry
    Write64(out, 32, 0); // e_phoff
    Write64(out, 40, sectionHeaderOffset);
    Write32(out, 48, 0); // e_flags
    Write16(out, 52, static_cast<std::uint16_t>(kElfHeaderSize));
    Write16(out, 54, 0); // e_phentsize
    Write16(out, 56, 0); // e_phnum
    Write16(out, 58, static_cast<std::uint16_t>(kSectionHeaderSize));
    Write16(out, 60, static_cast<std::uint16_t>(sectionHeaderCount));
    Write16(out, 62, static_cast<std::uint16_t>(shstrtabIndex));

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
