#include "Emux/Compiler/Optimizer/AstOptimizer.hpp"

#include "Emux/Compiler/AST/BinaryNode.hpp"
#include "Emux/Compiler/AST/ControlFlowNodes.hpp"
#include "Emux/Compiler/AST/FunctionNode.hpp"
#include "Emux/Compiler/AST/LiteralNode.hpp"
#include "Emux/Compiler/AST/Program.hpp"
#include "Emux/Compiler/AST/UnaryNode.hpp"
#include "Emux/Compiler/AST/VariableCallNode.hpp"
#include "Emux/Compiler/TokenType.hpp"

#include <cstdint>

namespace Emux
{

namespace
{

BigInt WrapValue(const BigInt& value, const Type& type)
{
    if (!type.IsValid() || !type.IsInteger() || type.Bits == 0)
    {
        return value;
    }

    return value.WrappedTo(type.Bits, type.IsSigned());
}

std::optional<BigInt> ParseNumberLiteral(const Node& node)
{
    if (node.GetType() != NodeType::Literal)
    {
        return std::nullopt;
    }

    const auto& literal = static_cast<const LiteralNode&>(node);
    if (literal.Value.Type != TokenType::Number)
    {
        return std::nullopt;
    }

    const std::string& text = literal.Value.Text;
    const bool isHex = text.size() > 2 && text[0] == '0' &&
        (text[1] == 'x' || text[1] == 'X');

    return BigInt::Parse(text, isHex ? 16 : 10);
}

std::optional<BigInt> EvaluateBinary(
    const BinaryNode& node,
    const BigInt& leftValue,
    const BigInt& rightValue)
{
    const Type& type = node.EvaluatedType;
    if (!type.IsValid() || !type.IsInteger())
    {
        return std::nullopt;
    }

    const BigInt left = WrapValue(leftValue, type);
    const BigInt right = WrapValue(rightValue, type);

    switch (node.Operation)
    {
        case BinaryOperation::Add:
            return WrapValue(left + right, type);
        case BinaryOperation::Sub:
            return WrapValue(left - right, type);
        case BinaryOperation::Mul:
            return WrapValue(left * right, type);
        case BinaryOperation::Div:
        {
            const auto divided = left.DivMod(right);
            if (!divided.has_value())
            {
                return std::nullopt;
            }
            return WrapValue(divided->first, type);
        }
        case BinaryOperation::Mod:
        {
            const auto divided = left.DivMod(right);
            if (!divided.has_value())
            {
                return std::nullopt;
            }
            return WrapValue(divided->second, type);
        }
        case BinaryOperation::Xor:
            return WrapValue(left ^ right, type);
        case BinaryOperation::And:
            return WrapValue(left & right, type);
        case BinaryOperation::Or:
            return WrapValue(left | right, type);
        case BinaryOperation::Lshift:
        case BinaryOperation::Rshift:
        {
            constexpr std::uint64_t maxShift = 1ull << 20;

            if (!right.FitsUInt64())
            {
                return std::nullopt;
            }

            const std::uint64_t count = right.ToUInt64();
            if (count > maxShift)
            {
                return std::nullopt;
            }

            const BigInt shifted = node.Operation == BinaryOperation::Lshift
                ? left.Shl(static_cast<std::uint32_t>(count))
                : (type.IsSigned()
                    ? left.ShrArithmetic(static_cast<std::uint32_t>(count))
                    : left.Shr(static_cast<std::uint32_t>(count)));

            return WrapValue(shifted, type);
        }
        // Comparacoes e logicos pertencem ao fluxo normal da AST.
        case BinaryOperation::Eq:
        case BinaryOperation::Ne:
        case BinaryOperation::Lt:
        case BinaryOperation::Gt:
        case BinaryOperation::Le:
        case BinaryOperation::Ge:
        case BinaryOperation::LogicalAnd:
        case BinaryOperation::LogicalOr:
            return std::nullopt;
    }

    return std::nullopt;
}

std::optional<BigInt> EvaluateUnary(const UnaryNode& node, const BigInt& value)
{
    const Type& type = node.EvaluatedType;
    if (!type.IsValid() || !type.IsInteger())
    {
        return std::nullopt;
    }

    switch (node.Operation)
    {
        case UnaryOperation::Neg:
            return WrapValue(-value, type);
        case UnaryOperation::Not:
            return WrapValue(~value, type);
        case UnaryOperation::LogicalNot:
            return BigInt::FromUInt64(value.IsZero() ? 1 : 0);
        default:
            return std::nullopt;
    }
}

} // namespace

AstOptimizer::AstOptimizer(Program& program, SemanticContext& semantic)
    : m_Program(program),
      m_Semantic(semantic)
{
}

void AstOptimizer::Run(int level)
{
    if (level <= 0)
    {
        return;
    }

    for (NodePtr& child : m_Program.Children)
    {
        if (child)
        {
            Fold(*child);
        }
    }

    for (NodePtr& child : m_Program.Children)
    {
        if (child)
        {
            OptimizeNode(*child);
        }
    }

    PruneUnusedImports();
}

std::optional<BigInt> AstOptimizer::Evaluate(const Node& node) const
{
    if (node.Attrs.Has(AttrId::Volatile))
    {
        return std::nullopt;
    }

    if (node.FoldedValue.has_value())
    {
        return node.FoldedValue;
    }

    switch (node.GetType())
    {
        case NodeType::Literal:
            return ParseNumberLiteral(node);

        case NodeType::VariableCall:
        {
            const auto& variable = static_cast<const VariableCallNode&>(node);
            const auto element = m_Semantic.EnumElements.find(variable.Name.Text);
            if (element != m_Semantic.EnumElements.end() &&
                element->second.Value.has_value())
            {
                return element->second.Value;
            }
            return std::nullopt;
        }

        case NodeType::Binary:
        {
            const auto& binary = static_cast<const BinaryNode&>(node);
            if (binary.Children.size() < 2 || !binary.Children[0] ||
                !binary.Children[1])
            {
                return std::nullopt;
            }

            const auto left = Evaluate(*binary.Children[0]);
            const auto right = Evaluate(*binary.Children[1]);
            if (!left || !right)
            {
                return std::nullopt;
            }

            return EvaluateBinary(binary, *left, *right);
        }

        case NodeType::Unary:
        {
            const auto& unary = static_cast<const UnaryNode&>(node);
            if (unary.Children.empty() || !unary.Children[0])
            {
                return std::nullopt;
            }

            const auto value = Evaluate(*unary.Children[0]);
            if (!value)
            {
                return std::nullopt;
            }

            return EvaluateUnary(unary, *value);
        }

        default:
            return std::nullopt;
    }
}

void AstOptimizer::Fold(Node& node)
{
    switch (node.GetType())
    {
        case NodeType::If:
        {
            auto& flow = static_cast<IfNode&>(node);
            if (flow.Condition) Fold(*flow.Condition);
            if (flow.Then) Fold(*flow.Then);
            if (flow.Else) Fold(*flow.Else);
            break;
        }
        case NodeType::While:
        {
            auto& flow = static_cast<WhileNode&>(node);
            if (flow.Condition) Fold(*flow.Condition);
            if (flow.Body) Fold(*flow.Body);
            break;
        }
        case NodeType::For:
        {
            auto& flow = static_cast<ForNode&>(node);
            if (flow.Init) Fold(*flow.Init);
            if (flow.Condition) Fold(*flow.Condition);
            if (flow.Step) Fold(*flow.Step);
            if (flow.Body) Fold(*flow.Body);
            break;
        }
        case NodeType::Block:
        {
            auto& block = static_cast<BlockNode&>(node);
            for (NodePtr& statement : block.Statements)
            {
                if (statement) Fold(*statement);
            }
            break;
        }
        default:
            for (NodePtr& child : node.Children)
            {
                if (child) Fold(*child);
            }
            break;
    }

    if (!node.FoldedValue.has_value())
    {
        node.FoldedValue = Evaluate(node);
    }
}

void AstOptimizer::OptimizeNode(Node& node)
{
    switch (node.GetType())
    {
        case NodeType::Function:
            OptimizeStatements(node.Children);
            return;

        case NodeType::Block:
            OptimizeStatements(static_cast<BlockNode&>(node).Statements);
            return;

        case NodeType::If:
        {
            auto& flow = static_cast<IfNode&>(node);
            if (flow.Then) OptimizeNode(*flow.Then);
            if (flow.Else) OptimizeNode(*flow.Else);
            return;
        }

        case NodeType::While:
        {
            auto& flow = static_cast<WhileNode&>(node);
            if (flow.Body) OptimizeNode(*flow.Body);
            return;
        }

        case NodeType::For:
        {
            auto& flow = static_cast<ForNode&>(node);
            if (flow.Body) OptimizeNode(*flow.Body);
            return;
        }

        default:
            break;
    }

    for (NodePtr& child : node.Children)
    {
        if (child) OptimizeNode(*child);
    }
}

void AstOptimizer::OptimizeStatements(std::vector<NodePtr>& statements)
{
    for (auto it = statements.begin(); it != statements.end();)
    {
        if (!*it)
        {
            it = statements.erase(it);
            continue;
        }

        // Os valores ja foram dobrados na primeira passagem de Run; aqui so
        // falta descer para remover statements mortos.
        OptimizeNode(**it);

        if (IsRemovableExpression(**it) && IsSideEffectFree(**it))
        {
            it = statements.erase(it);
            continue;
        }

        ++it;
    }
}

bool AstOptimizer::IsRemovableExpression(const Node& node)
{
    // So expressoes podem ser descartadas. Um bloco/if/while tem os corpos em
    // membros proprios (nao em Children), por isso o teste de efeitos nao os
    // ve e nunca pode decidir remove-los.
    switch (node.GetType())
    {
        case NodeType::Program:
        case NodeType::Using:
        case NodeType::Declaration:
        case NodeType::Function:
        case NodeType::Assign:
        case NodeType::Enum:
        case NodeType::Struct:
        case NodeType::Return:
        case NodeType::Block:
        case NodeType::If:
        case NodeType::While:
        case NodeType::For:
        case NodeType::Break:
        case NodeType::Continue:
        case NodeType::IR:
            return false;
        default:
            return true;
    }
}

bool AstOptimizer::IsSideEffectFree(const Node& node)
{
    if (node.Attrs.Has(AttrId::Volatile))
    {
        return false;
    }

    switch (node.GetType())
    {
        case NodeType::FunctionCall:
        case NodeType::Assign:
        case NodeType::Declaration:
        case NodeType::Return:
        case NodeType::Break:
        case NodeType::Continue:
        case NodeType::IR:
            return false;
        default:
            break;
    }

    for (const NodePtr& child : node.Children)
    {
        if (child && !IsSideEffectFree(*child))
        {
            return false;
        }
    }

    return true;
}

void AstOptimizer::CollectCalls(
    const Node& node,
    std::unordered_set<std::string>& calls)
{
    if (node.GetType() == NodeType::FunctionCall)
    {
        const std::string name = node.GetName().Text;
        calls.insert(name);
        calls.insert(ReplaceDoublePoints(name));
    }

    switch (node.GetType())
    {
        case NodeType::If:
        {
            const auto& flow = static_cast<const IfNode&>(node);
            if (flow.Condition) CollectCalls(*flow.Condition, calls);
            if (flow.Then) CollectCalls(*flow.Then, calls);
            if (flow.Else) CollectCalls(*flow.Else, calls);
            return;
        }
        case NodeType::While:
        {
            const auto& flow = static_cast<const WhileNode&>(node);
            if (flow.Condition) CollectCalls(*flow.Condition, calls);
            if (flow.Body) CollectCalls(*flow.Body, calls);
            return;
        }
        case NodeType::For:
        {
            const auto& flow = static_cast<const ForNode&>(node);
            const NodePtr* parts[] = { &flow.Init, &flow.Condition, &flow.Step };
            for (const NodePtr* part : parts)
            {
                if (*part) CollectCalls(**part, calls);
            }
            if (flow.Body) CollectCalls(*flow.Body, calls);
            return;
        }
        case NodeType::Block:
        {
            const auto& block = static_cast<const BlockNode&>(node);
            for (const NodePtr& child : block.Statements)
            {
                if (child) CollectCalls(*child, calls);
            }
            return;
        }
        default:
            break;
    }

    for (const NodePtr& child : node.Children)
    {
        if (child) CollectCalls(*child, calls);
    }
}

void AstOptimizer::PruneUnusedImports()
{
    std::unordered_set<std::string> calls;
    for (const NodePtr& child : m_Program.Children)
    {
        if (child) CollectCalls(*child, calls);
    }

    for (auto it = m_Semantic.Imports.begin(); it != m_Semantic.Imports.end();)
    {
        const std::string& name = it->first;
        const std::string& symbol = it->second.Symbol;

        if (calls.contains(name) || calls.contains(ReplaceDoublePoints(name)) ||
            calls.contains(symbol))
        {
            ++it;
            continue;
        }

        it = m_Semantic.Imports.erase(it);
    }
}

std::string AstOptimizer::ReplaceDoublePoints(std::string text)
{
    const std::string target = "::";
    const std::string replacement = "_";
    std::size_t position = 0;

    while ((position = text.find(target, position)) != std::string::npos)
    {
        text.replace(position, target.length(), replacement);
        position += replacement.length();
    }

    return text;
}

} // namespace Emux
