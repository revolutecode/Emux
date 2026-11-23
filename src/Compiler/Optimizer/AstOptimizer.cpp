#include "Emux/Compiler/Optimizer/AstOptimizer.hpp"

#include "Emux/Compiler/AST/AggregateNode.hpp"
#include "Emux/Compiler/AST/AssignmentNode.hpp"
#include "Emux/Compiler/AST/BinaryNode.hpp"
#include "Emux/Compiler/AST/CastNode.hpp"
#include "Emux/Compiler/AST/ControlFlowNodes.hpp"
#include "Emux/Compiler/AST/DeclarationNode.hpp"
#include "Emux/Compiler/AST/FunctionCallNode.hpp"
#include "Emux/Compiler/AST/FunctionNode.hpp"
#include "Emux/Compiler/AST/IndexNode.hpp"
#include "Emux/Compiler/AST/LiteralNode.hpp"
#include "Emux/Compiler/AST/MemberAccessNode.hpp"
#include "Emux/Compiler/AST/Program.hpp"
#include "Emux/Compiler/AST/ReturnNode.hpp"
#include "Emux/Compiler/AST/UnaryNode.hpp"
#include "Emux/Compiler/AST/VariableCallNode.hpp"
#include "Emux/Compiler/TokenType.hpp"

#include <cctype>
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

std::string ScopePrefixOf(const std::string& name)
{
    const auto pos = name.rfind("::");
    if (pos == std::string::npos)
    {
        return "";
    }
    return name.substr(0, pos);
}

std::string ToLower(std::string_view s)
{
    std::string result;
    result.reserve(s.size());
    for (char c : s)
    {
        result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return result;
}

int CountParamRefs(const Node& node, const std::string& paramName)
{
    if (node.GetType() == NodeType::VariableCall)
    {
        const auto& var = static_cast<const VariableCallNode&>(node);
        const std::string& text = var.Name.Text;
        if (text == paramName)
        {
            return 1;
        }
        if (text.size() > paramName.size() + 2 && text.ends_with("::" + paramName))
        {
            return 1;
        }
        return 0;
    }

    int count = 0;
    switch (node.GetType())
    {
        case NodeType::Block:
        {
            const auto& blk = static_cast<const BlockNode&>(node);
            for (const auto& stmt : blk.Statements)
            {
                if (stmt) count += CountParamRefs(*stmt, paramName);
            }
            return count;
        }
        case NodeType::If:
        {
            const auto& ifn = static_cast<const IfNode&>(node);
            if (ifn.Condition) count += CountParamRefs(*ifn.Condition, paramName);
            if (ifn.Then) count += CountParamRefs(*ifn.Then, paramName);
            if (ifn.Else) count += CountParamRefs(*ifn.Else, paramName);
            return count;
        }
        case NodeType::While:
        {
            const auto& whn = static_cast<const WhileNode&>(node);
            if (whn.Condition) count += CountParamRefs(*whn.Condition, paramName);
            if (whn.Body) count += CountParamRefs(*whn.Body, paramName);
            return count;
        }
        case NodeType::For:
        {
            const auto& forNode = static_cast<const ForNode&>(node);
            if (forNode.Init) count += CountParamRefs(*forNode.Init, paramName);
            if (forNode.Condition) count += CountParamRefs(*forNode.Condition, paramName);
            if (forNode.Step) count += CountParamRefs(*forNode.Step, paramName);
            if (forNode.Body) count += CountParamRefs(*forNode.Body, paramName);
            return count;
        }
        case NodeType::Assign:
        {
            const auto& asn = static_cast<const AssignmentNode&>(node);
            if (asn.Target) count += CountParamRefs(*asn.Target, paramName);
            for (const auto& child : asn.Children)
            {
                if (child) count += CountParamRefs(*child, paramName);
            }
            return count;
        }
        default:
            break;
    }

    for (const auto& child : node.Children)
    {
        if (child) count += CountParamRefs(*child, paramName);
    }
    return count;
}

void CollectRemainingCalls(const Node& node, std::unordered_set<std::string>& calls)
{
    if (node.GetType() == NodeType::FunctionCall)
    {
        calls.insert(node.GetName().Text);
    }

    switch (node.GetType())
    {
        case NodeType::Block:
        {
            const auto& blk = static_cast<const BlockNode&>(node);
            for (const auto& stmt : blk.Statements)
            {
                if (stmt) CollectRemainingCalls(*stmt, calls);
            }
            return;
        }
        case NodeType::If:
        {
            const auto& ifn = static_cast<const IfNode&>(node);
            if (ifn.Condition) CollectRemainingCalls(*ifn.Condition, calls);
            if (ifn.Then) CollectRemainingCalls(*ifn.Then, calls);
            if (ifn.Else) CollectRemainingCalls(*ifn.Else, calls);
            return;
        }
        case NodeType::While:
        {
            const auto& whn = static_cast<const WhileNode&>(node);
            if (whn.Condition) CollectRemainingCalls(*whn.Condition, calls);
            if (whn.Body) CollectRemainingCalls(*whn.Body, calls);
            return;
        }
        case NodeType::For:
        {
            const auto& forNode = static_cast<const ForNode&>(node);
            if (forNode.Init) CollectRemainingCalls(*forNode.Init, calls);
            if (forNode.Condition) CollectRemainingCalls(*forNode.Condition, calls);
            if (forNode.Step) CollectRemainingCalls(*forNode.Step, calls);
            if (forNode.Body) CollectRemainingCalls(*forNode.Body, calls);
            return;
        }
        case NodeType::Assign:
        {
            const auto& asn = static_cast<const AssignmentNode&>(node);
            if (asn.Target) CollectRemainingCalls(*asn.Target, calls);
            for (const auto& child : asn.Children)
            {
                if (child) CollectRemainingCalls(*child, calls);
            }
            return;
        }
        default:
            break;
    }

    for (const auto& child : node.Children)
    {
        if (child) CollectRemainingCalls(*child, calls);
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

    constexpr int kMaxPasses = 4;
    for (int pass = 0; pass < kMaxPasses; ++pass)
    {
        for (NodePtr& child : m_Program.Children)
        {
            if (child)
            {
                Fold(*child);
            }
        }

        for (NodePtr& child : m_Program.Children)
        {
            if (child && child->GetType() == NodeType::Function)
            {
                InlineInFunction(static_cast<FunctionNode&>(*child));
            }
        }

        for (NodePtr& child : m_Program.Children)
        {
            if (child)
            {
                OptimizeNode(*child);
            }
        }
    }

    PruneDeadFunctions();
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
        case NodeType::Assign:
        {
            auto& assign = static_cast<AssignmentNode&>(node);
            if (assign.Target) Fold(*assign.Target);
            for (NodePtr& child : assign.Children)
            {
                if (child) Fold(*child);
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

void AstOptimizer::InlineInFunction(FunctionNode& function)
{
    const std::string& funcName = function.Name.Text;
    for (NodePtr& child : function.Children)
    {
        if (child)
        {
            InlineInNode(child, funcName, 0);
        }
    }
}

void AstOptimizer::InlineInNode(
    NodePtr& node,
    const std::string& currentFunction,
    int depth)
{
    if (!node)
    {
        return;
    }

    if (node->GetType() == NodeType::FunctionCall)
    {
        if (TryInlineCall(node, currentFunction, depth))
        {
            InlineInNode(node, currentFunction, depth + 1);
            return;
        }
    }

    switch (node->GetType())
    {
        case NodeType::Block:
        {
            auto& blk = static_cast<BlockNode&>(*node);
            for (NodePtr& stmt : blk.Statements)
            {
                if (stmt) InlineInNode(stmt, currentFunction, depth);
            }
            return;
        }
        case NodeType::If:
        {
            auto& ifn = static_cast<IfNode&>(*node);
            if (ifn.Condition) InlineInNode(ifn.Condition, currentFunction, depth);
            if (ifn.Then) InlineInNode(ifn.Then, currentFunction, depth);
            if (ifn.Else) InlineInNode(ifn.Else, currentFunction, depth);
            return;
        }
        case NodeType::While:
        {
            auto& whn = static_cast<WhileNode&>(*node);
            if (whn.Condition) InlineInNode(whn.Condition, currentFunction, depth);
            if (whn.Body) InlineInNode(whn.Body, currentFunction, depth);
            return;
        }
        case NodeType::For:
        {
            auto& forNode = static_cast<ForNode&>(*node);
            if (forNode.Init) InlineInNode(forNode.Init, currentFunction, depth);
            if (forNode.Condition) InlineInNode(forNode.Condition, currentFunction, depth);
            if (forNode.Step) InlineInNode(forNode.Step, currentFunction, depth);
            if (forNode.Body) InlineInNode(forNode.Body, currentFunction, depth);
            return;
        }
        case NodeType::Assign:
        {
            auto& asn = static_cast<AssignmentNode&>(*node);
            if (asn.Target) InlineInNode(asn.Target, currentFunction, depth);
            for (NodePtr& child : asn.Children)
            {
                if (child) InlineInNode(child, currentFunction, depth);
            }
            return;
        }
        default:
            break;
    }

    for (NodePtr& child : node->Children)
    {
        if (child) InlineInNode(child, currentFunction, depth);
    }
}

FunctionNode* AstOptimizer::FindFunctionNode(
    const std::string& name,
    const std::string& currentFunction) const
{
    auto it = m_Semantic.FunctionNodes.find(name);
    if (it != m_Semantic.FunctionNodes.end())
    {
        return it->second;
    }

    if (!currentFunction.empty())
    {
        std::string scope = ScopePrefixOf(currentFunction);
        if (!scope.empty())
        {
            auto scopedIt = m_Semantic.FunctionNodes.find(scope + "::" + name);
            if (scopedIt != m_Semantic.FunctionNodes.end())
            {
                return scopedIt->second;
            }
        }
    }

    for (const auto& [fnName, fnPtr] : m_Semantic.FunctionNodes)
    {
        if (fnName.size() > name.size() + 2 && fnName.ends_with("::" + name))
        {
            return fnPtr;
        }
    }

    return nullptr;
}

bool AstOptimizer::TryInlineCall(
    NodePtr& node,
    const std::string& currentFunction,
    int depth)
{
    if (depth > 4)
    {
        return false;
    }
    if (!node || node->GetType() != NodeType::FunctionCall)
    {
        return false;
    }

    const std::string calleeName = node->GetName().Text;
    FunctionNode* callee = FindFunctionNode(calleeName, currentFunction);
    if (!callee || callee->Attrs.Has(AttrId::Import) || callee->Children.empty())
    {
        return false;
    }

    const std::string& canonicalName = callee->Name.Text;
    if (canonicalName == currentFunction)
    {
        return false;
    }

    auto factsIt = m_Semantic.FunctionFactsMap.find(canonicalName);
    if (factsIt != m_Semantic.FunctionFactsMap.end())
    {
        const auto& facts = factsIt->second;
        if (facts.IsRecursive || facts.HasIr || facts.HasStructSignature)
        {
            return false;
        }
    }

    if (node->Children.size() != callee->Parameters.size())
    {
        return false;
    }

    // Expression inlining: single return function
    if (callee->Children.size() == 1 &&
        callee->Children[0] &&
        callee->Children[0]->GetType() == NodeType::Return)
    {
        const auto& retNode = static_cast<const ReturnNode&>(*callee->Children[0]);
        if (retNode.Children.size() == 1 && retNode.Children[0])
        {
            const Node& retExpr = *retNode.Children[0];

            for (std::size_t i = 0; i < callee->Parameters.size(); ++i)
            {
                const std::string& pname = callee->Parameters[i].Name.Text;
                int refs = CountParamRefs(retExpr, pname);
                if (refs != 1 && node->Children[i] && !IsSideEffectFree(*node->Children[i]))
                {
                    return false;
                }
            }

            std::unordered_map<std::string, const Node*> paramMap;
            std::string calleeScope = ScopePrefixOf(canonicalName);
            for (std::size_t i = 0; i < callee->Parameters.size(); ++i)
            {
                const std::string& pname = callee->Parameters[i].Name.Text;
                const Node* arg = node->Children[i].get();
                paramMap[pname] = arg;
                if (!calleeScope.empty())
                {
                    paramMap[calleeScope + "::" + pname] = arg;
                }
            }

            NodePtr inlined = CloneSubtree(retExpr, paramMap);
            if (!inlined)
            {
                return false;
            }

            inlined->EvaluatedType = node->EvaluatedType;
            Fold(*inlined);

            if (factsIt != m_Semantic.FunctionFactsMap.end() && !currentFunction.empty())
            {
                auto callerFactsIt = m_Semantic.FunctionFactsMap.find(currentFunction);
                if (callerFactsIt != m_Semantic.FunctionFactsMap.end())
                {
                    for (const auto& c : factsIt->second.Callees)
                        callerFactsIt->second.Callees.insert(c);
                    for (const auto& imp : factsIt->second.ImportCalls)
                        callerFactsIt->second.ImportCalls.insert(imp);
                }
            }

            node = std::move(inlined);
            return true;
        }
    }
    // Statement inlining: single non-return, non-declaration statement void function
    else if (callee->Children.size() == 1 &&
             callee->Children[0] &&
             callee->Children[0]->GetType() != NodeType::Return &&
             callee->Children[0]->GetType() != NodeType::Declaration)
    {
        const Node& stmt = *callee->Children[0];

        for (std::size_t i = 0; i < callee->Parameters.size(); ++i)
        {
            const std::string& pname = callee->Parameters[i].Name.Text;
            int refs = CountParamRefs(stmt, pname);
            if (refs != 1 && node->Children[i] && !IsSideEffectFree(*node->Children[i]))
            {
                return false;
            }
        }

        std::unordered_map<std::string, const Node*> paramMap;
        std::string calleeScope = ScopePrefixOf(canonicalName);
        for (std::size_t i = 0; i < callee->Parameters.size(); ++i)
        {
            const std::string& pname = callee->Parameters[i].Name.Text;
            const Node* arg = node->Children[i].get();
            paramMap[pname] = arg;
            if (!calleeScope.empty())
            {
                paramMap[calleeScope + "::" + pname] = arg;
            }
        }

        NodePtr inlined = CloneSubtree(stmt, paramMap);
        if (!inlined)
        {
            return false;
        }

        Fold(*inlined);

        if (factsIt != m_Semantic.FunctionFactsMap.end() && !currentFunction.empty())
        {
            auto callerFactsIt = m_Semantic.FunctionFactsMap.find(currentFunction);
            if (callerFactsIt != m_Semantic.FunctionFactsMap.end())
            {
                for (const auto& c : factsIt->second.Callees)
                    callerFactsIt->second.Callees.insert(c);
                for (const auto& imp : factsIt->second.ImportCalls)
                    callerFactsIt->second.ImportCalls.insert(imp);
            }
        }

        node = std::move(inlined);
        return true;
    }

    return false;
}

NodePtr AstOptimizer::CloneSubtree(
    const Node& node,
    const std::unordered_map<std::string, const Node*>& paramMap) const
{
    switch (node.GetType())
    {
        case NodeType::Literal:
        {
            const auto& lit = static_cast<const LiteralNode&>(node);
            auto copy = std::make_unique<LiteralNode>(lit.Name, lit.Type, lit.Value, lit.GetLocation());
            copy->FoldedValue = lit.FoldedValue;
            copy->EvaluatedType = lit.EvaluatedType;
            copy->Attrs = lit.Attrs;
            return copy;
        }

        case NodeType::VariableCall:
        {
            const auto& var = static_cast<const VariableCallNode&>(node);
            auto it = paramMap.find(var.Name.Text);
            if (it != paramMap.end() && it->second)
            {
                return CloneSubtree(*it->second, {});
            }
            auto copy = std::make_unique<VariableCallNode>(var.Name, var.GetLocation());
            copy->FoldedValue = var.FoldedValue;
            copy->EvaluatedType = var.EvaluatedType;
            copy->Attrs = var.Attrs;
            return copy;
        }

        case NodeType::Binary:
        {
            const auto& bin = static_cast<const BinaryNode&>(node);
            NodePtr left = bin.Children.size() > 0 && bin.Children[0] ? CloneSubtree(*bin.Children[0], paramMap) : nullptr;
            NodePtr right = bin.Children.size() > 1 && bin.Children[1] ? CloneSubtree(*bin.Children[1], paramMap) : nullptr;
            auto copy = std::make_unique<BinaryNode>(bin.Operation, std::move(left), std::move(right), bin.GetLocation());
            copy->FoldedValue = bin.FoldedValue;
            copy->EvaluatedType = bin.EvaluatedType;
            copy->Attrs = bin.Attrs;
            return copy;
        }

        case NodeType::Unary:
        {
            const auto& un = static_cast<const UnaryNode&>(node);
            NodePtr operand = un.Children.size() > 0 && un.Children[0] ? CloneSubtree(*un.Children[0], paramMap) : nullptr;
            auto copy = std::make_unique<UnaryNode>(un.Operation, std::move(operand), un.GetLocation());
            copy->FoldedValue = un.FoldedValue;
            copy->EvaluatedType = un.EvaluatedType;
            copy->Attrs = un.Attrs;
            return copy;
        }

        case NodeType::FunctionCall:
        {
            const auto& call = static_cast<const FunctionCallNode&>(node);
            auto copy = std::make_unique<FunctionCallNode>(call.Name, call.GetLocation());
            for (const auto& arg : call.Children)
            {
                copy->Children.push_back(arg ? CloneSubtree(*arg, paramMap) : nullptr);
            }
            copy->FoldedValue = call.FoldedValue;
            copy->EvaluatedType = call.EvaluatedType;
            copy->Attrs = call.Attrs;
            return copy;
        }

        case NodeType::Cast:
        {
            const auto& cast = static_cast<const CastNode&>(node);
            NodePtr operand = cast.Children.size() > 0 && cast.Children[0] ? CloneSubtree(*cast.Children[0], paramMap) : nullptr;
            auto copy = std::make_unique<CastNode>(cast.Kind, cast.Type, std::move(operand), cast.GetLocation());
            copy->FoldedValue = cast.FoldedValue;
            copy->EvaluatedType = cast.EvaluatedType;
            copy->Attrs = cast.Attrs;
            return copy;
        }

        case NodeType::Index:
        {
            const auto& idx = static_cast<const IndexNode&>(node);
            NodePtr base = idx.Children.size() > 0 && idx.Children[0] ? CloneSubtree(*idx.Children[0], paramMap) : nullptr;
            NodePtr index = idx.Children.size() > 1 && idx.Children[1] ? CloneSubtree(*idx.Children[1], paramMap) : nullptr;
            auto copy = std::make_unique<IndexNode>(std::move(base), std::move(index), idx.GetLocation());
            copy->FoldedValue = idx.FoldedValue;
            copy->EvaluatedType = idx.EvaluatedType;
            copy->Attrs = idx.Attrs;
            return copy;
        }

        case NodeType::MemberAccess:
        {
            const auto& mem = static_cast<const MemberAccessNode&>(node);
            NodePtr base = mem.Children.size() > 0 && mem.Children[0] ? CloneSubtree(*mem.Children[0], paramMap) : nullptr;
            auto copy = std::make_unique<MemberAccessNode>(std::move(base), mem.FieldName, mem.GetLocation());
            copy->FieldOffsetBytes = mem.FieldOffsetBytes;
            copy->FoldedValue = mem.FoldedValue;
            copy->EvaluatedType = mem.EvaluatedType;
            copy->Attrs = mem.Attrs;
            return copy;
        }

        case NodeType::Aggregate:
        {
            const auto& agg = static_cast<const AggregateNode&>(node);
            auto copy = std::make_unique<AggregateNode>(agg.GetLocation());
            for (const auto& elem : agg.Children)
            {
                copy->Children.push_back(elem ? CloneSubtree(*elem, paramMap) : nullptr);
            }
            copy->FieldOffsets = agg.FieldOffsets;
            copy->FieldTypes = agg.FieldTypes;
            copy->FoldedValue = agg.FoldedValue;
            copy->EvaluatedType = agg.EvaluatedType;
            copy->Attrs = agg.Attrs;
            return copy;
        }

        case NodeType::Return:
        {
            const auto& ret = static_cast<const ReturnNode&>(node);
            auto copy = std::make_unique<ReturnNode>(ret.GetLocation());
            for (const auto& expr : ret.Children)
            {
                copy->Children.push_back(expr ? CloneSubtree(*expr, paramMap) : nullptr);
            }
            copy->FoldedValue = ret.FoldedValue;
            copy->EvaluatedType = ret.EvaluatedType;
            copy->Attrs = ret.Attrs;
            return copy;
        }

        case NodeType::Assign:
        {
            const auto& assign = static_cast<const AssignmentNode&>(node);
            auto copy = std::make_unique<AssignmentNode>(assign.Name, assign.GetLocation());
            copy->CompoundOp = assign.CompoundOp;
            if (assign.Target) copy->Target = CloneSubtree(*assign.Target, paramMap);
            for (const auto& val : assign.Children)
            {
                copy->Children.push_back(val ? CloneSubtree(*val, paramMap) : nullptr);
            }
            copy->FoldedValue = assign.FoldedValue;
            copy->EvaluatedType = assign.EvaluatedType;
            copy->Attrs = assign.Attrs;
            return copy;
        }

        case NodeType::Block:
        {
            const auto& blk = static_cast<const BlockNode&>(node);
            auto copy = std::make_unique<BlockNode>(blk.GetLocation());
            for (const auto& stmt : blk.Statements)
            {
                copy->Statements.push_back(stmt ? CloneSubtree(*stmt, paramMap) : nullptr);
            }
            copy->FoldedValue = blk.FoldedValue;
            copy->EvaluatedType = blk.EvaluatedType;
            copy->Attrs = blk.Attrs;
            return copy;
        }

        case NodeType::If:
        {
            const auto& ifn = static_cast<const IfNode&>(node);
            auto copy = std::make_unique<IfNode>(ifn.GetLocation());
            if (ifn.Condition) copy->Condition = CloneSubtree(*ifn.Condition, paramMap);
            if (ifn.Then) copy->Then = CloneSubtree(*ifn.Then, paramMap);
            if (ifn.Else) copy->Else = CloneSubtree(*ifn.Else, paramMap);
            copy->FoldedValue = ifn.FoldedValue;
            copy->EvaluatedType = ifn.EvaluatedType;
            copy->Attrs = ifn.Attrs;
            return copy;
        }

        case NodeType::While:
        {
            const auto& whn = static_cast<const WhileNode&>(node);
            auto copy = std::make_unique<WhileNode>(whn.GetLocation());
            if (whn.Condition) copy->Condition = CloneSubtree(*whn.Condition, paramMap);
            if (whn.Body) copy->Body = CloneSubtree(*whn.Body, paramMap);
            copy->FoldedValue = whn.FoldedValue;
            copy->EvaluatedType = whn.EvaluatedType;
            copy->Attrs = whn.Attrs;
            return copy;
        }

        case NodeType::Break:
            return std::make_unique<BreakNode>(node.GetLocation());

        case NodeType::Continue:
            return std::make_unique<ContinueNode>(node.GetLocation());

        default:
            return nullptr;
    }
}

void AstOptimizer::EliminateDeadCode(std::vector<NodePtr>& statements)
{
    bool terminatorSeen = false;
    for (auto it = statements.begin(); it != statements.end();)
    {
        if (terminatorSeen)
        {
            it = statements.erase(it);
            continue;
        }

        if (!*it)
        {
            it = statements.erase(it);
            continue;
        }

        NodeType type = (*it)->GetType();
        if (type == NodeType::Return || type == NodeType::Break || type == NodeType::Continue)
        {
            terminatorSeen = true;
        }

        ++it;
    }
}

void AstOptimizer::OptimizeNode(Node& node, const std::string& currentFunction)
{
    switch (node.GetType())
    {
        case NodeType::Function:
        {
            const std::string& funcName = node.GetName().Text;
            OptimizeStatements(node.Children, funcName);
            return;
        }

        case NodeType::Block:
            OptimizeStatements(static_cast<BlockNode&>(node).Statements, currentFunction);
            return;

        case NodeType::If:
        {
            auto& flow = static_cast<IfNode&>(node);
            if (flow.Then) OptimizeNode(*flow.Then, currentFunction);
            if (flow.Else) OptimizeNode(*flow.Else, currentFunction);
            return;
        }

        case NodeType::While:
        {
            auto& flow = static_cast<WhileNode&>(node);
            if (flow.Body) OptimizeNode(*flow.Body, currentFunction);
            return;
        }

        case NodeType::For:
        {
            auto& flow = static_cast<ForNode&>(node);
            if (flow.Body) OptimizeNode(*flow.Body, currentFunction);
            return;
        }

        default:
            break;
    }

    for (NodePtr& child : node.Children)
    {
        if (child) OptimizeNode(*child, currentFunction);
    }
}

void AstOptimizer::OptimizeStatements(
    std::vector<NodePtr>& statements,
    const std::string& currentFunction)
{
    EliminateDeadCode(statements);

    for (auto it = statements.begin(); it != statements.end();)
    {
        if (!*it)
        {
            it = statements.erase(it);
            continue;
        }

        NodeType type = (*it)->GetType();

        // 1. Constant branch folding on IfNode
        if (type == NodeType::If)
        {
            auto& ifNode = static_cast<IfNode&>(**it);
            if (ifNode.Condition && ifNode.Condition->FoldedValue.has_value())
            {
                const bool isTrue = !ifNode.Condition->FoldedValue->IsZero();
                NodePtr branch = isTrue ? std::move(ifNode.Then) : std::move(ifNode.Else);
                if (branch)
                {
                    if (branch->GetType() == NodeType::Block)
                    {
                        auto blk = std::move(branch);
                        auto& b = static_cast<BlockNode&>(*blk);
                        it = statements.erase(it);
                        it = statements.insert(
                            it,
                            std::make_move_iterator(b.Statements.begin()),
                            std::make_move_iterator(b.Statements.end()));
                    }
                    else
                    {
                        *it = std::move(branch);
                    }
                    EliminateDeadCode(statements);
                    continue;
                }
                else
                {
                    it = statements.erase(it);
                    continue;
                }
            }
        }

        // 2. Constant loop elimination on WhileNode
        if (type == NodeType::While)
        {
            auto& whileNode = static_cast<WhileNode&>(**it);
            if (whileNode.Condition &&
                whileNode.Condition->FoldedValue.has_value() &&
                whileNode.Condition->FoldedValue->IsZero())
            {
                it = statements.erase(it);
                continue;
            }
        }

        // 3. Constant loop elimination on ForNode
        if (type == NodeType::For)
        {
            auto& forNode = static_cast<ForNode&>(**it);
            if (forNode.Condition &&
                forNode.Condition->FoldedValue.has_value() &&
                forNode.Condition->FoldedValue->IsZero())
            {
                if (forNode.Init)
                {
                    *it = std::move(forNode.Init);
                    continue;
                }
                else
                {
                    it = statements.erase(it);
                    continue;
                }
            }
        }

        // 4. Block flattening / empty block elimination
        if (type == NodeType::Block)
        {
            auto& blk = static_cast<BlockNode&>(**it);
            OptimizeStatements(blk.Statements, currentFunction);
            if (blk.Statements.empty())
            {
                it = statements.erase(it);
                continue;
            }
            else
            {
                auto blkPtr = std::move(*it);
                auto& b = static_cast<BlockNode&>(*blkPtr);
                it = statements.erase(it);
                it = statements.insert(
                    it,
                    std::make_move_iterator(b.Statements.begin()),
                    std::make_move_iterator(b.Statements.end()));
                EliminateDeadCode(statements);
                continue;
            }
        }

        // 5. Self-assignment elimination (x = x)
        if (type == NodeType::Assign)
        {
            auto& assign = static_cast<AssignmentNode&>(**it);
            if (!assign.CompoundOp.has_value() &&
                assign.Target && assign.Target->GetType() == NodeType::VariableCall &&
                assign.Children.size() == 1 && assign.Children[0] &&
                assign.Children[0]->GetType() == NodeType::VariableCall)
            {
                const auto& tgt = static_cast<const VariableCallNode&>(*assign.Target);
                const auto& src = static_cast<const VariableCallNode&>(*assign.Children[0]);
                if (tgt.Name.Text == src.Name.Text &&
                    !tgt.Attrs.Has(AttrId::Volatile) &&
                    !src.Attrs.Has(AttrId::Volatile))
                {
                    it = statements.erase(it);
                    continue;
                }
            }
        }

        // 6. Dead store / unused local variable elimination
        if (type == NodeType::Declaration && !currentFunction.empty())
        {
            auto& decl = static_cast<DeclarationNode&>(**it);
            if (decl.Storage == StorageClass::Local && !decl.Attrs.Has(AttrId::Volatile) &&
                !decl.EvaluatedType.IsBuffer())
            {
                auto factsIt = m_Semantic.FunctionFactsMap.find(currentFunction);
                if (factsIt != m_Semantic.FunctionFactsMap.end())
                {
                    const auto& facts = factsIt->second;
                    const std::string& varName = decl.Name.Text;
                    auto sep = varName.rfind("::");
                    std::string rawName = (sep != std::string::npos) ? varName.substr(sep + 2) : varName;
                    bool isRead = facts.Reads.contains(varName) || facts.Reads.contains(rawName);
                    bool isAddrTaken = facts.AddressTaken.contains(varName) || facts.AddressTaken.contains(rawName);
                    if (!isRead && !isAddrTaken)
                    {
                        const bool initSafe = decl.Children.empty() || !decl.Children[0] ||
                            IsSideEffectFree(*decl.Children[0]);
                        if (initSafe)
                        {
                            it = statements.erase(it);
                            continue;
                        }
                    }
                }
            }
        }

        OptimizeNode(**it, currentFunction);

        // 7. Dead expression statement without side effects
        if (IsRemovableExpression(**it) && IsSideEffectFree(**it))
        {
            it = statements.erase(it);
            continue;
        }

        ++it;
    }
}

void AstOptimizer::PruneDeadFunctions()
{
    std::unordered_map<std::string, std::unordered_set<std::string>> actualCallees;
    for (const auto& child : m_Program.Children)
    {
        if (child && child->GetType() == NodeType::Function)
        {
            const auto& func = static_cast<const FunctionNode&>(*child);
            for (const auto& stmt : func.Children)
            {
                if (stmt) CollectRemainingCalls(*stmt, actualCallees[func.Name.Text]);
            }
            m_Semantic.FunctionFactsMap[func.Name.Text].Callees = actualCallees[func.Name.Text];
        }
    }

    std::unordered_set<std::string> liveFunctions;
    std::vector<std::string> worklist;

    for (const auto& child : m_Program.Children)
    {
        if (child && child->GetType() == NodeType::Function)
        {
            const auto& func = static_cast<const FunctionNode&>(*child);
            const std::string& name = func.Name.Text;
            const std::string lower = ToLower(name);
            const bool isEntry = lower == "main" || lower == "_start" ||
                lower == "start" ||
                lower.ends_with("::main") || lower.ends_with("::start") || lower.ends_with("::_start");

            if (func.IsExported || isEntry)
            {
                if (liveFunctions.insert(name).second)
                {
                    worklist.push_back(name);
                }
            }
        }
    }

    while (!worklist.empty())
    {
        std::string current = std::move(worklist.back());
        worklist.pop_back();

        auto it = actualCallees.find(current);
        if (it != actualCallees.end())
        {
            for (const std::string& callee : it->second)
            {
                std::string canonicalCallee = callee;
                if (!m_Semantic.FunctionNodes.contains(canonicalCallee))
                {
                    std::string scope = ScopePrefixOf(current);
                    if (!scope.empty() && m_Semantic.FunctionNodes.contains(scope + "::" + callee))
                    {
                        canonicalCallee = scope + "::" + callee;
                    }
                }
                if (m_Semantic.FunctionNodes.contains(canonicalCallee))
                {
                    if (liveFunctions.insert(canonicalCallee).second)
                    {
                        worklist.push_back(canonicalCallee);
                    }
                }
            }
        }
    }

    for (auto it = m_Program.Children.begin(); it != m_Program.Children.end();)
    {
        if (*it && (*it)->GetType() == NodeType::Function)
        {
            const auto& func = static_cast<const FunctionNode&>(**it);
            if (!liveFunctions.contains(func.Name.Text))
            {
                m_Semantic.FunctionNodes.erase(func.Name.Text);
                m_Semantic.FunctionFactsMap.erase(func.Name.Text);
                m_Semantic.Functions.erase(func.Name.Text);
                it = m_Program.Children.erase(it);
                continue;
            }
        }
        ++it;
    }
}

void AstOptimizer::PruneUnusedImports()
{
    std::unordered_set<std::string> usedCalls;

    for (const auto& [name, facts] : m_Semantic.FunctionFactsMap)
    {
        for (const std::string& callee : facts.Callees)
        {
            usedCalls.insert(callee);
            usedCalls.insert(ReplaceDoublePoints(callee));
        }
        for (const std::string& imp : facts.ImportCalls)
        {
            usedCalls.insert(imp);
            usedCalls.insert(ReplaceDoublePoints(imp));
        }
    }

    for (auto it = m_Semantic.Imports.begin(); it != m_Semantic.Imports.end();)
    {
        const std::string& name = it->first;
        const std::string& symbol = it->second.Symbol;

        if (usedCalls.contains(name) || usedCalls.contains(ReplaceDoublePoints(name)) ||
            usedCalls.contains(symbol))
        {
            ++it;
            continue;
        }

        it = m_Semantic.Imports.erase(it);
    }
}

bool AstOptimizer::IsRemovableExpression(const Node& node)
{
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

bool AstOptimizer::IsSideEffectFree(const Node& node) const
{
    if (node.Attrs.Has(AttrId::Volatile))
    {
        return false;
    }

    switch (node.GetType())
    {
        case NodeType::FunctionCall:
        {
            const auto it = m_Semantic.FunctionFactsMap.find(node.GetName().Text);
            if (it != m_Semantic.FunctionFactsMap.end() && it->second.IsPure)
            {
                for (const auto& child : node.Children)
                {
                    if (child && !IsSideEffectFree(*child))
                    {
                        return false;
                    }
                }
                return true;
            }
            return false;
        }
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
