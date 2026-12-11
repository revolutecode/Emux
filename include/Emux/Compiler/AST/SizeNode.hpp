#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/Token.hpp>
#include <memory>

namespace Emux
{

// bytesof(Type) ou bytesof(expr). O parser preenche Type quando o conteudo dos
// parenteses tem forma de tipo; caso contrario guarda a expressao em Children[0].
// A analise semantica resolve a largura e preenche FoldedValue com o numero de
// bytes, pelo que o lowering nunca precisa de descer ao no.
class SizeNode final : public Node
{
public:
    explicit SizeNode(
        const SourceLocation& location,
        std::unique_ptr<Node> operand = nullptr
    )
        : Node(NodeType::Size, location)
    {
        if (operand) Children.push_back(std::move(operand));
    }

    // Texto do tipo quando a forma e bytesof(Type)/bitsof(Type); vazio na forma de expressao.
    Token Type;
    bool IsBitsof = false;
};

} // namespace Emux
