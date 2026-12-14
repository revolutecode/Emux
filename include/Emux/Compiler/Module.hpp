#pragma once

#include <Emux/Compiler/FrontendContext.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Compiler/Semantic/TypeContext.hpp>
#include <Emux/Exir/Exir.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Emux
{

// Unidade de compilacao unica ao longo de todo o pipeline:
// frontend -> semantica -> lowering -> otimizacao Exir -> codegen -> link.
// A IR vive aqui por valor; o Lowering escreve diretamente em Module::Ir.
struct Module
{
    // Identidade do modulo.
    std::filesystem::path Path;
    std::string Key;
    std::string Name;
    std::string Id;

    // Frontend: fontes, tokens, AST e escopos locais ao ficheiro.
    FrontendContext Frontend;

    // Tipos classificados pela primeira passagem do TypeAnalyzer (por modulo).
    TypeContext Types;

    // Tabelas semanticas do modulo.
    SemanticContext Semantic;

    // IR tipada do modulo e a sua forma textual (cache e sidecar .exir).
    Exir::Ir Ir;
    std::string IrText;

    // Objeto relocavel produzido pelo generator.
    std::vector<std::uint8_t> Object;

    // Chaves de cache.
    std::string SourceHash;
    std::string DependenciesHash;
    std::string InterfaceHash;
    std::string FriendInterfaceHash;
    std::string CacheKey;

    // Caminhos dos artefactos de build.
    std::filesystem::path EmoPath;
    std::filesystem::path AsmPath;
    std::filesystem::path ObjPath;
    std::filesystem::path LogPath;

    bool FromCache = false;

    // Código C lido de headers via cimport, para ser compilado pelo libtcc
    // e linkado no executável final.
    std::vector<std::string> CCode;
};

} // namespace Emux
