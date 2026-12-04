#pragma once

#include <Emux/Compiler/AST/Node.hpp>

#include <vector>

namespace Emux
{

// Uma secção [Nome] da fonte. E a identidade do módulo e o dono das suas
// declarações; reabrir a mesma secção no mesmo ficheiro acrescenta ao mesmo nó.
// O parser cria um SectionNode por secção e o Program passa a conter secções,
// não declarações soltas.
class SectionNode final : public Node
{
public:
    SectionNode(const Token& name, const SourceLocation& location)
        : Node(NodeType::Section, name, location)
    {
    }

    // 'import Nome' declarados nesta secção. A identidade é o nome exato do
    // módulo; a validação do grafo usa esta lista.
    std::vector<Token> Imports;

    // 'friend Nome' declarados nesta secção: módulos com acesso aos símbolos
    // 'local' deste módulo. A amizade é dirigida.
    std::vector<Token> Friends;
};

} // namespace Emux
