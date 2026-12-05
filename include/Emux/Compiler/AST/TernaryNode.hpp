#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/Token.hpp>

namespace Emux
{

// Operador ternario: cond ? trueValue : falseValue.
// Tem 3 filhos: [0] condicao, [1] valor verdadeiro, [2] valor falso.
class TernaryNode final : public Node
{
public:
    TernaryNode(
        std::unique_ptr<Node> condition,
        std::unique_ptr<Node> trueValue,
        std::unique_ptr<Node> falseValue,
        const SourceLocation& location
    ):
        Node(NodeType::Ternary, {}, location)
    {
        if (condition) Children.push_back(std::move(condition));
        if (trueValue) Children.push_back(std::move(trueValue));
        if (falseValue) Children.push_back(std::move(falseValue));
    }
};

} // namespace Emux
