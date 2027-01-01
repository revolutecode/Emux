#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

// Tipos de relocacao x86_64 que o backend AsmJit precisa de emitir. O objeto
// ELF relocavel so transporta a referencia; quem resolve e o linker.
enum class ElfRelocationType : std::uint32_t
{
    Absolute64 = 1,   // R_X86_64_64
    PcRelative32 = 2  // R_X86_64_PC32
};

struct ElfRelocation
{
    std::uint32_t Offset = 0;
    std::string Symbol;
    ElfRelocationType Type = ElfRelocationType::PcRelative32;
};

// Entrada da tabela de simbolos ELF. Section e 1-based na ordem de AddSection;
// 0 significa simbolo indefinido (resolvido no link).
struct ElfSymbol
{
    std::string Name;
    std::uint32_t Section = 0;
    std::uint32_t Value = 0;
    bool IsFunction = false;
    bool IsExported = true;
};

struct ElfSection
{
    std::string Name;
    std::vector<std::uint8_t> Data;
    // .bss: tamanho reservado sem bytes no ficheiro (SHT_NOBITS).
    std::uint32_t VirtualSize = 0;
    std::vector<ElfRelocation> Relocations;
};

// Escritor ELF64 relocavel minimo para o alvo x86_64. Produz objetos
// consumidos pelo BuiltinLinker (SHT_RELA, symtab/strtab e relocacoes
// R_X86_64_64/PC32).
class ElfWriter
{
public:
    void AddSection(ElfSection section);
    void AddSymbol(ElfSymbol symbol);
    void AddUndefinedSymbol(std::string name);

    bool HasSymbol(std::string_view name) const;

    bool Write(const std::filesystem::path& path, std::string& error) const;

private:
    std::vector<ElfSection> m_Sections;
    std::vector<ElfSymbol> m_Symbols;
};

} // namespace Emux
