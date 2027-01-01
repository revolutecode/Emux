#pragma once

#include "Emux/Core/Arch.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

// Tipos de relocacao x86/x86_64 que o backend AsmJit precisa de emitir. O
// objeto ELF relocavel so transporta a referencia; quem resolve e o linker.
// Em ELF64 o absoluto e R_X86_64_64 (8 bytes) e o relativo R_X86_64_PC32; em
// ELF32 sao R_386_32 (4 bytes) e R_386_PC32. Os valores numericos coincidem.
enum class ElfRelocationType : std::uint32_t
{
    Absolute = 1,     // R_X86_64_64 / R_386_32
    PcRelative32 = 2  // R_X86_64_PC32 / R_386_PC32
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

// Escritor ELF relocavel minimo para x86 (ELF32) e x86_64 (ELF64). Produz
// objetos ET_REL consumidos pelo BuiltinLinker: ELF64 usa SHT_RELA e
// R_X86_64_64/R_X86_64_PC32; ELF32 usa SHT_REL com addend nos dados e
// R_386_32/R_386_PC32.
class ElfWriter
{
public:
    explicit ElfWriter(Architecture arch = Architecture::X86_64);

    void AddSection(ElfSection section);
    void AddSymbol(ElfSymbol symbol);
    void AddUndefinedSymbol(std::string name);

    bool HasSymbol(std::string_view name) const;

    bool Write(const std::filesystem::path& path, std::string& error) const;

private:
    Architecture m_Arch = Architecture::X86_64;
    std::vector<ElfSection> m_Sections;
    std::vector<ElfSymbol> m_Symbols;
};

} // namespace Emux
