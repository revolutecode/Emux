#include "Emux/Linker/ElfToCoff.hpp"

#include "Emux/Generator/CoffWriter.hpp"
#include "Emux/Linker/ElfReader.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Emux
{

namespace
{

constexpr std::uint64_t kShfWrite = 0x1ull;
constexpr std::uint64_t kShfAlloc = 0x2ull;
constexpr std::uint64_t kShfExecInstr = 0x4ull;
constexpr std::uint32_t kShtNobits = 8u;
constexpr std::uint8_t kSttSection = 3u;
constexpr std::uint8_t kSttFile = 4u;
constexpr std::uint8_t kStbLocal = 0u;

void Write32(std::vector<std::uint8_t>& data, std::size_t offset, std::uint32_t value)
{
    data[offset + 0] = static_cast<std::uint8_t>(value & 0xFFu);
    data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    data[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
    data[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
}

void Write64(std::vector<std::uint8_t>& data, std::size_t offset, std::uint64_t value)
{
    Write32(data, offset, static_cast<std::uint32_t>(value & 0xFFFFFFFFull));
    Write32(data, offset + 4, static_cast<std::uint32_t>((value >> 32) & 0xFFFFFFFFull));
}

bool ShouldSkipSection(const ElfObjSection& section)
{
    if ((section.Flags & kShfAlloc) == 0)
    {
        return true;
    }

    const std::string& name = section.Name;
    if (name.empty())
    {
        return true;
    }

    // .pdata/.xdata sao metadados de unwind do TinyCC alvo PE. As suas
    // relocacoes R_X86_64_RELATIVE nao tem equivalente COFF direto e nao sao
    // necessarias para o codigo compilado executar.
    return name == ".pdata" || name.starts_with(".pdata.") ||
           name == ".xdata" || name.starts_with(".xdata.") ||
           name.starts_with(".eh_frame") || name.starts_with(".debug") ||
           name.starts_with(".note") || name == ".comment";
}

std::uint32_t CharacteristicsFor(const ElfObjSection& section)
{
    const bool executable = (section.Flags & kShfExecInstr) != 0;
    const bool writable = (section.Flags & kShfWrite) != 0;

    if (executable)
    {
        // CODE | EXECUTE | READ | ALIGN_16
        return 0x60500020u;
    }
    if (section.Type == kShtNobits || section.Name.starts_with(".bss"))
    {
        // CNT_UNINITIALIZED_DATA | WRITE | READ | ALIGN_16
        return 0xC0500080u;
    }
    if (writable)
    {
        // CNT_INITIALIZED_DATA | WRITE | READ | ALIGN_16
        return 0xC0500040u;
    }
    // CNT_INITIALIZED_DATA | READ | ALIGN_16
    return 0x40500040u;
}

std::string UniqueLocalName(const std::string& base, std::size_t symbolIndex, std::unordered_set<std::string>& used)
{
    if (used.insert(base).second)
    {
        return base;
    }

    std::string candidate = base + "$" + std::to_string(symbolIndex);
    std::string prefix = candidate;
    std::uint32_t suffix = 1;
    while (!used.insert(candidate).second)
    {
        candidate = prefix + "$" + std::to_string(suffix++);
    }
    return candidate;
}

} // namespace

bool ConvertElfObjectFileToCoff(
    const std::filesystem::path& elfPath,
    const std::filesystem::path& coffPath,
    std::string& error
)
{
    ElfObject object;
    std::string parseError;
    if (!ReadElfObjectFile(elfPath, object, parseError))
    {
        error = parseError;
        return false;
    }

    constexpr std::uint16_t kEtRel = 1u;
    constexpr std::uint16_t kEmX86_64 = 62u;
    if (object.Type != kEtRel || object.Machine != kEmX86_64)
    {
        error = "ELF object is not relocatable x86_64.";
        return false;
    }

    // 1. Seleciona as seccoes alocaveis e cria as seccoes COFF correspondentes.
    std::vector<std::size_t> keptElfSections;
    std::vector<CoffSection> coffSections;
    std::unordered_map<std::uint16_t, std::uint32_t> elfToCoffSection;

    for (std::size_t i = 0; i < object.Sections.size(); ++i)
    {
        const ElfObjSection& section = object.Sections[i];
        if (ShouldSkipSection(section))
        {
            continue;
        }

        CoffSection coffSection;
        coffSection.Name = section.Name;
        coffSection.Characteristics = CharacteristicsFor(section);
        coffSection.Data = section.Data;
        if (section.Type == kShtNobits)
        {
            coffSection.VirtualSize = static_cast<std::uint32_t>(section.Size);
        }

        elfToCoffSection.emplace(
            static_cast<std::uint16_t>(i),
            static_cast<std::uint32_t>(coffSections.size() + 1));
        keptElfSections.push_back(i);
        coffSections.push_back(std::move(coffSection));
    }

    // 2. Traduz os simbolos. Como o CoffWriter referencia simbolos pelo nome
    // nas relocacoes, os simbolos locais recebem nomes unicos quando ha
    // colisao.
    struct MappedSymbol
    {
        bool Valid = false;
        std::string Name;
    };

    std::vector<MappedSymbol> mappedSymbols(object.Symbols.size());
    std::vector<CoffSymbol> coffSymbols;
    std::unordered_set<std::string> usedNames;

    // Primeiro os globais para preservar os nomes externos intactos.
    for (std::size_t i = 0; i < object.Symbols.size(); ++i)
    {
        const ElfObjSymbol& symbol = object.Symbols[i];
        if (symbol.Bind == kStbLocal || symbol.Name.empty())
        {
            continue;
        }

        CoffSymbol coffSymbol;
        coffSymbol.Name = symbol.Name;
        coffSymbol.Type = symbol.Type == 2u ? 0x20u : 0u;
        coffSymbol.StorageClass = 2u;

        if (symbol.SectionIndex == 0)
        {
            coffSymbol.Section = 0;
            coffSymbol.Value = 0;
        }
        else
        {
            const auto sectionIt = elfToCoffSection.find(symbol.SectionIndex);
            if (sectionIt == elfToCoffSection.end())
            {
                continue;
            }
            coffSymbol.Section = static_cast<std::int16_t>(sectionIt->second);
            coffSymbol.Value = static_cast<std::uint32_t>(symbol.Value);
        }

        mappedSymbols[i] = MappedSymbol{ true, coffSymbol.Name };
        usedNames.insert(coffSymbol.Name);
        coffSymbols.push_back(std::move(coffSymbol));
    }

    // Depois os locais definidos em seccoes mantidas.
    for (std::size_t i = 1; i < object.Symbols.size(); ++i)
    {
        const ElfObjSymbol& symbol = object.Symbols[i];
        if (symbol.Bind != kStbLocal || symbol.Type == kSttFile || symbol.SectionIndex == 0)
        {
            continue;
        }

        const auto sectionIt = elfToCoffSection.find(symbol.SectionIndex);
        if (sectionIt == elfToCoffSection.end())
        {
            continue;
        }

        std::string base;
        if (symbol.Type == kSttSection)
        {
            base = "$section_" + object.Sections[symbol.SectionIndex].Name;
        }
        else if (!symbol.Name.empty())
        {
            base = symbol.Name;
        }
        else
        {
            base = "$sym" + std::to_string(i);
        }

        CoffSymbol coffSymbol;
        coffSymbol.Name = UniqueLocalName(base, i, usedNames);
        coffSymbol.Section = static_cast<std::int16_t>(sectionIt->second);
        coffSymbol.Value = static_cast<std::uint32_t>(symbol.Value);
        coffSymbol.Type = symbol.Type == 2u ? 0x20u : 0u;
        coffSymbol.StorageClass = 3u;

        mappedSymbols[i] = MappedSymbol{ true, coffSymbol.Name };
        coffSymbols.push_back(std::move(coffSymbol));
    }

    // 3. Transporta as relocacoes RELA para COFF, embutindo o addend no
    // conteudo da seccao (o COFF guarda o addend no proprio local).
    for (std::size_t keptIndex = 0; keptIndex < keptElfSections.size(); ++keptIndex)
    {
        const ElfObjSection& elfSection = object.Sections[keptElfSections[keptIndex]];
        CoffSection& coffSection = coffSections[keptIndex];

        for (const ElfObjRelocation& relocation : elfSection.Relocations)
        {
            if (relocation.SymbolIndex >= mappedSymbols.size() ||
                !mappedSymbols[relocation.SymbolIndex].Valid)
            {
                error = "invalid ELF relocation symbol index in section '" + elfSection.Name + "'.";
                return false;
            }

            const std::string& symbolName = mappedSymbols[relocation.SymbolIndex].Name;
            const std::size_t offset = static_cast<std::size_t>(relocation.Offset);

            CoffRelocation coffRelocation;
            coffRelocation.Offset = static_cast<std::uint32_t>(relocation.Offset);
            coffRelocation.Symbol = symbolName;

            switch (relocation.Type)
            {
                case 1: // R_X86_64_64
                    if (offset + 8 > coffSection.Data.size())
                    {
                        error = "ELF relocation out of bounds in section '" + elfSection.Name + "'.";
                        return false;
                    }
                    Write64(coffSection.Data, offset, static_cast<std::uint64_t>(relocation.Addend));
                    coffRelocation.Type = CoffRelocationType::Absolute64;
                    break;

                case 2: // R_X86_64_PC32
                case 4: // R_X86_64_PLT32
                    if (offset + 4 > coffSection.Data.size())
                    {
                        error = "ELF relocation out of bounds in section '" + elfSection.Name + "'.";
                        return false;
                    }
                    // RELA: S + A - P. COFF REL32: S + inPlace - (P + 4).
                    Write32(coffSection.Data, offset,
                        static_cast<std::uint32_t>(static_cast<std::int32_t>(relocation.Addend + 4)));
                    coffRelocation.Type = CoffRelocationType::Relative32;
                    break;

                case 10: // R_X86_64_32
                case 11: // R_X86_64_32S
                    if (offset + 4 > coffSection.Data.size())
                    {
                        error = "ELF relocation out of bounds in section '" + elfSection.Name + "'.";
                        return false;
                    }
                    Write32(coffSection.Data, offset,
                        static_cast<std::uint32_t>(static_cast<std::int32_t>(relocation.Addend)));
                    coffRelocation.Type = CoffRelocationType::Absolute32;
                    break;

                case 8: // R_X86_64_RELATIVE
                    // R_X86_64_RELATIVE nao tem equivalente COFF em objetos
                    // relocaveis e nao e necessaria para execucao (o PE loader
                    // resolve base relocations em tempo de carregamento).
                    break;

                default:
                    error = "unsupported ELF relocation type " +
                        std::to_string(relocation.Type) + " in section '" + elfSection.Name + "'.";
                    return false;
            }

            coffSection.Relocations.push_back(std::move(coffRelocation));
        }
    }

    CoffWriter writer;
    writer.SetMachine(CoffMachine::Amd64);
    for (CoffSection& section : coffSections)
    {
        writer.AddSection(std::move(section));
    }
    for (CoffSymbol& symbol : coffSymbols)
    {
        writer.AddSymbol(std::move(symbol));
    }

    std::string writeError;
    if (!writer.Write(coffPath, writeError))
    {
        error = writeError;
        return false;
    }

    return true;
}

} // namespace Emux
