#include "Emux/Compiler/Semantic/TypeAnalyzer.hpp"

#include <charconv>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "Emux/Compiler/AST/CastNode.hpp"
#include "Emux/Compiler/AST/ControlFlowNodes.hpp"
#include "Emux/Compiler/AST/DeclarationNode.hpp"
#include "Emux/Compiler/AST/EnumNode.hpp"
#include "Emux/Compiler/AST/FunctionCallNode.hpp"
#include "Emux/Compiler/AST/FunctionNode.hpp"
#include "Emux/Compiler/AST/SizeNode.hpp"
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

constexpr std::size_t npos = std::string_view::npos;

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    {
        text.remove_suffix(1);
    }
    return text;
}

std::string_view StripOuterParens(std::string_view text)
{
    text = Trim(text);
    while (text.size() >= 2 && text.front() == '(' && text.back() == ')')
    {
        int depth = 0;
        bool wrapsAll = true;
        for (std::size_t i = 0; i + 1 < text.size(); ++i)
        {
            const char c = text[i];
            if (c == '(') ++depth;
            else if (c == ')')
            {
                --depth;
                if (depth == 0)
                {
                    wrapsAll = false;
                    break;
                }
            }
        }
        if (!wrapsAll) break;
        text = Trim(text.substr(1, text.size() - 2));
    }
    return text;
}

template <typename Match>
std::size_t FindTopLevel(std::string_view text, Match match)
{
    int depth = 0;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        if (c == '(' || c == '[' || c == '{')
        {
            ++depth;
            continue;
        }
        if (c == ')' || c == ']' || c == '}')
        {
            if (depth > 0) --depth;
            continue;
        }
        if (depth == 0 && match(i))
        {
            return i;
        }
    }
    return npos;
}

std::size_t FindTopLevelOp(std::string_view text, std::string_view op)
{
    return FindTopLevel(text, [&](std::size_t i) -> bool
    {
        return text.substr(i, op.size()) == op;
    });
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
        {
            return false;
        }
    }
    return true;
}

std::optional<std::int64_t> ParseIntLiteral(std::string_view text)
{
    text = Trim(text);
    if (text.empty()) return std::nullopt;

    std::int64_t value = 0;
    const auto res = std::from_chars(text.data(), text.data() + text.size(), value);
    if (res.ec == std::errc{} && res.ptr == text.data() + text.size())
    {
        return value;
    }
    return std::nullopt;
}

bool MatchAnyWidth(const Type& concrete, char classChar)
{
    if (!concrete.IsValid()) return false;
    switch (std::tolower(static_cast<unsigned char>(classChar)))
    {
        case 'i': return concrete.IsInteger() && concrete.IsSigned();
        case 'u': return concrete.IsInteger() && concrete.IsUnsigned();
        case 'f': return concrete.IsFloat();
        case 'q': return concrete.IsFixed();
        case 'b': return concrete.IsBuffer();
        default: return false;
    }
}

// Avalia uma expressao inteira em texto (usada em arrays com tamanho
// expressao e em constrangimentos). Devolve nullopt se precisar de comptime.
std::optional<std::int64_t> EvaluateIntText(
    std::string_view text,
    const TypeAnalyzer::ResolveContext& ctx,
    const Type* subjectType,
    bool& usedTypeInfo
)
{
    text = StripOuterParens(text);
    if (text.empty())
    {
        if (subjectType && subjectType->IsValid())
        {
            usedTypeInfo = true;
            return static_cast<std::int64_t>(subjectType->Bits);
        }
        return std::nullopt;
    }

    if (const auto lit = ParseIntLiteral(text))
    {
        return *lit;
    }

    // sizeof(T) / bitsof(T)
    for (const bool isBitsof : { false, true })
    {
        const std::string_view kw = isBitsof ? "bitsof" : "sizeof";
        if (text.size() > kw.size() + 2 && text.substr(0, kw.size()) == kw)
        {
            std::size_t open = kw.size();
            while (open < text.size() && std::isspace(static_cast<unsigned char>(text[open])))
            {
                ++open;
            }
            if (open < text.size() && text[open] == '(' && text.back() == ')')
            {
                const std::string_view inner = Trim(text.substr(open + 1, text.size() - open - 2));
                const TypeExpression innerExpr = TypeExpressionParser::Parse(inner);
                if (const auto resolved = TypeAnalyzer::ResolveTypeExpression(innerExpr, ctx))
                {
                    if (resolved->IsValid())
                    {
                        usedTypeInfo = true;
                        return static_cast<std::int64_t>(
                            isBitsof ? resolved->Bits : resolved->GetByteSize());
                    }
                }
            }
        }
    }

    // Aritmetica simples (+, -, *, /)
    for (const char op : { '+', '-' })
    {
        const std::size_t pos = FindTopLevel(text, [&](std::size_t i) {
            return i > 0 && text[i] == op;
        });
        if (pos != npos)
        {
            auto l = EvaluateIntText(text.substr(0, pos), ctx, subjectType, usedTypeInfo);
            auto r = EvaluateIntText(text.substr(pos + 1), ctx, subjectType, usedTypeInfo);
            if (l && r) return op == '+' ? (*l + *r) : (*l - *r);
        }
    }
    for (const char op : { '*', '/' })
    {
        const std::size_t pos = FindTopLevel(text, [&](std::size_t i) {
            return i > 0 && text[i] == op;
        });
        if (pos != npos)
        {
            auto l = EvaluateIntText(text.substr(0, pos), ctx, subjectType, usedTypeInfo);
            auto r = EvaluateIntText(text.substr(pos + 1), ctx, subjectType, usedTypeInfo);
            if (l && r)
            {
                if (op == '*') return *l * *r;
                if (*r != 0) return *l / *r;
            }
        }
    }

    // Nome de tipo (ex.: 'T' -> Bits)
    if (ctx.ResolveName)
    {
        if (const auto t = ctx.ResolveName(text); t && t->IsValid())
        {
            usedTypeInfo = true;
            return static_cast<std::int64_t>(t->Bits);
        }
    }

    return std::nullopt;
}

bool ApplyComparison(std::string_view op, std::int64_t lhs, std::int64_t rhs)
{
    if (op == ">") return lhs > rhs;
    if (op == ">=") return lhs >= rhs;
    if (op == "<") return lhs < rhs;
    if (op == "<=") return lhs <= rhs;
    if (op == "==") return lhs == rhs;
    if (op == "!=") return lhs != rhs;
    return false;
}

} // namespace

// ============================================================================
// Static member definitions
// ============================================================================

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

        case NodeType::Size:
        {
            auto& sizeOf = static_cast<SizeNode&>(*node);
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

    for (auto& child : node->Children)
    {
        WalkNode(child.get(), context, pointerBits);
    }
}

void TypeAnalyzer::AnalyzeModule(Module& module, std::uint32_t pointerBits)
{
    module.Types = TypeContext(pointerBits);
    if (!module.Frontend.AST)
    {
        return;
    }

    WalkNode(module.Frontend.AST.get(), module.Types, pointerBits);
}

void TypeAnalyzer::AnalyzeAll(std::vector<Module>& modules, std::uint32_t pointerBits)
{
    for (Module& module : modules)
    {
        AnalyzeModule(module, pointerBits);
    }
}

// ============================================================================
// Resolucao completa de TypeExpressions (usada por ComptimeResolver e
// TypeAnalyzer(2))
// ============================================================================

std::optional<Type> TypeAnalyzer::ResolveTypeExpression(
    const TypeExpression& expr,
    const ResolveContext& ctx
)
{
    switch (expr.Kind)
    {
        case TypeExpressionKind::Name:
        {
            if (expr.Text.empty() || !ctx.ResolveName)
            {
                return std::nullopt;
            }
            return ctx.ResolveName(expr.Text);
        }

        case TypeExpressionKind::AnyWidth:
        {
            if (ctx.InferredWidths && !expr.Text.empty())
            {
                const char classChar = std::tolower(static_cast<unsigned char>(expr.Text[0]));
                if (const auto it = ctx.InferredWidths->find(classChar); it != ctx.InferredWidths->end())
                {
                    return it->second;
                }
            }
            return std::nullopt;
        }

        case TypeExpressionKind::Typeof:
        {
            return std::nullopt;
        }

        case TypeExpressionKind::Pointer:
        {
            if (!expr.Left) return std::nullopt;
            const auto inner = ResolveTypeExpression(*expr.Left, ctx);
            if (!inner || !inner->IsValid()) return std::nullopt;
            return Type::MakePointer(*inner, ctx.PointerBits);
        }

        case TypeExpressionKind::Array:
        {
            if (!expr.Left) return std::nullopt;
            const auto inner = ResolveTypeExpression(*expr.Left, ctx);
            if (!inner || !inner->IsValid()) return std::nullopt;

            if (expr.ArrayCount > 0)
            {
                return Type::MakeArray(*inner, expr.ArrayCount);
            }

            if (!expr.Text.empty())
            {
                bool usedType = false;
                if (const auto count = EvaluateIntText(expr.Text, ctx, nullptr, usedType);
                    count && *count > 0 && *count <= UINT32_MAX)
                {
                    return Type::MakeArray(*inner, static_cast<std::uint32_t>(*count));
                }
            }
            return std::nullopt;
        }

        case TypeExpressionKind::Alternate:
        {
            if (!expr.Left || !expr.Right) return std::nullopt;
            if (const auto left = ResolveTypeExpression(*expr.Left, ctx);
                left && left->IsValid())
            {
                return left;
            }
            return ResolveTypeExpression(*expr.Right, ctx);
        }

        case TypeExpressionKind::Conditional:
        {
            return std::nullopt;
        }

        case TypeExpressionKind::Where:
        {
            if (!expr.Left) return std::nullopt;
            const auto base = ResolveTypeExpression(*expr.Left, ctx);
            if (!base || !base->IsValid()) return std::nullopt;
            return std::nullopt;
        }

        case TypeExpressionKind::Constraint:
        {
            return std::nullopt;
        }
    }

    return std::nullopt;
}

bool TypeAnalyzer::MatchesTypePattern(
    const Type& concrete,
    const TypeExpression& pattern,
    const ResolveContext& ctx
)
{
    if (!concrete.IsValid()) return false;

    if (pattern.Kind == TypeExpressionKind::AnyWidth)
    {
        if (pattern.Text.empty()) return false;
        const char classChar = std::tolower(static_cast<unsigned char>(pattern.Text[0]));
        return MatchAnyWidth(concrete, classChar);
    }

    if (pattern.Kind == TypeExpressionKind::Alternate)
    {
        return (pattern.Left && MatchesTypePattern(concrete, *pattern.Left, ctx)) ||
            (pattern.Right && MatchesTypePattern(concrete, *pattern.Right, ctx));
    }

    if (pattern.Kind == TypeExpressionKind::Name && ctx.ResolveName)
    {
        if (const auto expanded = ctx.ResolveName(pattern.Text); expanded && expanded->IsValid())
        {
            const TypeExpression expandedExpr = TypeExpressionParser::Parse(expanded->Name);
            return MatchesTypePattern(concrete, expandedExpr, ctx);
        }
    }

    const auto resolvedPattern = ResolveTypeExpression(pattern, ctx);
    return resolvedPattern.has_value() && resolvedPattern->IsValid() &&
        concrete == *resolvedPattern;
}

// ============================================================================
// Segunda passagem: resolve expressoes diferidas no TypeContext
// ============================================================================

    // Segunda passagem: resolve expressoes diferidas no TypeContext
    // ============================================================================

void TypeAnalyzer::ResolveDeferred(std::vector<Module>& modules)
{
    for (Module& module : modules)
    {
        // Precisamos de acesso nao-const ao mapa para modificar as entradas
        auto& typesMap = const_cast<std::unordered_map<std::string, TypeAnalysis>&>(
            module.Types.All());
        for (auto& [text, entry] : typesMap)
        {
            if (entry.Resolved.IsValid())
            {
                continue;
            }

            ResolveContext ctx;
            ctx.PointerBits = module.Types.PointerBits();
            if (const auto resolved = ResolveTypeExpression(entry.Expression, ctx);
                resolved && resolved->IsValid())
            {
                entry.Resolved = *resolved;
                entry.Resolution = TypeResolution::Resolved;
            }
        }
    }
}

} // namespace Emux