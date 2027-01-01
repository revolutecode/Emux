#pragma once

#include <Emux/Core/Arch.hpp>
#include <Emux/Core/LinkerKind.hpp>
#include <Emux/Core/ObjectFormat.hpp>
#include <Emux/Core/Subsystem.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace Emux
{

// Pedido de ligacao independente do gerador: objetos relocaveis + runtime +
// bibliotecas de import -> executavel. O gerador so produz objetos; esta
// etapa e a unica que conhece o formato final (PE/ELF) e o layout do binario.
struct LinkRequest
{
    std::vector<std::filesystem::path> Objects;
    std::filesystem::path Output;
    std::filesystem::path LogPath;
    Architecture Arch = Architecture::X86_64;
    Subsystem Subsystem = Subsystem::Console;
    std::string Entry;                 // simbolo de entrada do stub (ex.: emux_entry)
    std::vector<std::string> Libraries;
    LinkerKind Kind = LinkerKind::Builtin;
    TargetFormat Target = DefaultTargetFormat();

    bool CreateArchive = false;
    // Diretorio com os assets do TinyCC (include/ para compilar C e lib/*.def
    // para as tabelas de import PE), tipicamente <dir do emux.exe>/libs/tcc.
    std::filesystem::path TccRuntimeDir;
};

class ILinker
{
public:
    virtual ~ILinker() = default;
    virtual int Link(const LinkRequest& request) = 0;
};

// Linker proprio do Emux: le objetos COFF/ELF x86_64/x86 + runtime numerico
// embutido e escreve o executavel do alvo diretamente.
class BuiltinLinker final : public ILinker
{
public:
    int Link(const LinkRequest& request) override;
};

} // namespace Emux
