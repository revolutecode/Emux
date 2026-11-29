#pragma once

#include <Emux/Compiler/CompilerContext.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Exir/Exir.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Emux
{

// Representa uma unidade de compilacao ao longo de todas as fases do pipeline:
// frontend -> semantica -> otimizacao AST -> lowering -> otimizacao Exir -> codegen.
struct BuildModule
{
    std::filesystem::path Path;
    std::string Key;
    std::string Name;
    std::string Id;

    CompilerContext Context;
    SemanticContext Semantic;

    std::string SourceHash;
    std::string DependenciesHash;
    std::string CacheKey;

    std::unique_ptr<Exir::Module> ExirModule;
    std::string Ir;
    std::vector<std::uint8_t> Object;

    std::filesystem::path EmoPath;
    std::filesystem::path AsmPath;
    std::filesystem::path ObjPath;
    std::filesystem::path LogPath;

    bool FromCache = false;
};

} // namespace Emux
