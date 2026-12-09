#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <Emux/Compiler/Diagnostics.hpp>
#include <Emux/Compiler/Semantic/SemanticSupport.hpp>

namespace Emux
{

struct Module;
struct SemanticContext;

// Agregacao de informacao entre modulos. Nao analisa corpos nem resolve
// tipos: apenas junta o grafo de imports/amigos, os tipos publicos, as
// assinaturas exportadas e a visibilidade. A analise de cada modulo pertence
// ao SemanticAnalyzer.
namespace ModuleAnalyzer
{

// Le as seccoes dos ASTs e valida imports/amigos.
void ValidateModuleGraph(
    const std::vector<Module>& modules,
    ModuleDependencyGraph& graph,
    Diagnostics& diagnostics
);

// Preenche o SemanticContext base de cada modulo (nome, imports, amigos,
// tipos embutidos e escopos) e inverte as relacoes de amizade.
void InitModuleSemantics(
    std::vector<Module>& modules,
    const ModuleDependencyGraph& graph,
    std::uint32_t pointerBits
);

// Reune aliases, enums, structs e tipos resolvidos no contexto do projeto.
void CollectTypesAndScopes(
    const std::vector<Module>& modules,
    SemanticContext& projectInterface,
    Diagnostics& diagnostics
);

// Distribui o contexto do projeto pelos modulos, respeitando visibilidade.
void DistributeTypesAndScopes(
    std::vector<Module>& modules,
    const SemanticContext& projectInterface
);

// Classifica tipos/funcoes/variaveis como publicos ou privados e propaga os
// privados aos modulos amigos.
void ConfigureTypeVisibility(std::vector<Module>& modules);
void ConfigureValueVisibility(std::vector<Module>& modules);

// Reune os simbolos exportados no contexto do projeto.
void CollectModuleExports(
    const Module& module,
    SemanticContext& projectInterface,
    std::unordered_map<std::string, std::string>& symbolOwner,
    Diagnostics& diagnostics
);

// Distribui os simbolos exportados pelos modulos que os podem ver.
void DistributeExportsToModules(
    std::vector<Module>& modules,
    const SemanticContext& projectInterface
);

// Depois dos corpos: valida chamadas pendentes e a assinatura da entrada.
void ValidateModuleCalls(const SemanticContext& semantic, Diagnostics& diagnostics);
void ValidateProjectSemantic(SemanticContext& semantic, Diagnostics& diagnostics);

// Orquestra a analise semantica completa de um projeto multi-modulo:
// validacao do grafo de modulos, propagacao de tipos e escopos, registo de
// declaracoes, distribuicao de exportacoes, analise dos corpos e
// instanciacao de templates.
bool AnalyzeProject(
    std::vector<Module>& modules,
    SemanticContext& projectInterface,
    Diagnostics& diagnostics,
    std::uint32_t pointerBits = 64,
    bool requireEntryPoint = true
);

} // namespace ModuleAnalyzer

} // namespace Emux
