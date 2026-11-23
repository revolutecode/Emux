#pragma once

#include "Emux/Compiler/AST/Node.hpp"
#include "Emux/Compiler/Semantic/SemanticContext.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

class Program;
class FunctionNode;

// Etapa de transformacoes gerais sobre a AST, entre a analise semantica e o
// IRBuilder. O nome fixa o alvo (AST) e o alcance: so entram aqui passes
// independentes do backend.
//
//  - Folding/compile-time resolution: propaga FoldedValue por expressoes que
//    a semantica deixou em aberto e resolve referencias a elementos de enum.
//  - Inlining: substitui chamadas a funcoes simples/single-return pelos seus
//    corpos com substituicao de parametros por argumentos.
//  - DCE: remove statements de expressao sem efeitos observaveis, codigo
//    inalcancavel apos retornos/saltos, e ramos/loops constantes mortos.
//  - Eliminacao de instrucoes inuteis: auto-atribuicoes (x = x) e declaracoes
//    de variaveis locais mortas sem efeitos.
//  - Poda de funcoes e imports mortos: remove funcoes locais privadas e
//    imports nativos nao alcancados pela raiz de execucao.
class AstOptimizer
{
public:
    AstOptimizer(Program& program, SemanticContext& semantic);

    // Nivel 0 nao faz nada (preserva -O0); 1+ corre os passes gerais.
    void Run(int level);

private:
    void Fold(Node& node);
    std::optional<BigInt> Evaluate(const Node& node) const;

    void OptimizeNode(Node& node, const std::string& currentFunction = "");
    void OptimizeStatements(std::vector<NodePtr>& statements, const std::string& currentFunction = "");
    void EliminateDeadCode(std::vector<NodePtr>& statements);

    void InlineInFunction(FunctionNode& function);
    void InlineInNode(NodePtr& node, const std::string& currentFunction, int depth);
    bool TryInlineCall(NodePtr& node, const std::string& currentFunction, int depth);
    FunctionNode* FindFunctionNode(const std::string& name, const std::string& currentFunction) const;
    NodePtr CloneSubtree(
        const Node& node,
        const std::unordered_map<std::string, const Node*>& paramMap) const;

    void PruneDeadFunctions();
    void PruneUnusedImports();

    static bool IsRemovableExpression(const Node& node);
    bool IsSideEffectFree(const Node& node) const;
    static std::string ReplaceDoublePoints(std::string text);

    Program& m_Program;
    SemanticContext& m_Semantic;
};

} // namespace Emux
