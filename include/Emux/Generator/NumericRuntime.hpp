#pragma once

#include <filesystem>
#include <string>

namespace Emux
{

// Runtime em C que implementa float e ponto fixo de largura arbitrária. O
// código é embebido no emux e compilado com o gcc do utilizador no momento do
// link; o objeto resultante é reutilizado enquanto a fonte não mudar.
std::string NumericRuntimeKey();

bool PrepareNumericRuntime(
    const std::filesystem::path& directory,
    std::filesystem::path& objectPath,
    const std::filesystem::path& logPath
);

} // namespace Emux