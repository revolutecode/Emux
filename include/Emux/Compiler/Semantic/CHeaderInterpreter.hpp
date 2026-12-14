#pragma once

#include "Emux/Compiler/SourceLocation.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

// Declaração de função extraída de um header C.
struct CFunctionDecl
{
    std::string Name;
    std::string ReturnType;  // ex.: "int", "void", "double", "char*"
    std::vector<std::string> ParameterTypes;  // ex.: {"int", "int"}
    std::vector<std::string> ParameterNames;
    SourceLocation Location;
};

// Declaração de struct extraída de um header C.
struct CStructDecl
{
    std::string Name;
    // Campo: nome -> tipo C
    std::vector<std::pair<std::string, std::string>> Fields;
    SourceLocation Location;
};

// Declaração de typedef extraída de um header C.
struct CTypedefDecl
{
    std::string Alias;
    std::string TargetType;
    SourceLocation Location;
};

// Declaração de enum extraída de um header C.
struct CEnumDecl
{
    std::string Name;
    // Elemento: nome -> valor (opcional)
    std::vector<std::pair<std::string, std::optional<std::int64_t>>> Elements;
    SourceLocation Location;
};

// Resultado da interpretação de um header C.
struct CHeaderInterpretation
{
    std::string HeaderName;
    std::filesystem::path HeaderPath;
    std::vector<CFunctionDecl> Functions;
    std::vector<CStructDecl> Structs;
    std::vector<CTypedefDecl> Typedefs;
    std::vector<CEnumDecl> Enums;
};

// Interpreta headers C e gera declarações que podem ser usadas pelo Emux.
// Usa um parser C real (não regex) para extrair declarações de funções,
// structs, typedefs e enums.
class CHeaderInterpreter
{
public:
    CHeaderInterpreter();

    // Interpreta um arquivo header C.
    // Devolve nullopt em caso de erro (com mensagem em outError).
    std::optional<CHeaderInterpretation> Interpret(
        const std::filesystem::path& headerPath,
        std::string* outError = nullptr);

    // Interpreta o conteúdo de um header C a partir de uma string.
    std::optional<CHeaderInterpretation> InterpretString(
        std::string_view headerContent,
        std::string_view headerName,
        std::string* outError = nullptr);

    // Adiciona um caminho de include para resolver #include dentro dos headers.
    void AddIncludePath(std::filesystem::path path);

    // Mapeia um tipo C para um tipo Emux/Exir.
    // Devolve nullopt se o tipo não for reconhecido.
    static std::optional<std::string> MapCTypeToEmux(std::string_view cType);

private:
    std::vector<std::filesystem::path> m_IncludePaths;
    std::unordered_set<std::string> m_InterpretedHeaders;  // evita recursão infinita
};

} // namespace Emux
