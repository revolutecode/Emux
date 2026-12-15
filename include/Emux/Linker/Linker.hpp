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
    LinkerKind Kind = LinkerKind::Gcc;
    TargetFormat Target = DefaultTargetFormat();

    bool CreateArchive = false;
    // Diretorio com os assets do TinyCC (include/, lib/*.def, alloca.S),
    // tipicamente <dir do emux.exe>/libs/tcc.
    std::filesystem::path TccRuntimeDir;

    // Código C (em formato de string) para compilar via libtcc e linkar
    // no executável. Cada string é um bloco de código C completo.
    std::vector<std::string> CCode;

    // Diretorios de include para a compilacao do codigo C pelo libtcc.
    std::vector<std::filesystem::path> IncludeDirs;
};

class ILinker
{
public:
    virtual ~ILinker() = default;
    virtual int Link(const LinkRequest& request) = 0;
};

// Implementacao atual: invoca o gcc como driver de ligacao.
class GccLinker final : public ILinker
{
public:
    int Link(const LinkRequest& request) override;
};

// Linker integrado baseado no libtcc. Le objetos ELF relocaveis (o formato
// interno do TinyCC, mesmo quando o alvo e PE) e escreve o executavel do alvo
// nativo. Nesta fase cobre PE x86_64.
class TccLinker final : public ILinker
{
public:
    int Link(const LinkRequest& request) override;
};

// Linker proprio do Emux (fase 5 da ideia 9): le objetos COFF x86_64 + runtime
// numerico embutido e escreve o executavel PE32+ diretamente, sem gcc nem libtcc.
class BuiltinLinker final : public ILinker
{
public:
    int Link(const LinkRequest& request) override;
};

} // namespace Emux
