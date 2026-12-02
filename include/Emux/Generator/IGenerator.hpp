#pragma once

#include "Emux/Core/ObjectFormat.hpp"
#include "Emux/Exir/Exir.hpp"

#include <filesystem>
#include <string_view>

namespace Emux
{

class IGenerator
{
public:
    virtual ~IGenerator() = default;

    // Gera codigo de maquina direto do modulo Exir em memoria
    virtual int GenerateModule(const Exir::Module& module, const std::filesystem::path& output) = 0;

    // Compatibilidade transitoria
    virtual int Generate(std::string_view code, const std::filesystem::path& output) = 0;

    // Nivel de otimizacao (-O0/-O1/-O2) que controla os passes de codegen.
    virtual void SetOptLevel(unsigned level) { (void)level; }

    // Formato do objeto relocavel a produzir. Os generators que emitem texto
    // NASM delegam a escolha no NasmToolchain; os que escrevem o objeto
    // diretamente (AsmJit) honram o formato aqui indicado.
    virtual void SetObjectFormat(ObjectFormat format) { (void)format; }
};

} // namespace Emux
