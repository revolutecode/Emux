#pragma once

#include "Emux/Compiler/AST/Node.hpp"
#include "Emux/Compiler/Semantic/SemanticContext.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace Emux
{

class Program;

// Etapa de transformacoes gerais sobre a AST, entre a analise semantica e o
// IRBuilder. O nome fixa o alvo (AST) e o alcance: so entram aqui passes
// independentes do backend.
//
//  - Folding/compile-time resolution: propaga FoldedValue por expressoes que
//    a semantica deixou em aberto e resolve referencias a elementos de enum.
//  - DCE: remove statements de expressao sem efeitos observaveis.
//  - Poda de imports: remove imports que nenhum ramo do modulo chama.
//
// As optimizacoes especificas de arquitetura (peephole de instrucoes, escolha
// de registos, etc.) continuam a pertencer a cada gerador.
class AstOptimizer
{
public:
    AstOptimizer(Program& program, SemanticContext& semantic);

    // Nivel 0 nao faz nada (preserva -O0); 1+ corre os passes gerais.
    void Run(int level);

private:
    void Fold(Node& node);
    std::optional<BigInt> Evaluate(const Node& node) const;

    void OptimizeNode(Node& node);
    void OptimizeStatements(std::vector<NodePtr>& statements);
    void PruneUnusedImports();

    static bool IsRemovableExpression(const Node& node);
    static bool IsSideEffectFree(const Node& node);
    static void CollectCalls(const Node& node, std::unordered_set<std::string>& calls);
    static std::string ReplaceDoublePoints(std::string text);

    Program& m_Program;
    SemanticContext& m_Semantic;
};

} // namespace Emux
