#pragma once

#include "Emux/Core/ObjectFormat.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace Emux
{

// Compila um ou mais blocos de codigo C (na mesma unidade TinyCC) para um
// objeto relocavel ELF usando libtcc com TCC_OUTPUT_OBJ. O libtcc apenas gera
// o objeto relocavel e o BuiltinLinker liga-o aos restantes objetos. O alvo
// escolhe a ABI do objeto: Win64 (COFF/PE) ou SysV (ELF).
bool CompileCToObjectFile(
    const std::vector<std::string>& codeBlocks,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& outputPath,
    const std::filesystem::path& tccRuntimeDir,
    TargetFormat target,
    std::string* outError = nullptr
);

// Pre-processa um arquivo C/header usando libtcc (TCC_OUTPUT_PREPROCESS),
// expandindo macros (#define), condicionais (#ifdef) e #include.
bool PreprocessCFile(
    const std::filesystem::path& sourcePath,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& tccRuntimeDir,
    TargetFormat target,
    std::string& outPreprocessed,
    std::string* outError = nullptr
);

} // namespace Emux
