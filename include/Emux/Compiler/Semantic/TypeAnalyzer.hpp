#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Emux/Compiler/SourceLocation.hpp"
#include "Emux/Compiler/Semantic/ComptimeResolver.hpp"
#include "Emux/Compiler/Semantic/StructLayout.hpp"
#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Compiler/Semantic/TypeContext.hpp"
#include "Emux/Compiler/Semantic/TypeExpression.hpp"

namespace Emux
{

class BigInt;
class Diagnostics;
struct Module;
struct Node;
struct SemanticContext;
struct DeclarationNode;
struct StructNode;
class SemanticAnalyzer;
struct TemplateAnalysisWorld;

// Primeira passagem de analise de tipos, por modulo. Reconhece os tipos
// obvios (primitivos, ponteiros, arrays de tamanho literal) e **resolve
// completamente** as expressoes de tipo que nao dependem de comptime:
// nomes (usings, structs, enums, templates ja conhecidos), ponteiros,
// arrays com tamanho literal, AnyWidth que possa ser inferido do contexto.
// Expressoes que precisam de comptime (typeof, alternate, conditional,
// where, constraints, arrays com tamanho expressao) sao registradas e
// resolvidas depois pelo ComptimeResolver/TypeAnalyzer(2).
class TypeAnalyzer
{
public:
    // Contexto para resolucao de nomes (usings, structs, enums, templates).
    struct ResolveContext
    {
        // Resolve um nome para o seu tipo (using, struct, enum, template).
        // Deve ser fornecido pelo modulo (via TypeContext/SemanticContext).
        using ResolveNameFn = std::function<std::optional<Type>(std::string_view)>;
        ResolveNameFn ResolveName;

        // Largura do ponteiro do target.
        std::uint32_t PointerBits = 64;

        // Larguras ja inferidas para classes i/u/f/q/b (para templates implicitos).
        const std::unordered_map<char, Type>* InferredWidths = nullptr;
    };

    // Primeira passagem: percorre o modulo, regista todas as expressoes de tipo
    // no TypeContext e resolve as que nao precisam de comptime.
    // Nao emite diagnosticos; nomes desconhecidos ficam diferidos.
    static void AnalyzeAll(std::vector<Module>& modules, std::uint32_t pointerBits);
    static void AnalyzeModule(Module& module, std::uint32_t pointerBits);

    // Segunda passagem: resolve as expressoes diferidas no TypeContext usando
    // informacoes ja disponiveis (apos ComptimeResolver). Deve ser chamada
    // depois que o ComptimeResolver processou condições e inferiu larguras.
    static void ResolveDeferred(std::vector<Module>& modules);

    // Resolve uma TypeExpression completa. Usa o ResolveContext para nomes.
    // Devolve nullopt se a expressao precisar de comptime (typeof, alternate
    // onde ambos os lados falham, conditional/where/constraint com condicao
    // indeterminada, AnyWidth sem inferencia, array com tamanho expressao).
    static std::optional<Type> ResolveTypeExpression(
        const TypeExpression& expr,
        const ResolveContext& ctx
    );

    // Verifica se um tipo concreto casa com um padrao (AnyWidth, Alternate,
    // ou nome que expande para padrao via ResolveTypePattern).
    static bool MatchesTypePattern(
        const Type& concrete,
        const TypeExpression& pattern,
        const ResolveContext& ctx
    );

    // --- Estado de inferencia de larguras (i(auto)/u(auto)/etc.) ----------

    // Construtor com acesso ao contexto semantico e diagnosticos.
    TypeAnalyzer(
        SemanticContext& semantic,
        Diagnostics& diagnostics,
        std::uint32_t pointerBits = 64,
        TypeContext* types = nullptr,
        class Program* program = nullptr);

    // Regista as structs do modulo e calcula os layouts dos campos.
    void RegisterStructs(class Program& program);
    void ComputeStructLayout(StructNode& node);

    // Atribui um tipo concreto a uma diferida (Deferred). Usado no ponto de
    // uso para resolver i(auto)/u(auto)/etc. individualmente por expressao.
    void UnifyDeferredType(SourceLocation loc, const Type& concrete);

    // Unifica uma ocorrencia i(auto)/u(auto)/etc. com um literal, escolhendo
    // a classe e a largura exatas a partir do valor.
    bool UnifyDeferredWithLiteral(
        SourceLocation loc,
        const std::string& pattern,
        const BigInt& value);

    // --- Resolucao de tipos ----------------------------------------------

    std::optional<Type> ResolveType(
        std::string_view text,
        const std::string& scope,
        std::optional<SourceLocation> loc = std::nullopt,
        std::function<std::optional<Type>(std::string_view)> evaluateTypeof = {});

    std::optional<Type> ResolveAlias(
        const std::string& key,
        int depth,
        std::optional<SourceLocation> useLoc = std::nullopt
    );

    std::optional<Type> ResolveNamedType(
        std::string_view name,
        const std::string& scope,
        std::optional<SourceLocation> useLoc = std::nullopt
    );
    std::optional<Type> ResolveTypeExpressionWithWidths(
        const TypeExpression& expr,
        const ComptimeResolver::Context& ctx);

    // Substitui tipos diferidos dentro de um tipo pelos tipos concretos
    // ja unificados (ou devolve inalterado se nao houver diferidos).
    Type ResolveDeferredTypes(const Type& type) const;

    // Se o tipo for Deferred (ou um using que o embrulha), unifica-o com
    // o tipo concreto `hint` e devolve o tipo resolvido.
    Type ResolveDeferredWithHint(const Type& type, const Type& hint, Node* node = nullptr);

    // Consulta se ha diferidos pendentes (para a passagem final de erro).
    bool HasPendingDeferred() const { return !m_PendingDeferred.empty(); }
    const std::unordered_set<SourceLocation>& PendingDeferred() const
    {
        return m_PendingDeferred;
    }

    // Cria um Contexto de ComptimeResolver para uso em resolucao de tipos.
    // `evaluateTypeof` e `analyzeNodeType` sao callbacks para analise de AST
    // (fornecidos por SemanticAnalyzer).
    ComptimeResolver::Context MakeComptimeContext(
        std::string_view scopePrefix,
        std::function<std::optional<Type>(std::string_view)> evaluateTypeof = {},
        std::function<std::optional<Type>(const Node*)> analyzeNodeType = {}
    );

    // Acesso ao estado de inferencia (usado por SemanticAnalyzer durante a
    // transicao de delegacao).
    auto& DeferredWidths() { return m_DeferredWidths; }
    const auto& DeferredWidths() const { return m_DeferredWidths; }
    auto& DeferredDeclNodes() { return m_DeferredDeclNodes; }
    auto& ImplicitWidthParams() { return m_ImplicitWidthParams; }
    auto& ResolvingAliases() { return m_ResolvingAliases; }
    auto& TemplateTypeParams() { return m_TemplateTypeParams; }
    const auto& TemplateTypeParams() const { return m_TemplateTypeParams; }
    auto& PendingDeferredMutable() { return m_PendingDeferred; }

    // Acesso a nos de struct registados (usado por SemanticAnalyzer para metodos genericos).
    StructNode* FindStructNode(const std::string& name) const
    {
        auto it = m_StructNodes.find(name);
        return it != m_StructNodes.end() ? it->second : nullptr;
    }

    ResolveContext MakeTypeResolverContext(std::string_view scopePrefix);

    // Atribui o mundo de templates partilhado (encaminhado por SemanticAnalyzer).
    void SetTemplateWorld(TemplateAnalysisWorld* world)
    {
        m_World = world;
    }

    // Instancia um template de struct generico (public para SemanticAnalyzer delegar).
    std::optional<Type> InstantiateStructTemplate(
        std::string_view baseName,
        std::string_view argsText,
        const std::string& scope,
        std::optional<SourceLocation> loc = std::nullopt,
        std::function<std::optional<Type>(std::string_view)> evaluateTypeof = {}
    );

    SemanticContext& m_Semantic;
    Diagnostics& m_Diagnostics;
    std::uint32_t m_PointerBits = 64;
    TypeContext* m_Types = nullptr;
    class Program* m_Program = nullptr;

    // Estado de inferencia (deferidas) para i(auto)/u(auto)/etc.
    std::unordered_map<SourceLocation, std::optional<Type>> m_DeferredWidths;
    std::unordered_set<SourceLocation> m_PendingDeferred;
    std::vector<DeclarationNode*> m_DeferredDeclNodes;
    std::unordered_map<char, Type> m_ImplicitWidthParams;
    std::unordered_set<std::string> m_ResolvingAliases;
    std::unordered_map<std::string, Type> m_TemplateTypeParams;
    std::unordered_map<std::string, StructNode*> m_StructNodes;
    std::unordered_map<std::string, StructNode*> m_StructTemplates;
    std::vector<std::unique_ptr<StructNode>> m_InstantiatedStructNodes;
    std::unordered_set<std::string> m_ComputingStructs;
    TemplateAnalysisWorld* m_World = nullptr;
};

} // namespace Emux

