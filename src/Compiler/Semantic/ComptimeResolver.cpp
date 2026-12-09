#include <Emux/Compiler/Semantic/ComptimeResolver.hpp>

#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/FunctionCallNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/SizeNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/VariableCallNode.hpp>
#include <Emux/Compiler/Semantic/TypeExpressionParser.hpp>
#include <Emux/Compiler/TokenType.hpp>

#include <cctype>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

namespace
{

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

std::optional<std::int64_t> EvaluateIntText(
    std::string_view text,
    const ComptimeResolver::Context& ctx,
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

    // sizeof(T) -> bytes, bitsof(T) -> bits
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
                if (const auto resolved = ComptimeResolver::ResolveTypeExpression(innerExpr, ctx))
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

    if (ctx.EvaluateInt)
    {
        if (const auto val = ctx.EvaluateInt(text))
        {
            return val;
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

bool ApplyBinaryComparison(BinaryOperation op, std::int64_t lhs, std::int64_t rhs)
{
    switch (op)
    {
        case BinaryOperation::Gt: return lhs > rhs;
        case BinaryOperation::Ge: return lhs >= rhs;
        case BinaryOperation::Lt: return lhs < rhs;
        case BinaryOperation::Le: return lhs <= rhs;
        case BinaryOperation::Eq: return lhs == rhs;
        case BinaryOperation::Ne: return lhs != rhs;
        default: return false;
    }
}

std::string_view StripScopePrefix(std::string_view name)
{
    const std::size_t sep = name.rfind("::");
    return sep == npos ? name : name.substr(sep + 2);
}

std::optional<TypeExpression> ExtractTypePatternFromNode(
    const Node* node,
    const ComptimeResolver::Context& ctx
)
{
    if (!node) return std::nullopt;

    if (node->GetType() == NodeType::VariableCall)
    {
        const auto& var = static_cast<const VariableCallNode&>(*node);
        if (ctx.ResolveTypePattern)
        {
            if (ctx.ResolveTypePattern(var.Name.Text).has_value())
            {
                return TypeExpression::MakeName(var.Name.Text);
            }
        }
        if (ctx.ResolveName)
        {
            if (const auto t = ctx.ResolveName(var.Name.Text); t && t->IsValid())
            {
                return TypeExpression::MakeName(var.Name.Text);
            }
        }
        return std::nullopt;
    }

    if (node->GetType() == NodeType::FunctionCall)
    {
        const auto& call = static_cast<const FunctionCallNode&>(*node);
        const std::string_view fnName = StripScopePrefix(call.Name.Text);

        if (fnName == "typeof" && call.Children.size() == 1 && call.Children[0])
        {
            if (ctx.AnalyzeNodeType)
            {
                if (const auto t = ctx.AnalyzeNodeType(call.Children[0].get()); t && t->IsValid())
                {
                    if (!t->Name.empty())
                    {
                        return TypeExpression::MakeName(t->Name);
                    }
                    // Tipo anonimo/primitivo: devolve um padrao com a classe ou nome.
                    return TypeExpression::MakeName(t->DisplayName());
                }
            }
            return std::nullopt;
        }

        if (fnName.size() == 1 &&
            std::string_view("uUiIfFqQbB").find(fnName[0]) != std::string_view::npos &&
            call.Children.size() == 1 &&
            call.Children[0] &&
            call.Children[0]->GetType() == NodeType::VariableCall)
        {
            const auto& arg = static_cast<const VariableCallNode&>(*call.Children[0]);
            if (EqualsIgnoreCase(StripScopePrefix(arg.Name.Text), "auto"))
            {
                return TypeExpression::MakeAnyWidth(std::string(fnName));
            }
        }
    }

    return std::nullopt;
}

std::optional<std::int64_t> ExtractComptimeIntFromNode(
    const Node* node,
    const ComptimeResolver::Context& ctx,
    bool& usedTypeInfo
)
{
    if (!node) return std::nullopt;

    switch (node->GetType())
    {
        case NodeType::Literal:
        {
            const auto& lit = static_cast<const LiteralNode&>(*node);
            if (lit.Value.Type == TokenType::Number)
            {
                return ParseIntLiteral(lit.Value.Text);
            }
            return std::nullopt;
        }

        case NodeType::Size:
        {
            const auto& sizeOf = static_cast<const SizeNode&>(*node);
            std::optional<Type> resolved;
            if (!sizeOf.Children.empty() && sizeOf.Children[0] && ctx.AnalyzeNodeType)
            {
                resolved = ctx.AnalyzeNodeType(sizeOf.Children[0].get());
            }
            else
            {
                const TypeExpression expr = TypeExpressionParser::Parse(sizeOf.Type.Text);
                resolved = ComptimeResolver::ResolveTypeExpression(expr, ctx);
            }
            if (resolved && resolved->IsValid())
            {
                usedTypeInfo = true;
                return static_cast<std::int64_t>(
                    sizeOf.IsBitsof ? resolved->Bits : resolved->GetByteSize());
            }
            return std::nullopt;
        }

        case NodeType::FunctionCall:
        {
            const auto& call = static_cast<const FunctionCallNode&>(*node);
            if (StripScopePrefix(call.Name.Text) == "typeof" &&
                call.Children.size() == 1 &&
                call.Children[0] &&
                ctx.AnalyzeNodeType)
            {
                if (const auto t = ctx.AnalyzeNodeType(call.Children[0].get()); t && t->IsValid())
                {
                    usedTypeInfo = true;
                    return static_cast<std::int64_t>(t->Bits);
                }
            }
            return std::nullopt;
        }

        case NodeType::VariableCall:
        {
            const auto& var = static_cast<const VariableCallNode&>(*node);
            if (ctx.ResolveName)
            {
                if (const auto t = ctx.ResolveName(var.Name.Text); t && t->IsValid())
                {
                    usedTypeInfo = true;
                    return static_cast<std::int64_t>(t->Bits);
                }
            }
            return std::nullopt;
        }

        case NodeType::Binary:
        {
            const auto& bin = static_cast<const BinaryNode&>(*node);
            if (bin.Children.size() < 2) return std::nullopt;
            auto l = ExtractComptimeIntFromNode(bin.Children[0].get(), ctx, usedTypeInfo);
            auto r = ExtractComptimeIntFromNode(bin.Children[1].get(), ctx, usedTypeInfo);
            if (!l || !r) return std::nullopt;
            switch (bin.Operation)
            {
                case BinaryOperation::Add: return *l + *r;
                case BinaryOperation::Sub: return *l - *r;
                case BinaryOperation::Mul: return *l * *r;
                case BinaryOperation::Div: return *r != 0 ? std::optional<std::int64_t>(*l / *r) : std::nullopt;
                default: return std::nullopt;
            }
        }

        default:
            return std::nullopt;
    }
}

} // namespace

std::optional<Type> ComptimeResolver::ResolveTypeExpression(
    const TypeExpression& expr,
    const Context& ctx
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
            // Uma classe de largura livre nao tem largura fixa isolada;
            // e usada em padroes/constrangimentos (ex.: T == i(auto)).
            return std::nullopt;
        }

        case TypeExpressionKind::Typeof:
        {
            if (expr.Text.empty() || !ctx.EvaluateTypeof)
            {
                return std::nullopt;
            }
            return ctx.EvaluateTypeof(expr.Text);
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
            if (!expr.Left || !expr.Right) return std::nullopt;
            const auto cond = EvaluateConditionText(expr.Text, ctx);
            if (!cond.has_value()) return std::nullopt;
            return ResolveTypeExpression(*cond ? *expr.Left : *expr.Right, ctx);
        }

        case TypeExpressionKind::Where:
        {
            if (!expr.Left) return std::nullopt;
            const auto base = ResolveTypeExpression(*expr.Left, ctx);
            if (!base || !base->IsValid()) return std::nullopt;
            const auto ok = EvaluateConditionText(expr.Text, ctx, &(*base));
            if (ok.has_value() && *ok)
            {
                return base;
            }
            return std::nullopt;
        }

        case TypeExpressionKind::Constraint:
        {
            const auto ok = EvaluateConditionText(expr.Text, ctx);
            if (!ok.has_value() || !*ok)
            {
                return std::nullopt;
            }
            // Extrai o lado esquerdo da comparacao como o tipo constrangido (ex.: T > 32 -> T).
            for (const std::string_view op : { ">=", "<=", "==", "!=", ">", "<" })
            {
                if (const std::size_t pos = FindTopLevelOp(expr.Text, op); pos != npos)
                {
                    const TypeExpression lhsExpr = TypeExpressionParser::Parse(
                        Trim(std::string_view(expr.Text).substr(0, pos)));
                    return ResolveTypeExpression(lhsExpr, ctx);
                }
            }
            return std::nullopt;
        }
    }

    return std::nullopt;
}

bool ComptimeResolver::MatchesTypePattern(
    const Type& concrete,
    const TypeExpression& pattern,
    const Context& ctx
)
{
    if (!concrete.IsValid()) return false;

    if (pattern.Kind == TypeExpressionKind::AnyWidth)
    {
        return !pattern.Text.empty() && MatchAnyWidth(concrete, pattern.Text[0]);
    }

    if (pattern.Kind == TypeExpressionKind::Alternate)
    {
        return (pattern.Left && MatchesTypePattern(concrete, *pattern.Left, ctx)) ||
            (pattern.Right && MatchesTypePattern(concrete, *pattern.Right, ctx));
    }

    if (pattern.Kind == TypeExpressionKind::Name && ctx.ResolveTypePattern)
    {
        if (const auto expanded = ctx.ResolveTypePattern(pattern.Text))
        {
            return MatchesTypePattern(concrete, *expanded, ctx);
        }
    }

    const auto resolvedPattern = ResolveTypeExpression(pattern, ctx);
    return resolvedPattern.has_value() && resolvedPattern->IsValid() &&
        concrete == *resolvedPattern;
}

std::optional<bool> ComptimeResolver::EvaluateConditionText(
    std::string_view text,
    const Context& ctx,
    const Type* subjectType
)
{
    text = StripOuterParens(text);
    if (text.empty()) return std::nullopt;

    if (text == "true") return true;
    if (text == "false") return false;

    // Operadores logicos || e &&
    if (const std::size_t orPos = FindTopLevelOp(text, "||"); orPos != npos)
    {
        const auto l = EvaluateConditionText(text.substr(0, orPos), ctx, subjectType);
        const auto r = EvaluateConditionText(text.substr(orPos + 2), ctx, subjectType);
        if (l && r) return *l || *r;
        return std::nullopt;
    }

    if (const std::size_t andPos = FindTopLevelOp(text, "&&"); andPos != npos)
    {
        const auto l = EvaluateConditionText(text.substr(0, andPos), ctx, subjectType);
        const auto r = EvaluateConditionText(text.substr(andPos + 2), ctx, subjectType);
        if (l && r) return *l && *r;
        return std::nullopt;
    }

    if (text.front() == '!' && (text.size() < 2 || text[1] != '='))
    {
        if (const auto inner = EvaluateConditionText(text.substr(1), ctx, subjectType))
        {
            return !*inner;
        }
        return std::nullopt;
    }

    // Comparacoes: ==, !=, >=, <=, >, <
    for (const std::string_view op : { ">=", "<=", "==", "!=", ">", "<" })
    {
        const std::size_t pos = FindTopLevelOp(text, op);
        if (pos == npos) continue;

        const std::string_view lhsText = Trim(text.substr(0, pos));
        const std::string_view rhsText = Trim(text.substr(pos + op.size()));

        if (op == "==" || op == "!=")
        {
            const TypeExpression rhsExpr = TypeExpressionParser::Parse(rhsText);
            std::optional<Type> lhsType;
            if (lhsText.empty() && subjectType && subjectType->IsValid())
            {
                lhsType = *subjectType;
            }
            else
            {
                const TypeExpression lhsExpr = TypeExpressionParser::Parse(lhsText);
                lhsType = ResolveTypeExpression(lhsExpr, ctx);
            }

            if (lhsType && lhsType->IsValid())
            {
                if (rhsExpr.Kind == TypeExpressionKind::AnyWidth)
                {
                    const bool match = MatchesTypePattern(*lhsType, rhsExpr, ctx);
                    return op == "==" ? match : !match;
                }
                if (const auto rhsType = ResolveTypeExpression(rhsExpr, ctx);
                    rhsType && rhsType->IsValid())
                {
                    const bool match = (*lhsType == *rhsType);
                    return op == "==" ? match : !match;
                }
            }
        }

        bool usedType = false;
        const auto lhsVal = EvaluateIntText(lhsText, ctx, subjectType, usedType);
        const auto rhsVal = EvaluateIntText(rhsText, ctx, subjectType, usedType);
        if (lhsVal && rhsVal)
        {
            return ApplyComparison(op, *lhsVal, *rhsVal);
        }
        return std::nullopt;
    }

    return std::nullopt;
}

std::optional<bool> ComptimeResolver::EvaluateConditionNode(
    const Node* node,
    const Context& ctx
)
{
    if (!node) return std::nullopt;

    if (node->GetType() == NodeType::Unary)
    {
        const auto& unary = static_cast<const UnaryNode&>(*node);
        if (unary.Operation == UnaryOperation::LogicalNot && !unary.Children.empty())
        {
            if (const auto inner = EvaluateConditionNode(unary.Children[0].get(), ctx))
            {
                return !*inner;
            }
        }
        return std::nullopt;
    }

    if (node->GetType() != NodeType::Binary)
    {
        return std::nullopt;
    }

    const auto& bin = static_cast<const BinaryNode&>(*node);
    if (bin.Children.size() < 2)
    {
        return std::nullopt;
    }

    if (bin.Operation == BinaryOperation::LogicalAnd ||
        bin.Operation == BinaryOperation::LogicalOr)
    {
        const auto l = EvaluateConditionNode(bin.Children[0].get(), ctx);
        const auto r = EvaluateConditionNode(bin.Children[1].get(), ctx);
        if (l && r)
        {
            return bin.Operation == BinaryOperation::LogicalAnd ? (*l && *r) : (*l || *r);
        }
        return std::nullopt;
    }

    if (bin.Operation == BinaryOperation::Eq || bin.Operation == BinaryOperation::Ne)
    {
        const auto lhsPat = ExtractTypePatternFromNode(bin.Children[0].get(), ctx);
        const auto rhsPat = ExtractTypePatternFromNode(bin.Children[1].get(), ctx);
        if (lhsPat && rhsPat)
        {
            if (const auto lhsType = ResolveTypeExpression(*lhsPat, ctx);
                lhsType && lhsType->IsValid())
            {
                const bool match = MatchesTypePattern(*lhsType, *rhsPat, ctx);
                return bin.Operation == BinaryOperation::Eq ? match : !match;
            }
            if (const auto rhsType = ResolveTypeExpression(*rhsPat, ctx);
                rhsType && rhsType->IsValid())
            {
                const bool match = MatchesTypePattern(*rhsType, *lhsPat, ctx);
                return bin.Operation == BinaryOperation::Eq ? match : !match;
            }
        }
    }

    switch (bin.Operation)
    {
        case BinaryOperation::Eq:
        case BinaryOperation::Ne:
        case BinaryOperation::Gt:
        case BinaryOperation::Ge:
        case BinaryOperation::Lt:
        case BinaryOperation::Le:
        {
            bool usedType = false;
            const auto l = ExtractComptimeIntFromNode(bin.Children[0].get(), ctx, usedType);
            const auto r = ExtractComptimeIntFromNode(bin.Children[1].get(), ctx, usedType);
            if (usedType && l && r)
            {
                return ApplyBinaryComparison(bin.Operation, *l, *r);
            }
            return std::nullopt;
        }
        default:
            return std::nullopt;
    }
}

} // namespace Emux
