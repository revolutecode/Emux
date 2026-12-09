#include "Emux/Compiler/Semantic/TypeAnalyzer.hpp"

#include <optional>
#include <string>
#include <string_view>

#include "Emux/Compiler/AST/CastNode.hpp"
#include "Emux/Compiler/AST/ControlFlowNodes.hpp"
#include "Emux/Compiler/AST/DeclarationNode.hpp"
#include "Emux/Compiler/AST/EnumNode.hpp"
#include "Emux/Compiler/AST/FunctionCallNode.hpp"
#include "Emux/Compiler/AST/FunctionNode.hpp"
#include "Emux/Compiler/AST/SizeofNode.hpp"
#include "Emux/Compiler/AST/StructNode.hpp"
#include "Emux/Compiler/AST/UsingNode.hpp"
#include "Emux/Compiler/Module.hpp"
#include "Emux/Compiler/Semantic/TypeContext.hpp"
#include "Emux/Compiler/Semantic/TypeExpressionParser.hpp"
#include "Emux/Compiler/Semantic/TypeParser.hpp"

namespace Emux
{

namespace
{

// Resolve apenas o que nao depende de nomes nem de comptime: primitivos,
// ponteiros e arrays de tamanho literal sobre primitivos. Qualquer nome
// (using, struct, template) devolve nullopt e fica diferido.
std::optional<Type> ResolveObvious(
    const TypeExpression& expression,
    std::uint32_t pointerBits
)
{
    switch (expression.Kind)
    {
        case TypeExpressionKind::Name:
            // TypeParser reconhece primitivos (u8, i32, f32, q32.16, void) e
            // devolve nullopt para nomes que pertencem a semantica.
            return TypeParser::Parse(expression.Text, pointerBits);

        case TypeExpressionKind::Pointer:
        {
            if (!expression.Left)
            {
                return std::nullopt;
            }

            const auto pointee = ResolveObvious(*expression.Left, pointerBits);
            if (!pointee.has_value())
            {
                return std::nullopt;
            }

            return Type::MakePointer(*pointee, pointerBits);
        }

        case TypeExpressionKind::Array:
        {
            if (!expression.Left || expression.ArrayCount == 0)
            {
                return std::nullopt;
            }

            const auto element = ResolveObvious(*expression.Left, pointerBits);
            if (!element.has_value() || !element->IsValid())
            {
                return std::nullopt;
            }

            return Type::MakeArray(*element, expression.ArrayCount);
        }

        case TypeExpressionKind::AnyWidth:
        case TypeExpressionKind::Typeof:
        case TypeExpressionKind::Alternate:
        case TypeExpressionKind::Conditional:
        case TypeExpressionKind::Where:
        case TypeExpressionKind::Constraint:
            return std::nullopt;
    }

    return std::nullopt;
}

void RecordText(
    TypeContext& context,
    std::string_view text,
    std::uint32_t pointerBits
)
{
    if (text.empty())
    {
        return;
    }

    TypeExpression expression = TypeExpressionParser::Parse(text);
    if (expression.IsEmpty())
    {
        return;
    }

    context.Record(text, std::move(expression), ResolveObvious(expression, pointerBits));
}

void WalkNode(
    Node* node,
    TypeContext& context,
    std::uint32_t pointerBits
);

void WalkChildren(
    Node& node,
    TypeContext& context,
    std::uint32_t pointerBits
)
{
    for (auto& child : node.Children)
    {
        WalkNode(child.get(), context, pointerBits);
    }
}

void WalkNode(
    Node* node,
    TypeContext& context,
    std::uint32_t pointerBits
)
{
    if (!node)
    {
        return;
    }

    switch (node->GetType())
    {
        case NodeType::Using:
        {
            auto& usingNode = static_cast<UsingNode&>(*node);
            RecordText(context, usingNode.Type.Text, pointerBits);
            break;
        }

        case NodeType::Struct:
        {
            auto& structNode = static_cast<StructNode&>(*node);
            if (structNode.BaseName.has_value())
            {
                RecordText(context, structNode.BaseName->Text, pointerBits);
            }

            for (const StructFieldDecl& field : structNode.Fields)
            {
                RecordText(context, field.Type.Text, pointerBits);
            }
            break;
        }

        case NodeType::Enum:
        {
            auto& enumNode = static_cast<EnumNode&>(*node);
            RecordText(context, enumNode.ElementType.Text, pointerBits);
            break;
        }

        case NodeType::Function:
        {
            auto& function = static_cast<FunctionNode&>(*node);
            RecordText(context, function.ReturnType.Text, pointerBits);

            for (const FunctionParameter& parameter : function.Parameters)
            {
                RecordText(context, parameter.Type.Text, pointerBits);
            }
            break;
        }

        case NodeType::Declaration:
        {
            auto& declaration = static_cast<DeclarationNode&>(*node);
            RecordText(context, declaration.Type.Text, pointerBits);
            break;
        }

        case NodeType::Cast:
        {
            auto& cast = static_cast<CastNode&>(*node);
            RecordText(context, cast.Type.Text, pointerBits);
            break;
        }

        case NodeType::Sizeof:
        {
            auto& sizeOf = static_cast<SizeofNode&>(*node);
            RecordText(context, sizeOf.Type.Text, pointerBits);
            break;
        }

        case NodeType::FunctionCall:
        {
            auto& call = static_cast<FunctionCallNode&>(*node);
            for (const Token& argument : call.TemplateArgs)
            {
                RecordText(context, argument.Text, pointerBits);
            }
            break;
        }

        case NodeType::Block:
        {
            // Os statements de um bloco vivem fora de Children.
            auto& block = static_cast<BlockNode&>(*node);
            for (auto& statement : block.Statements)
            {
                WalkNode(statement.get(), context, pointerBits);
            }
            return;
        }

        case NodeType::If:
        {
            auto& ifNode = static_cast<IfNode&>(*node);
            WalkNode(ifNode.Condition.get(), context, pointerBits);
            WalkNode(ifNode.Then.get(), context, pointerBits);
            WalkNode(ifNode.Else.get(), context, pointerBits);
            return;
        }

        case NodeType::While:
        {
            auto& whileNode = static_cast<WhileNode&>(*node);
            WalkNode(whileNode.Condition.get(), context, pointerBits);
            WalkNode(whileNode.Body.get(), context, pointerBits);
            return;
        }

        case NodeType::For:
        {
            auto& forNode = static_cast<ForNode&>(*node);
            WalkNode(forNode.Init.get(), context, pointerBits);
            WalkNode(forNode.Condition.get(), context, pointerBits);
            WalkNode(forNode.Step.get(), context, pointerBits);
            WalkNode(forNode.Body.get(), context, pointerBits);
            return;
        }

        default:
            break;
    }

    WalkChildren(*node, context, pointerBits);
}

void AnalyzeModule(Module& module, std::uint32_t pointerBits)
{
    module.Types = TypeContext(pointerBits);
    if (!module.Frontend.AST)
    {
        return;
    }

    WalkNode(module.Frontend.AST.get(), module.Types, pointerBits);
}

} // namespace

void TypeAnalyzer::AnalyzeAll(std::vector<Module>& modules, std::uint32_t pointerBits)
{
    for (Module& module : modules)
    {
        AnalyzeModule(module, pointerBits);
    }
}

} // namespace Emux
