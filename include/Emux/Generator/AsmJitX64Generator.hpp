#pragma once

#include "Emux/Generator/IGenerator.hpp"

namespace Emux
{

// Backend x86_64 baseado em AsmJit: emite codigo de maquina diretamente e
// escreve um objeto COFF relocavel. Substitui o texto NASM apenas no caminho
// `--generator asmjit`; o NASM continua a ser o default.
class AsmJitX64Generator final : public IGenerator
{
public:
    int GenerateModule(const Exir::Module& module, const std::filesystem::path& output) override;
    int Generate(std::string_view code, const std::filesystem::path& output) override;
};

} // namespace Emux
