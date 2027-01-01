#pragma once

#include "Emux/Generator/IGenerator.hpp"

namespace Emux
{

// Backend x86_64 baseado em AsmJit: emite codigo de maquina diretamente e
// escreve um objeto relocavel COFF (alvo PE) ou ELF (alvo ELF), consumido
// pelo BuiltinLinker.
class AsmJitX64Generator final : public IGenerator
{
public:
    int GenerateModule(const Exir::Ir& module, const std::filesystem::path& output) override;
    int Generate(std::string_view code, const std::filesystem::path& output) override;

    void SetObjectFormat(ObjectFormat format) override { m_ObjectFormat = format; }

private:
    ObjectFormat m_ObjectFormat = ObjectFormat::Coff;
};

} // namespace Emux
