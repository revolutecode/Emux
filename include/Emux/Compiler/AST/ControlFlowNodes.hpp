#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AST/NodePtr.hpp>
#include <Emux/Compiler/SourceLocation.hpp>
#include <optional>
#include <vector>

namespace Emux
{

// Corpo '{ ... }'. Um bloco e um no normal: os statements ficam em
// Statements, e os walkers que precisam de ver para dentro dos corpos tratam
// os nos de controlo explicitamente.
class BlockNode final : public Node
{
public:
    explicit BlockNode(const SourceLocation& location)
        : Node(NodeType::Block, location)
    {
    }

    std::vector<NodePtr> Statements;
};

class IfNode final : public Node
{
public:
    explicit IfNode(const SourceLocation& location)
        : Node(NodeType::If, location)
    {
    }

    NodePtr Condition;
    NodePtr Then; // BlockNode
    NodePtr Else; // BlockNode, ou nulo quando nao ha 'else'
    // Preenchido quando o 'if' tem condicao de compilacao sobre tipos: so o
    // ramo escolhido e analisado e baixado para EXIR.
    std::optional<bool> ComptimeTaken;
};

class WhileNode final : public Node
{
public:
    explicit WhileNode(const SourceLocation& location)
        : Node(NodeType::While, location)
    {
    }

    NodePtr Condition;
    NodePtr Body; // BlockNode
};

class ForNode final : public Node
{
public:
    explicit ForNode(const SourceLocation& location)
        : Node(NodeType::For, location)
    {
    }

    NodePtr Init;      // pode ser null (secção vazia)
    NodePtr Condition; // pode ser null -> loop infinito
    NodePtr Step;      // pode ser null
    NodePtr Body;      // BlockNode
};

// 'break' e 'continue' nao carregam filhos: o alvo vive na pilha de loops do
// lowering, nao no no. Sao statements puros — nunca produzem valor.
class BreakNode final : public Node
{
public:
    explicit BreakNode(const SourceLocation& location)
        : Node(NodeType::Break, location)
    {
    }
};

class ContinueNode final : public Node
{
public:
    explicit ContinueNode(const SourceLocation& location)
        : Node(NodeType::Continue, location)
    {
    }
};

// 'trap' pede ao processador para abortar de imediato (ud2 em x86). Nao
// carrega filhos nem produz valor; o lowering emite o opcode Trap.
class TrapNode final : public Node
{
public:
    explicit TrapNode(const SourceLocation& location)
        : Node(NodeType::Trap, location)
    {
    }
};

}
