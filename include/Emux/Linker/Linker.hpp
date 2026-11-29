#pragma once

#include <Emux/Core/Arch.hpp>
#include <Emux/Core/Subsystem.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace Emux
{

// Pedido de ligacao independente do gerador: objetos relocaveis + runtime +
// bibliotecas de import -> executavel. O gerador so produz objetos; esta
// etapa e a unica que conhece o formato final (PE/ELF) e as ferramentas de link.
struct LinkRequest
{
    std::vector<std::filesystem::path> Objects;
    std::filesystem::path Output;
    std::filesystem::path LogPath;
    Architecture Arch = Architecture::X86_64;
    Subsystem Subsystem = Subsystem::Console;
    std::string Entry;                 // simbolo de entrada do stub (ex.: emux_entry)
    std::vector<std::string> Libraries;
};

class ILinker
{
public:
    virtual ~ILinker() = default;
    virtual int Link(const LinkRequest& request) = 0;
};

// Implementacao atual: invoca o gcc como driver de ligacao. A etapa TinyCC
// (libtcc) entra por tras desta interface, sem alterar o CompilerDriver.
class GccLinker final : public ILinker
{
public:
    int Link(const LinkRequest& request) override;
};

} // namespace Emux
