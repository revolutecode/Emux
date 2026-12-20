#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/SourceLocation.hpp>
#include <memory>
#include <optional>

namespace Emux
{

// base[índice]: acesso por índice.
// Num bloco b o índice é um offset de byte (resultado u8); num ponteiro T*
// o índice escala por bytesof(T) e o resultado é T. Children[0] é a base,
// Children[1] o índice.
class IndexNode final : public Node
{
public:
    IndexNode(
        std::unique_ptr<Node> base,
        std::unique_ptr<Node> index,
        const SourceLocation& location
    )
        : Node(NodeType::Index, location)
    {
        Children.push_back(std::move(base));
        Children.push_back(std::move(index));
    }

    // Largura explicita da indexacao por bit ('b[indice...u7]'): quando
    // presente, o indice conta elementos dessa largura a partir do bit 0 do
    // buffer e o acesso le ou escreve Bits bits.
    std::optional<Token> BitType;
};

}
