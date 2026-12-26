#pragma once

#include "Emux/Compiler/SourceLocation.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Emux
{

// Declaração de função extraída de um arquivo de linguagem externa.
// Os tipos são mantidos na forma original da linguagem (ex.: "int", "char*")
// e devem ser convertidos com ITranslator::MapTypeToEmux.
struct TranslatedFunction
{
    std::string Name;
    std::string ReturnType;
    std::vector<std::string> ParameterTypes;
    std::vector<std::string> ParameterNames;
    bool IsVariadic = false;
    SourceLocation Location;
};

// Declaração de struct/union extraída de um arquivo externo.
struct TranslatedStruct
{
    std::string Name;
    std::vector<std::pair<std::string, std::string>> Fields;
    SourceLocation Location;
};

// Declaração de typedef extraída de um arquivo externo.
struct TranslatedTypedef
{
    std::string Alias;
    std::string TargetType;
    SourceLocation Location;
};

// Declaração de enum extraída de um arquivo externo.
struct TranslatedEnum
{
    std::string Name;
    std::vector<std::pair<std::string, std::optional<std::int64_t>>> Elements;
    SourceLocation Location;
};

// Resultado da tradução de um arquivo-fonte (C, C++, etc.) para a
// representação intermediária do Emux.
struct TranslationResult
{
    std::string SourceName;
    std::filesystem::path SourcePath;
    std::vector<TranslatedFunction> Functions;
    std::vector<TranslatedStruct> Structs;
    std::vector<TranslatedTypedef> Typedefs;
    std::vector<TranslatedEnum> Enums;
    std::vector<std::string> Includes;
};

// Interface para tradutores de linguagens externas (C, C++, etc.) para o
// pipeline do Emux. Cada tradutor é responsável por:
//   - Ler e parsear arquivos fonte da linguagem correspondente
//   - Extrair declarações de funções, structs, typedefs e enums
//   - Mapear tipos da linguagem fonte para tipos Emux
//
// O ITranslator não gera código Exir diretamente; ele produz uma
// representação intermediária (TranslationResult) que o CompilerDriver usa
// para registrar símbolos na Tabela de Símbolos Unificada e gerar as
// chamadas Exir apropriadas.
class ITranslator
{
public:
    virtual ~ITranslator() = default;

    // Nome do idioma tratado por este tradutor (ex.: "C", "C++").
    virtual std::string LanguageName() const = 0;

    // Extensões de arquivo tratadas (ex.: {".c", ".h"}).
    virtual std::vector<std::string> FileExtensions() const = 0;

    // Traduz um arquivo fonte. Devolve nullopt em caso de erro (com mensagem
    // em outError).
    virtual std::optional<TranslationResult> Translate(
        const std::filesystem::path& sourcePath,
        std::string* outError = nullptr) = 0;

    // Traduz o conteúdo de uma string. Utilizado para testes e para conteúdo
    // já em memória.
    virtual std::optional<TranslationResult> TranslateString(
        std::string_view sourceContent,
        std::string_view sourceName,
        std::string* outError = nullptr) = 0;

    // Mapeia um tipo da linguagem fonte para um tipo Emux (ex.: "int" -> "i32").
    // Devolve nullopt se o tipo não for reconhecido.
    virtual std::optional<std::string> MapTypeToEmux(std::string_view sourceType) const = 0;

    // Indica se o tradutor está disponível (ex.: bibliotecas necessárias
    // instaladas).
    virtual bool IsAvailable() const = 0;
};

} // namespace Emux
