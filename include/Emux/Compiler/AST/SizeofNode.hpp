#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/Token.hpp>
#include <memory>

namespace Emux
{

// sizeof(Type) ou sizeof(expr). O parser preenche Type quando o conteudo dos
// parenteses tem forma de tipo; caso contrario guarda a expressao em Children[0].
// A analise semantica resolve a largura e preenche FoldedValue com o numero de
// bytes, pelo que o lowering nunca precisa de descer ao no.
class SizeofNode final : public Node
{
public:
    explicit SizeofNode(
        const SourceLocation& location,
        std::unique_ptr<Node> operand = nullptr
    )
        : Node(NodeType::Sizeof, location)
    {
        if (operand) Children.push_back(std::move(operand));
    }

    // Texto do tipo quando a forma e sizeof(Type); vazio na forma de expressao.
    Token Type;
};

} // namespace Emux
