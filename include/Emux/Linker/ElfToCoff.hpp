#pragma once

#include <filesystem>
#include <string>

namespace Emux
{

// Converte um objeto relocavel ELF64 x86_64 (por exemplo, o objeto produzido
// pelo libtcc com TCC_OUTPUT_OBJ) para COFF x86_64, o formato consumido pelas
// rotas de linker gcc e builtin no alvo PE. As relocacoes RELA sao
// transportadas para COFF com o addend embutido nos bytes da seccao. Seccoes
// de unwind/metadados geradas pelo TinyCC (.pdata/.xdata) sao ignoradas.
bool ConvertElfObjectFileToCoff(
    const std::filesystem::path& elfPath,
    const std::filesystem::path& coffPath,
    std::string& error
);

} // namespace Emux
