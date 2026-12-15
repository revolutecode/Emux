#pragma once

#include "Emux/Compiler/Semantic/ITranslator.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

// Tradutor de código C para a representação intermediária do Emux.
// Faz análise léxica e sintática real do código C (sem regex) para extrair
// declarações de funções, structs, typedefs e enums.
//
// Suporta:
//   - Protótipos e definições de funções;
//   - Structs e unions (com campos);
//   - Typedefs e enums;
//   - Comentários de linha (//) e de bloco (/* */);
//   - Diretivas do preprocessador são ignoradas; #include é registrado em
//     TranslationResult::Includes para rastreamento de dependências.
class CTranslator final : public ITranslator
{
public:
    CTranslator();

    std::string LanguageName() const override;
    std::vector<std::string> FileExtensions() const override;

    std::optional<TranslationResult> Translate(
        const std::filesystem::path& sourcePath,
        std::string* outError = nullptr) override;

    std::optional<TranslationResult> TranslateString(
        std::string_view sourceContent,
        std::string_view sourceName,
        std::string* outError = nullptr) override;

    std::optional<std::string> MapTypeToEmux(std::string_view sourceType) const override;

    bool IsAvailable() const override;
};

} // namespace Emux
