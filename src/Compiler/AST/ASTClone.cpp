#include <Emux/Compiler/AST/ASTClone.hpp>

#include <Emux/Compiler/AST/AggregateNode.hpp>
#include <Emux/Compiler/AST/AssignmentNode.hpp>
#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/CastNode.hpp>
#include <Emux/Compiler/AST/ControlFlowNodes.hpp>
#include <Emux/Compiler/AST/DeclarationNode.hpp>
#include <Emux/Compiler/AST/EnumNode.hpp>
#include <Emux/Compiler/AST/FunctionCallNode.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/FunctionParameter.hpp>
#include <Emux/Compiler/AST/IRNode.hpp>
#include <Emux/Compiler/AST/IndexNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/MemberAccessNode.hpp>
#include <Emux/Compiler/AST/ConcurrencyNode.hpp>
#include <Emux/Compiler/AST/Program.hpp>
#include <Emux/Compiler/AST/ReturnNode.hpp>
#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/AST/SizeNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/TernaryNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/UsingNode.hpp>
#include <Emux/Compiler/AST/VariableCallNode.hpp>

#include <utility>
#include <vector>

namespace Emux
{

namespace
{

// Copia os campos comuns que descrevem a forma escrita. As anotacoes da
// analise semantica ficam de fora de proposito: o clone vai ser reanalisado.
void CopyCommon(Node& destination, const Node& source)
{
    destination.Name = source.Name;
    destination.Attrs = source.Attrs;
}

std::vector<NodePtr> CloneChildren(const Node& node)
{
    std::vector<NodePtr> children;
    children.reserve(node.Children.size());
    for (const NodePtr& child : node.Children)
    {
        children.push_back(child ? CloneNode(*child) : nullptr);
    }
    return children;
}

template <typename NodeT>
NodePtr CloneWithCommon(const Node& source, std::unique_ptr<NodeT> clone)
{
    CopyCommon(*clone, source);
    clone->Children = CloneChildren(source);
    return NodePtr(clone.release());
}

} // namespace

std::unique_ptr<Node> CloneNode(const Node& node)
{
    const SourceLocation& location = node.GetLocation();

    switch (node.GetType())
    {
        case NodeType::Program:
        {
            auto clone = std::make_unique<Program>();
            CopyCommon(*clone, node);
            clone->Children = CloneChildren(node);
            return clone;
        }

        case NodeType::Section:
        {
            const auto& section = static_cast<const SectionNode&>(node);
            auto clone = std::make_unique<SectionNode>(section.Name, location);
            clone->Imports = section.Imports;
            clone->Friends = section.Friends;
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Using:
        {
            const auto& usingNode = static_cast<const UsingNode&>(node);
            auto clone = std::make_unique<UsingNode>(usingNode.Type, location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Declaration:
        {
            const auto& declaration = static_cast<const DeclarationNode&>(node);
            auto clone = std::make_unique<DeclarationNode>(declaration.Storage, location);
            clone->Type = declaration.Type;
            clone->IsExported = declaration.IsExported;
            clone->VlaElementBytes = declaration.VlaElementBytes;
            if (declaration.VlaCountExpr)
            {
                clone->VlaCountExpr = CloneNode(*declaration.VlaCountExpr);
            }
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::VariableCall:
        {
            auto clone = std::make_unique<VariableCallNode>(node.Name, location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Function:
        {
            return CloneFunction(static_cast<const FunctionNode&>(node));
        }

        case NodeType::FunctionCall:
        {
            const auto& call = static_cast<const FunctionCallNode&>(node);
            auto clone = std::make_unique<FunctionCallNode>(call.Name, location);
            clone->TemplateArgs = call.TemplateArgs;
            clone->IsMethodCall = call.IsMethodCall;
            clone->IsIndirectCall = call.IsIndirectCall;
            clone->IsAtomicMethod = call.IsAtomicMethod;
            clone->AtomicMethodKind = call.AtomicMethodKind;
            clone->IsFutureMethod = call.IsFutureMethod;
            clone->FutureMethodKind = call.FutureMethodKind;
            clone->ExpandedArgIndices = call.ExpandedArgIndices;
            if (call.CalleeBase)
            {
                clone->CalleeBase = CloneNode(*call.CalleeBase);
            }
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Assign:
        {
            const auto& assignment = static_cast<const AssignmentNode&>(node);
            auto clone = std::make_unique<AssignmentNode>(assignment.Name, location);
            clone->CompoundOp = assignment.CompoundOp;
            if (assignment.Target)
            {
                clone->Target = CloneNode(*assignment.Target);
            }
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Binary:
        {
            const auto& binary = static_cast<const BinaryNode&>(node);
            auto clone = std::make_unique<BinaryNode>(
                binary.Operation,
                nullptr,
                nullptr,
                location);
            clone->Children = CloneChildren(node);
            CopyCommon(*clone, node);
            return clone;
        }

        case NodeType::Unary:
        {
            const auto& unary = static_cast<const UnaryNode&>(node);
            auto clone = std::make_unique<UnaryNode>(unary.Operation, nullptr, location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Index:
        {
            const auto& index = static_cast<const IndexNode&>(node);
            auto clone = std::make_unique<IndexNode>(nullptr, nullptr, location);
            clone->BitType = index.BitType;
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::MemberAccess:
        {
            const auto& member = static_cast<const MemberAccessNode&>(node);
            auto clone = std::make_unique<MemberAccessNode>(
                nullptr,
                member.FieldName,
                location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Aggregate:
        {
            auto clone = std::make_unique<AggregateNode>(location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Cast:
        {
            const auto& cast = static_cast<const CastNode&>(node);
            auto clone = std::make_unique<CastNode>(
                cast.Kind,
                cast.Type,
                nullptr,
                location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Size:
        {
            const auto& sizeNode = static_cast<const SizeNode&>(node);
            auto clone = std::make_unique<SizeNode>(location);
            clone->Type = sizeNode.Type;
            clone->IsBitsof = sizeNode.IsBitsof;
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Literal:
        {
            const auto& literal = static_cast<const LiteralNode&>(node);
            auto clone = std::make_unique<LiteralNode>(
                literal.Name,
                literal.Type,
                literal.Value,
                location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Return:
        {
            auto clone = std::make_unique<ReturnNode>(location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Block:
        {
            const auto& block = static_cast<const BlockNode&>(node);
            auto clone = std::make_unique<BlockNode>(location);
            clone->Statements.reserve(block.Statements.size());
            for (const NodePtr& statement : block.Statements)
            {
                clone->Statements.push_back(
                    statement ? CloneNode(*statement) : nullptr);
            }
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::If:
        {
            const auto& ifNode = static_cast<const IfNode&>(node);
            auto clone = std::make_unique<IfNode>(location);
            if (ifNode.Condition) clone->Condition = CloneNode(*ifNode.Condition);
            if (ifNode.Then) clone->Then = CloneNode(*ifNode.Then);
            if (ifNode.Else) clone->Else = CloneNode(*ifNode.Else);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::While:
        {
            const auto& whileNode = static_cast<const WhileNode&>(node);
            auto clone = std::make_unique<WhileNode>(location);
            if (whileNode.Condition) clone->Condition = CloneNode(*whileNode.Condition);
            if (whileNode.Body) clone->Body = CloneNode(*whileNode.Body);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::For:
        {
            const auto& forNode = static_cast<const ForNode&>(node);
            auto clone = std::make_unique<ForNode>(location);
            if (forNode.Init) clone->Init = CloneNode(*forNode.Init);
            if (forNode.Condition) clone->Condition = CloneNode(*forNode.Condition);
            if (forNode.Step) clone->Step = CloneNode(*forNode.Step);
            if (forNode.Body) clone->Body = CloneNode(*forNode.Body);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Break:
            return std::make_unique<BreakNode>(location);

        case NodeType::Continue:
            return std::make_unique<ContinueNode>(location);

        case NodeType::Trap:
            return std::make_unique<TrapNode>(location);

        case NodeType::Ternary:
        {
            auto clone = std::make_unique<TernaryNode>(nullptr, nullptr, nullptr, location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Enum:
        {
            const auto& enumNode = static_cast<const EnumNode&>(node);
            auto clone = std::make_unique<EnumNode>(location);
            clone->ElementType = enumNode.ElementType;
            clone->IsAnonymous = enumNode.IsAnonymous;
            for (const EnumElement& element : enumNode.Elements)
            {
                EnumElement copied;
                copied.Name = element.Name;
                if (element.Value) copied.Value = CloneNode(*element.Value);
                clone->Elements.push_back(std::move(copied));
            }
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Struct:
        {
            const auto& structNode = static_cast<const StructNode&>(node);
            auto clone = std::make_unique<StructNode>(location);
            clone->Fields = structNode.Fields;
            clone->BaseName = structNode.BaseName;
            clone->IsExported = structNode.IsExported;
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::IR:
        {
            const auto& ir = static_cast<const IRNode&>(node);
            auto clone = std::make_unique<IRNode>(ir.Code, location);
            return CloneWithCommon(node, std::move(clone));
        }

        case NodeType::Concurrency:
        {
            auto kind = static_cast<const ConcurrencyNode&>(node).GetKind();
            auto clone = std::make_unique<ConcurrencyNode>(kind, location);
            return CloneWithCommon(node, std::move(clone));
        }
    }

    return nullptr;
}

std::unique_ptr<FunctionNode> CloneFunction(const FunctionNode& function)
{
    auto clone = std::make_unique<FunctionNode>(function.Name, function.GetLocation());
    CopyCommon(*clone, function);

    clone->ReturnType = function.ReturnType;
    clone->TemplateParams = function.TemplateParams;
    clone->IsImplicitTemplate = function.IsImplicitTemplate;
    clone->IsTemplateInstance = function.IsTemplateInstance;
    clone->IsExported = function.IsExported;

    clone->Parameters.reserve(function.Parameters.size());
    for (const FunctionParameter& parameter : function.Parameters)
    {
        FunctionParameter copied(parameter.Type, parameter.Name, parameter.Attrs);
        copied.Value = parameter.Value;
        clone->Parameters.push_back(std::move(copied));
    }

    clone->Children = CloneChildren(function);
    return clone;
}

}
