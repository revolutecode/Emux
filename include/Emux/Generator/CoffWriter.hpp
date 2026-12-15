#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

// Maquinas COFF suportadas pelos backends AsmJit.
enum class CoffMachine : std::uint16_t
{
    I386 = 0x014C,
    Amd64 = 0x8664
};

// Tipos de relocacao x86/x86_64 que os backends AsmJit precisam de emitir.
// O objeto relocavel COFF so transporta a referencia; quem resolve e o linker.
enum class CoffRelocationType : std::uint16_t
{
    Absolute64 = 0x0001,
    Absolute32 = 0x0002,
    Relative32 = 0x0004,
    Direct32 = 0x0006,
    I386Relative32 = 0x0014
};

struct CoffRelocation
{
    std::uint32_t Offset = 0;
    std::string Symbol;
    CoffRelocationType Type = CoffRelocationType::Relative32;
};

// Entrada da tabela de simbolos COFF. Section e 1-based: 0 significa simbolo
// indefinido (resolvido no link) e -1 seria absoluto, que nao usamos.
struct CoffSymbol
{
    std::string Name;
    std::int16_t Section = 0;
    std::uint32_t Value = 0;
    std::uint16_t Type = 0;          // 0x20 = funcao, 0 = dados
    std::uint8_t StorageClass = 2;   // 2 = externo, 3 = estatico
};

struct CoffSection
{
    std::string Name;
    std::uint32_t Characteristics = 0;
    std::vector<std::uint8_t> Data;
    std::vector<CoffRelocation> Relocations;
    // .bss: tamanho reservado sem bytes no ficheiro (PointerToRawData = 0).
    std::uint32_t VirtualSize = 0;
};

// Escritor COFF minimo para os alvos x86/x86_64. Produz objetos relocaveis
// que o gcc/ld (e o link do Windows) consomem: secoes, simbolos e relocacoes.
class CoffWriter
{
public:
    void SetMachine(CoffMachine machine) { m_Machine = machine; }

    std::size_t AddSection(CoffSection section);
    void AddSymbol(CoffSymbol symbol);
    void AddUndefinedSymbol(std::string name);

    bool HasSymbol(std::string_view name) const;

    bool Write(const std::filesystem::path& path, std::string& error) const;

private:
    CoffMachine m_Machine = CoffMachine::Amd64;
    std::vector<CoffSection> m_Sections;
    std::vector<CoffSymbol> m_Symbols;
};

} // namespace Emux
