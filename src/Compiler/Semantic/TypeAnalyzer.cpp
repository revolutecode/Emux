#include "Emux/Compiler/Semantic/TypeAnalyzer.hpp"
#include "Emux/Compiler/Semantic/SemanticAnalyzer.hpp"
#include "Emux/Compiler/AST/ASTClone.hpp"

#include <Emux/Compiler/Diagnostics.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Utilities/BigInt.hpp>

#include <charconv>
#include <cctype>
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
#include "Emux/Compiler/AST/LiteralNode.hpp"
#include "Emux/Compiler/AST/SizeNode.hpp"
#include "Emux/Compiler/AST/StructNode.hpp"
#include "Emux/Compiler/AST/UnaryNode.hpp"
#include "Emux/Compiler/AST/UsingNode.hpp"
#include "Emux/Compiler/Module.hpp"
#include "Emux/Compiler/Semantic/TypeContext.hpp"
#include "Emux/Compiler/Semantic/TypeExpressionParser.hpp"
#include "Emux/Compiler/Semantic/SemanticSupport.hpp"

#include <Emux/Compiler/Semantic/StructLayout.hpp>

namespace
{

// Alinhamento natural de um campo pela largura em bits (sem [[packed]]):
// <=8 -> 1, 9..16 -> 2, 17..32 -> 4, 33..64 -> 8. Acima de 64 usa 8.
std::uint32_t NaturalFieldAlign(std::uint32_t bits)
{
    if (bits <= 8) return 1;
    if (bits <= 16) return 2;
    if (bits <= 32) return 4;
    return 8;
}

std::uint32_t RoundUpTo(std::uint32_t value, std::uint32_t align)
{
    if (align <= 1) return value;
    return ((value + align - 1) / align) * align;
}

// Le o N de [[align(N)]]: decimal, potencia de dois, 1..4096. Devolve 0 quando
// invalido (o chamador diagnostica).
std::uint32_t ParseAlignValue(std::string_view text)
{
    if (text.empty()) return 0;
    std::uint32_t value = 0;
    for (char c : text)
    {
        if (c < '0' || c > '9') return 0;
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
        if (value > 4096) return 0;
    }
    if (value == 0) return 0;
    if ((value & (value - 1)) != 0) return 0;
    return value;
}

} // namespace

namespace Emux
{

namespace
{

// Resolve um tipo primitivo Emux diretamente a partir do identificador:
// void, uN/UN, iN/IN, fN/FN, qN.S/QN.S e bN/BN.
std::optional<Type> ParsePrimitiveType(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);

    if (text.empty()) return std::nullopt;
    if (text == "void") return Type::MakeVoid();
    if (text.size() < 2) return std::nullopt;

    TypeKind kind = TypeKind::Invalid;
    switch (text[0])
    {
        case 'u': case 'U': kind = TypeKind::Unsigned; break;
        case 'i': case 'I': kind = TypeKind::Signed; break;
        case 'f': case 'F': kind = TypeKind::Float; break;
        case 'q': case 'Q': kind = TypeKind::Fixed; break;
        case 'b': case 'B': kind = TypeKind::Buffer; break;
        default: return std::nullopt;
    }

    std::uint64_t amount = 0;
    std::uint64_t scale = 0;
    std::string_view number = text.substr(1);

    if (kind == TypeKind::Fixed)
    {
        const std::size_t dot = number.find('.');
        if (dot == std::string_view::npos) return std::nullopt;

        const std::string_view scaleText = number.substr(dot + 1);
        number = number.substr(0, dot);
        if (number.empty() || scaleText.empty()) return std::nullopt;

        const auto scaleResult = std::from_chars(
            scaleText.data(), scaleText.data() + scaleText.size(), scale);
        if (scaleResult.ec != std::errc{} ||
            scaleResult.ptr != scaleText.data() + scaleText.size())
        {
            return std::nullopt;
        }
    }

    const auto amountResult = std::from_chars(
        number.data(), number.data() + number.size(), amount);
    if (amountResult.ec != std::errc{} ||
        amountResult.ptr != number.data() + number.size() ||
        amount == 0)
    {
        return std::nullopt;
    }

    const bool isBytes = std::isupper(static_cast<unsigned char>(text[0])) != 0;
    constexpr std::uint64_t maxArithmeticBits = UINT32_MAX;
    constexpr std::uint64_t maxBufferBits = 8ull * 1024 * 1024;

    std::uint64_t bits = 0;
    if (kind == TypeKind::Fixed && isBytes)
    {
        constexpr std::uint64_t maxByteComponent = maxArithmeticBits / 8;
        if (amount > maxByteComponent || scale > maxByteComponent) return std::nullopt;
        bits = amount * 8;
        scale = scale * 8;
    }
    else
    {
        bits = isBytes ? amount * 8 : amount;
    }

    if (bits == 0) return std::nullopt;

    switch (kind)
    {
        case TypeKind::Fixed:
            if (bits > maxArithmeticBits || scale == 0 || scale >= bits) return std::nullopt;
            return Type::MakeFixed(
                static_cast<std::uint32_t>(bits),
                static_cast<std::uint32_t>(scale));
        case TypeKind::Buffer:
            if (bits > maxBufferBits) return std::nullopt;
            return Type{kind, static_cast<std::uint32_t>(bits)};
        case TypeKind::Float:
            if (bits < 16 || bits % 8 != 0 || bits > maxArithmeticBits) return std::nullopt;
            return Type{kind, static_cast<std::uint32_t>(bits)};
        default:
            if (bits > maxArithmeticBits) return std::nullopt;
            return Type{kind, static_cast<std::uint32_t>(bits)};
    }
}

// Resolve apenas o que nao depende de nomes nem de comptime: primitivos,
// genericos embutidos (atomic/future), ponteiros, ponteiros de funcao e arrays
// de tamanho literal sobre primitivos. Qualquer nome (using, struct, template)
// devolve nullopt e fica diferido.
std::optional<Type> ResolveObvious(
    const TypeExpression& expression,
    std::uint32_t pointerBits
)
{
    switch (expression.Kind)
    {
        case TypeExpressionKind::Name:
            return ParsePrimitiveType(expression.Text);

        case TypeExpressionKind::Generic:
        {
            if (!expression.Left || expression.Left->Text.empty()) return std::nullopt;
            std::string base = expression.Left->Text;
            for (char& c : base)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if ((base == "future" || base == "atomic") &&
                expression.Text.size() >= 2 &&
                expression.Text.front() == '<' &&
                expression.Text.back() == '>')
            {
                const TypeExpression innerExpr = TypeExpressionParser::Parse(
                    std::string_view(expression.Text).substr(1, expression.Text.size() - 2));
                const auto inner = ResolveObvious(innerExpr, pointerBits);
                if (!inner || !inner->IsValid()) return std::nullopt;
                return base == "future"
                    ? Type::MakeFuture(*inner, pointerBits)
                    : Type::MakeAtomic(*inner);
            }
            return std::nullopt;
        }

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

        case TypeExpressionKind::FunctionPointer:
        {
            if (!expression.Left) return std::nullopt;
            std::vector<Type> params;
            params.reserve(expression.Params.size());
            for (const TypeExpression& p : expression.Params)
            {
                const auto resolved = ResolveObvious(p, pointerBits);
                if (!resolved || !resolved->IsValid()) return std::nullopt;
                params.push_back(*resolved);
            }
            const auto ret = ResolveObvious(*expression.Left, pointerBits);
            if (!ret || !ret->IsValid()) return std::nullopt;
            return Type::MakeFunctionPointer(*ret, params, pointerBits);
        }

        case TypeExpressionKind::Any:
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

bool CollectAnyWidthClasses(const TypeExpression& expr, std::string& classes)
{
    if (expr.Kind == TypeExpressionKind::AnyWidth && !expr.Text.empty())
    {
        classes.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(expr.Text[0]))));
        return true;
    }
    if (expr.Kind == TypeExpressionKind::Alternate && expr.Left && expr.Right)
    {
        return CollectAnyWidthClasses(*expr.Left, classes) &&
            CollectAnyWidthClasses(*expr.Right, classes);
    }
    return false;
}

void ScanDeclInitializers(
    const Node* node,
    std::string_view fullName,
    std::string_view simpleName,
    bool& sawNegative,
    std::uint64_t& maxUnsigned,
    std::int64_t& minSigned,
    std::int64_t& maxSigned)
{
    if (!node) return;

    auto matchAliasName = [&](std::string_view text) -> bool
    {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
        return text == fullName || text == simpleName;
    };

    switch (node->GetType())
    {
        case NodeType::Declaration:
        {
            const auto& decl = static_cast<const DeclarationNode&>(*node);
            if (matchAliasName(decl.Type.Text) && !decl.Children.empty() && decl.Children[0])
            {
                const Node* init = decl.Children[0].get();
                bool neg = false;
                if (init->GetType() == NodeType::Unary)
                {
                    const auto& un = static_cast<const UnaryNode&>(*init);
                    if (un.Operation == UnaryOperation::Neg && !un.Children.empty())
                    {
                        neg = true;
                        init = un.Children[0].get();
                    }
                }
                if (init && init->GetType() == NodeType::Literal)
                {
                    const auto& lit = static_cast<const LiteralNode&>(*init);
                    if (lit.Value.Type == TokenType::Number)
                    {
                        std::uint64_t mag = 0;
                        const auto& s = lit.Value.Text;
                        const auto res = std::from_chars(s.data(), s.data() + s.size(), mag);
                        if (res.ec == std::errc{} && res.ptr == s.data() + s.size())
                        {
                            if (neg)
                            {
                                sawNegative = true;
                                const std::int64_t sv = -static_cast<std::int64_t>(mag);
                                if (sv < minSigned) minSigned = sv;
                            }
                            else
                            {
                                if (mag > maxUnsigned) maxUnsigned = mag;
                                if (mag <= static_cast<std::uint64_t>(INT64_MAX))
                                {
                                    const std::int64_t sv = static_cast<std::int64_t>(mag);
                                    if (sv > maxSigned) maxSigned = sv;
                                }
                                else
                                {
                                    maxSigned = INT64_MAX;
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        case NodeType::Block:
        {
            const auto& block = static_cast<const BlockNode&>(*node);
            for (const auto& stmt : block.Statements)
                ScanDeclInitializers(stmt.get(), fullName, simpleName, sawNegative, maxUnsigned, minSigned, maxSigned);
            return;
        }
        case NodeType::If:
        {
            const auto& ifn = static_cast<const IfNode&>(*node);
            ScanDeclInitializers(ifn.Then.get(), fullName, simpleName, sawNegative, maxUnsigned, minSigned, maxSigned);
            ScanDeclInitializers(ifn.Else.get(), fullName, simpleName, sawNegative, maxUnsigned, minSigned, maxSigned);
            return;
        }
        case NodeType::While:
        {
            const auto& wn = static_cast<const WhileNode&>(*node);
            ScanDeclInitializers(wn.Body.get(), fullName, simpleName, sawNegative, maxUnsigned, minSigned, maxSigned);
            return;
        }
        case NodeType::For:
        {
            const auto& fn = static_cast<const ForNode&>(*node);
            ScanDeclInitializers(fn.Init.get(), fullName, simpleName, sawNegative, maxUnsigned, minSigned, maxSigned);
            ScanDeclInitializers(fn.Body.get(), fullName, simpleName, sawNegative, maxUnsigned, minSigned, maxSigned);
            return;
        }
        default:
            break;
    }

    for (const auto& child : node->Children)
    {
        ScanDeclInitializers(child.get(), fullName, simpleName, sawNegative, maxUnsigned, minSigned, maxSigned);
    }
}

std::uint32_t MinBitsForSigned(std::int64_t val)
{
    if (val == 0) return 2;
    std::uint32_t bits = 2;
    while (true)
    {
        const std::int64_t minV = -(std::int64_t(1) << (bits - 1));
        const std::int64_t maxV = (std::int64_t(1) << (bits - 1)) - 1;
        if (val >= minV && val <= maxV) return bits;
        if (bits >= 64) return 64;
        ++bits;
    }
}

std::uint32_t MinBitsForUnsigned(std::uint64_t val)
{
    if (val == 0) return 1;
    std::uint32_t bits = 1;
    while (true)
    {
        const std::uint64_t maxV = (std::uint64_t(1) << bits) - 1;
        if (val <= maxV) return bits;
        if (bits >= 64) return 64;
        ++bits;
    }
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

        case TypeExpressionKind::Generic:
        {
            if (!expr.Left || expr.Left->Text.empty()) return std::nullopt;
            std::string base = expr.Left->Text;
            for (char& c : base)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if ((base == "future" || base == "atomic") &&
                expr.Text.size() >= 2 && expr.Text.front() == '<' &&
                expr.Text.back() == '>')
            {
                const TypeExpression innerExpr = TypeExpressionParser::Parse(
                    std::string_view(expr.Text).substr(1, expr.Text.size() - 2));
                const auto inner = ResolveTypeExpression(innerExpr, ctx);
                if (!inner || !inner->IsValid()) return std::nullopt;
                return base == "future"
                    ? Type::MakeFuture(*inner, ctx.PointerBits)
                    : Type::MakeAtomic(*inner);
            }
            return std::nullopt;
        }

        case TypeExpressionKind::Any:
        {
            return std::nullopt;
        }

        case TypeExpressionKind::FunctionPointer:
        {
            if (!expr.Left) return std::nullopt;
            std::vector<Type> params;
            params.reserve(expr.Params.size());
            for (const TypeExpression& p : expr.Params)
            {
                const auto resolved = ResolveTypeExpression(p, ctx);
                if (!resolved || !resolved->IsValid()) return std::nullopt;
                params.push_back(*resolved);
            }
            const auto ret = ResolveTypeExpression(*expr.Left, ctx);
            if (!ret || !ret->IsValid()) return std::nullopt;
            return Type::MakeFunctionPointer(*ret, params, ctx.PointerBits);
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

    if (pattern.Kind == TypeExpressionKind::Any)
    {
        return true;
    }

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

    if (pattern.Kind == TypeExpressionKind::Pointer)
    {
        const Type repr = concrete.Representation();
        if (!repr.IsPointer() || !repr.SubType || !pattern.Left) return false;
        return MatchesTypePattern(*repr.SubType, *pattern.Left, ctx);
    }

    if (pattern.Kind == TypeExpressionKind::Array)
    {
        const Type repr = concrete.Representation();
        if (!repr.IsArray() || !repr.SubType || !pattern.Left) return false;
        if (pattern.ArrayKind == ArraySizeKind::Fixed &&
            pattern.ArrayCount > 0 &&
            repr.ElementCount != pattern.ArrayCount)
        {
            return false;
        }
        return MatchesTypePattern(*repr.SubType, *pattern.Left, ctx);
    }

    if (pattern.Kind == TypeExpressionKind::Where)
    {
        return pattern.Left && MatchesTypePattern(concrete, *pattern.Left, ctx);
    }

    if (pattern.Kind == TypeExpressionKind::Name && ctx.ResolveName)
    {
        if (const auto expanded = ctx.ResolveName(pattern.Text); expanded && expanded->IsValid())
        {
            if (!expanded->Name.empty() && expanded->Name != pattern.Text)
            {
                const TypeExpression expandedExpr = TypeExpressionParser::Parse(expanded->Name);
                return MatchesTypePattern(concrete, expandedExpr, ctx);
            }
            return concrete == *expanded;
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

// ============================================================================
// Construtor e metodos de inferencia de largura
// ============================================================================

TypeAnalyzer::TypeAnalyzer(
    SemanticContext& semantic,
    Diagnostics& diagnostics,
    std::uint32_t pointerBits,
    TypeContext* types,
    class Program* program)
    : m_Semantic(semantic)
    , m_Diagnostics(diagnostics)
    , m_PointerBits(pointerBits)
    , m_Types(types)
    , m_Program(program)
{
}

void TypeAnalyzer::RegisterStructs(class Program& program)
{
    m_StructNodes.clear();

    // Primeira passagem: regista o nome de cada struct (tipo placeholder) para
    // que um campo de struct aninhada resolva independentemente da ordem.
    for (Node* child : TopLevelNodes(program))
    {
        if (!child || child->GetType() != NodeType::Struct)
        {
            continue;
        }

        StructNode& node = static_cast<StructNode&>(*child);
        const std::string key = node.Name.Text;

        if (m_Semantic.Structs.contains(key) ||
            m_Semantic.TypeAliases.contains(key) ||
            m_Semantic.ResolvedTypes.contains(key))
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0202_RedeclaredSymbol,
                DiagnosticLevel::Error,
                node.Name.Location,
                "Type '" + node.Name.Text + "' already defined."
            );
            continue;
        }

        if (node.IsTemplate())
        {
            m_StructTemplates.emplace(key, &node);
            // Regista no mundo partilhado para visibilidade cross-module.
            // Chave qualificada: 'Modulo::Nome' (key ja vem qualificada pelo parser).
            if (m_World)
            {
                std::string qualifiedKey = key;
                StructTemplateInfo sti;
                sti.Node = &node;
                sti.OwnerModule = m_Semantic.ModuleName;
                sti.IsExported = node.IsExported;
                m_World->StructTemplates.emplace(std::move(qualifiedKey), std::move(sti));
            }
            continue;
        }

        StructInfo info;
        info.Name = key;
        info.Packed = node.Attrs.Has(AttrId::Packed);
        info.IsExported = node.IsExported;
        info.Unrestricted =
            node.Attrs.BoolValue(AttrId::Restrict) == false;
        if (node.BaseName.has_value())
        {
            info.BaseName = node.BaseName->Text;
        }

        m_Semantic.Structs.emplace(key, std::move(info));
        m_Semantic.ResolvedTypes.emplace(key, Type::MakeNominal(key, Type::MakeBuffer(0)));
        m_StructNodes.emplace(key, &node);

        // Regista m�todos Go-style associados a esta struct.
        auto& si = m_Semantic.Structs[key];
        for (auto& methodDecl : node.Methods)
        {
            StructMethod sm;
            sm.Name = methodDecl.Function->Name.Text;
            sm.ReceiverName = methodDecl.ReceiverName.Text;
            sm.IsPointerReceiver = methodDecl.IsPointerReceiver;
            si.Methods.push_back(std::move(sm));
        }
    }

    // Segunda passagem: calcula os layouts (recursivo para structs aninhadas).
    for (Node* child : TopLevelNodes(program))
    {
        if (!child || child->GetType() != NodeType::Struct)
        {
            continue;
        }

        StructNode& sn = static_cast<StructNode&>(*child);
        if (sn.IsTemplate())
        {
            continue;
        }

        ComputeStructLayout(sn);
    }

    // Terceira passagem: regista metodos Go-style declarados fora da struct
    // (ex.: global (p : Point) add(i : i32) i32 { ... }).
    for (Node* child : TopLevelNodes(program))
    {
        if (!child || child->GetType() != NodeType::Function)
        {
            continue;
        }
        auto& fn = static_cast<FunctionNode&>(*child);
        if (!fn.IsMethod)
        {
            continue;
        }
        auto siIt = m_Semantic.Structs.find(fn.ReceiverType.Text);
        if (siIt == m_Semantic.Structs.end())
        {
            continue;
        }
        StructMethod sm;
        sm.Name = fn.MethodShortName.Text;
        sm.ReceiverName = fn.ReceiverName.Text;
        sm.IsPointerReceiver = fn.IsPointerReceiver;
        siIt->second.Methods.push_back(std::move(sm));
    }
}

void TypeAnalyzer::ComputeStructLayout(
    StructNode& node
)
{
    const std::string key = node.Name.Text;
    auto infoIt = m_Semantic.Structs.find(key);
    if (infoIt == m_Semantic.Structs.end())
    {
        return; // nome duplicado, ja diagnosticado
    }

    StructInfo& info = infoIt->second;
    if (info.LaidOut)
    {
        return;
    }

    if (!m_ComputingStructs.insert(key).second)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Circular struct layout: '" + node.Name.Text + "' contains itself by value."
        );
        return;
    }

    const std::string scope = ScopePrefixOf(node.Name.Text);
    const bool packed = info.Packed;

    std::uint32_t alignOverride = 0;
    if (node.Attrs.Has(AttrId::Align))
    {
        alignOverride = ParseAlignValue(node.Attrs.Value(AttrId::Align));
        if (alignOverride == 0)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "[[align(N)]] on struct '" + node.Name.Text +
                "' requires a power-of-two byte count between 1 and 4096."
            );
        }
    }

    std::uint32_t offset = 0;
    std::uint32_t maxFieldAlign = 1;
    bool failed = false;
    std::vector<StructField> fields;

    if (!info.BaseName.empty())
    {
        std::string baseKey = scope.empty()
            ? info.BaseName
            : scope + "::" + info.BaseName;
        if (!m_Semantic.Structs.contains(baseKey))
        {
            baseKey = info.BaseName;
        }

        auto baseNodeIt = m_StructNodes.find(baseKey);
        if (baseNodeIt == m_StructNodes.end())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Base struct '" + info.BaseName + "' not found for '" +
                node.Name.Text + "'."
            );
            m_ComputingStructs.erase(key);
            m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
            node.EvaluatedType = Type::MakeInvalid();
            return;
        }

        ComputeStructLayout(*baseNodeIt->second);

        const auto baseInfoIt = m_Semantic.Structs.find(baseKey);
        if (baseInfoIt == m_Semantic.Structs.end() ||
            !baseInfoIt->second.LaidOut)
        {
            m_ComputingStructs.erase(key);
            m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
            node.EvaluatedType = Type::MakeInvalid();
            return;
        }

        info.BaseName = baseKey;

        const StructInfo& base = baseInfoIt->second;
        for (const StructField& bf : base.Fields)
        {
            fields.push_back(bf);
        }
        offset = base.SizeBytes;
        maxFieldAlign = std::max(maxFieldAlign, base.Align);
    }

    for (auto& field : node.Fields)
    {
        auto resolved = ResolveType(field.Type.Text, scope);
        if (!resolved.has_value() || !resolved->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                field.Type.Location,
                "Unknown or invalid type '" + field.Type.Text +
                "' in field '" + field.Name.Text + "' of struct '" + node.Name.Text + "'."
            );
            failed = true;
            continue;
        }

        Type fieldType = *resolved;

        if (fieldType.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                field.Type.Location,
                "Field '" + field.Name.Text + "' cannot have void type."
            );
            failed = true;
            continue;
        }

        if (Emux::IsStructType(m_Semantic, fieldType))
        {
            const std::string nestedKey = fieldType.Name;
            if (auto nestedNode = m_StructNodes.find(nestedKey); nestedNode != m_StructNodes.end())
            {
                ComputeStructLayout(*nestedNode->second);
            }
            if (auto updated = m_Semantic.ResolvedTypes.find(nestedKey);
                updated != m_Semantic.ResolvedTypes.end() && updated->second.IsValid())
            {
                fieldType = updated->second;
            }
        }

        std::uint32_t fieldAlign;
        if (field.Attrs.Has(AttrId::Align))
        {
            fieldAlign = ParseAlignValue(field.Attrs.Value(AttrId::Align));
            if (fieldAlign == 0)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    field.Name.Location,
                    "[[align(N)]] on field '" + field.Name.Text +
                    "' requires a power-of-two byte count between 1 and 4096."
                );
                fieldAlign = packed ? 1 : NaturalFieldAlign(fieldType.IsArray() ? fieldType.SubType->Bits : fieldType.Bits);
            }
        }
        else if (const StructInfo* nested = Emux::FindStruct(m_Semantic, fieldType))
        {
            fieldAlign = packed ? 1 : nested->Align;
        }
        else if (fieldType.IsArray())
        {
            fieldAlign = packed ? 1 : NaturalFieldAlign(fieldType.SubType->Bits);
        }
        else
        {
            fieldAlign = packed ? 1 : NaturalFieldAlign(fieldType.Bits);
        }

        maxFieldAlign = std::max(maxFieldAlign, fieldAlign);
        offset = RoundUpTo(offset, fieldAlign);

        StructField resolvedField;
        resolvedField.Name = field.Name.Text;
        resolvedField.Ty = fieldType;
        resolvedField.OffsetBytes = offset;
        fields.push_back(std::move(resolvedField));

        offset += fieldType.GetByteSize();
    }

    m_ComputingStructs.erase(key);

    if (failed)
    {
        m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    if (fields.empty())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Struct '" + node.Name.Text + "' must have at least one field."
        );
        m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    // Em C (Win64 / System V AMD64 / i386), o alinhamento natural de uma struct
    // e o maior alinhamento entre os seus campos — sem piso na palavra nativa.
    // [[packed]] forca alinhamento 1 (equivalente a #pragma pack(1)).
    const std::uint32_t structAlign = alignOverride != 0
        ? alignOverride
        : (packed ? 1 : maxFieldAlign);

    info.Fields = std::move(fields);
    info.Align = structAlign;
    info.SizeBytes = RoundUpTo(offset, structAlign);
    info.LaidOut = true;

    node.EvaluatedType = Type::MakeNominal(key, Type::MakeBuffer(info.SizeBytes * 8));
    m_Semantic.ResolvedTypes[key] = node.EvaluatedType;
}

ComptimeResolver::Context TypeAnalyzer::MakeComptimeContext(
    std::string_view scopePrefix,
    std::function<std::optional<Type>(std::string_view)> evaluateTypeof,
    std::function<std::optional<Type>(const Node*)> analyzeNodeType)
{
    ComptimeResolver::Context ctx;
    ctx.PointerBits = m_PointerBits;
    const std::string scope = scopePrefix.empty() ? std::string(scopePrefix) : std::string(scopePrefix);
    ctx.ScopePrefix = scope;

    ctx.ResolveName = [this, scope](std::string_view name) -> std::optional<Type>
    {
        const TypeExpression expr = TypeExpressionParser::Parse(name);
        if (expr.Kind != TypeExpressionKind::Name)
        {
            return ResolveTypeExpression(expr, MakeTypeResolverContext(scope));
        }
        return ResolveType(name, scope);
    };

    ctx.ResolveTypePattern = [this, scope](std::string_view name) -> std::optional<TypeExpression>
    {
        const std::string base(name);
        const TypeAliasDefinition* found = nullptr;

        if (!scope.empty())
        {
            if (auto it = m_Semantic.TypeAliases.find(scope + "::" + base);
                it != m_Semantic.TypeAliases.end())
            {
                found = &it->second;
            }
        }
        if (!found)
        {
            if (auto it = m_Semantic.TypeAliases.find(base);
                it != m_Semantic.TypeAliases.end())
            {
                found = &it->second;
            }
        }
        if (!found)
        {
            for (const auto& [k, def] : m_Semantic.TypeAliases)
            {
                const auto sep = k.rfind("::");
                const std::string_view simple = sep == std::string::npos
                    ? std::string_view(k)
                    : std::string_view(k).substr(sep + 2);
                if (simple == base)
                {
                    if (found) return std::nullopt;
                    found = &def;
                }
            }
        }

        if (!found || found->IsConst) return std::nullopt;
        const TypeExpression expr = TypeExpressionParser::Parse(found->Target);
        if (ContainsAnyWidth(expr))
        {
            return expr;
        }
        return std::nullopt;
    };

    ctx.EvaluateTypeof = std::move(evaluateTypeof);
    ctx.AnalyzeNodeType = std::move(analyzeNodeType);

    ctx.EvaluateInt = [this, scope](std::string_view name) -> std::optional<std::int64_t>
    {
        const std::string key(name);
        auto tryEnum = [&](const std::string& k) -> std::optional<std::int64_t>
        {
            if (auto it = m_Semantic.EnumElements.find(k);
                it != m_Semantic.EnumElements.end() && it->second.Value.has_value())
            {
                return it->second.Value->ToInt64();
            }
            return std::nullopt;
        };

        if (auto v = tryEnum(key)) return v;
        if (!scope.empty())
        {
            if (auto v = tryEnum(scope + "::" + key)) return v;
        }
        return std::nullopt;
    };

    return ctx;
}

void TypeAnalyzer::UnifyDeferredType(
    SourceLocation loc,
    const Type& concrete)
{
    auto it = m_DeferredWidths.find(loc);
    if (it == m_DeferredWidths.end())
    {
        return;
    }

    if (it->second.has_value())
    {
        // Ja unificado: alarga a largura para abranger os dois usos, em vez de
        // ignorar o segundo.
        Type& existing = *it->second;
        const Type lhs = existing.Representation();
        const Type rhs = concrete.Representation();

        if (lhs.IsInteger() && rhs.IsInteger())
        {
            const bool signedResult = lhs.IsSigned() || rhs.IsSigned();
            const std::uint32_t lhsBits = lhs.IsSigned()
                ? lhs.Bits
                : lhs.Bits + 1;
            const std::uint32_t rhsBits = rhs.IsSigned()
                ? rhs.Bits
                : rhs.Bits + 1;
            const std::uint32_t bits = std::max(lhsBits, rhsBits);

            existing = signedResult ? Type::MakeSigned(bits)
                                    : Type::MakeUnsigned(std::max(lhs.Bits, rhs.Bits));
            return;
        }

        if ((lhs.IsFloat() && rhs.IsFloat()) || (lhs.IsFixed() && rhs.IsFixed()))
        {
            if (rhs.Bits > lhs.Bits)
            {
                existing = concrete;
            }
            return;
        }

        return; // classes incompativeis: mantem a primeira
    }

    it->second = concrete;
    m_PendingDeferred.erase(loc);
}

bool TypeAnalyzer::UnifyDeferredWithLiteral(
    SourceLocation loc,
    const std::string& pattern,
    const BigInt& value)
{
    const TypeExpression expr = TypeExpressionParser::Parse(pattern);
    std::string classes;
    if (!CollectAnyWidthClasses(expr, classes) || classes.empty())
    {
        return false;
    }

    const bool negative = value.IsNegative();
    char chosen = classes.front();

    if (negative && classes.find('i') != std::string::npos)
    {
        chosen = 'i';
    }
    else if (!negative && classes.size() > 1 &&
             classes.find('u') != std::string::npos)
    {
        chosen = 'u';
    }

    const auto magnitudeBits = [&]() -> std::uint32_t
    {
        if (value.FitsInt64())
        {
            const std::int64_t amount = value.ToInt64();
            if (chosen == 'u')
            {
                return amount < 0 ? MinBitsForSigned(amount)
                                  : MinBitsForUnsigned(static_cast<std::uint64_t>(amount));
            }
            return MinBitsForSigned(amount);
        }

        const std::uint32_t length = value.BitLength();
        if (chosen == 'u')
        {
            return std::max<std::uint32_t>(1, length);
        }
        return std::max<std::uint32_t>(2, negative ? length + 1 : length + 1);
    };

    Type concrete;
    switch (chosen)
    {
        case 'i':
            concrete = Type::MakeSigned(magnitudeBits());
            break;
        case 'u':
            concrete = Type::MakeUnsigned(magnitudeBits());
            break;
        case 'f':
            concrete = Type::MakeFloat(32);
            break;
        case 'q':
            concrete = Type::MakeFixed(32, 16);
            break;
        case 'b':
            concrete = Type::MakeBuffer(1);
            break;
        default:
            return false;
    }

    UnifyDeferredType(loc, concrete);
    return true;
}

Type TypeAnalyzer::ResolveDeferredTypes(const Type& type) const
{
    if (!type.IsValid()) return type;

    if (type.IsDeferred())
    {
        if (type.DeferredLoc.has_value())
        {
            auto it = m_DeferredWidths.find(*type.DeferredLoc);
            if (it != m_DeferredWidths.end() && it->second.has_value())
            {
                return it->second.value();
            }
        }
        return type; // Ainda nao resolvido
    }

    // Nominal pode embrulhar um Deferred (ex.: using MyInt = i(auto))
    if (type.IsNominal() && type.SubType && type.SubType->IsValid())
    {
        Type resolved = type;
        resolved.SubType = std::make_shared<Type>(ResolveDeferredTypes(*type.SubType));
        return resolved;
    }

    // Ponteiro/array podem conter Deferred recursivamente
    if ((type.IsPointer() || type.IsArray()) && type.SubType && type.SubType->IsValid())
    {
        Type resolved = type;
        resolved.SubType = std::make_shared<Type>(ResolveDeferredTypes(*type.SubType));
        return resolved;
    }

    // Ponteiro para funcao: resolve o retorno e os parametros recursivamente.
    if (type.Kind == TypeKind::FunctionPointer)
    {
        Type resolved = type;
        if (resolved.SubType && resolved.SubType->IsValid())
        {
            resolved.SubType = std::make_shared<Type>(
                ResolveDeferredTypes(*resolved.SubType));
        }
        for (Type& param : resolved.ParamTypes)
        {
            param = ResolveDeferredTypes(param);
        }
        return resolved;
    }

    return type;
}

Type TypeAnalyzer::ResolveDeferredWithHint(const Type& type, const Type& hint, Node* node)
{
    // Se o tipo nao e diferido nem embrulha um diferido, devolve inalterado.
    if (!type.IsDeferred() &&
        !(type.IsNominal() && type.SubType && type.SubType->IsDeferred()))
    {
        return type;
    }

    // Encontra o SourceLocation do Deferred para unificar.
    std::optional<SourceLocation> loc;
    if (type.IsDeferred())
    {
        loc = type.DeferredLoc;
    }
    else if (type.IsNominal() && type.SubType)
    {
        loc = type.SubType->DeferredLoc;
    }

    if (loc.has_value())
    {
        UnifyDeferredType(*loc, hint);
    }

    Type resolved = hint;
    if (node && resolved.IsValid())
    {
        node->EvaluatedType = resolved;
    }

    return resolved;
}

TypeAnalyzer::ResolveContext TypeAnalyzer::MakeTypeResolverContext(
    std::string_view scopePrefix)
{
    ResolveContext ctx;
    ctx.PointerBits = m_PointerBits;
    const std::string scope = scopePrefix.empty() ? std::string(scopePrefix) : std::string(scopePrefix);

    ctx.ResolveName = [this, scope](std::string_view name) -> std::optional<Type>
    {
        const TypeExpression expr = TypeExpressionParser::Parse(name);
        if (expr.Kind != TypeExpressionKind::Name)
        {
            return ResolveTypeExpression(expr, MakeTypeResolverContext(scope));
        }
        return ResolveType(name, scope);
    };

    if (!m_ImplicitWidthParams.empty())
    {
        ctx.InferredWidths = &m_ImplicitWidthParams;
    }

    return ctx;
}

std::optional<Type> TypeAnalyzer::ResolveTypeExpressionWithWidths(
    const TypeExpression& expr,
    const ComptimeResolver::Context& ctx)
{
    switch (expr.Kind)
    {
        case TypeExpressionKind::Any:
        {
            return std::nullopt;
        }

        case TypeExpressionKind::FunctionPointer:
        {
            if (!expr.Left) return std::nullopt;
            std::vector<Type> params;
            params.reserve(expr.Params.size());
            for (const TypeExpression& p : expr.Params)
            {
                const auto resolved = ResolveTypeExpressionWithWidths(p, ctx);
                if (!resolved || !resolved->IsValid()) return std::nullopt;
                params.push_back(*resolved);
            }
            const auto ret = ResolveTypeExpressionWithWidths(*expr.Left, ctx);
            if (!ret || !ret->IsValid()) return std::nullopt;
            return Type::MakeFunctionPointer(*ret, params, ctx.PointerBits);
        }

        case TypeExpressionKind::AnyWidth:
        {
            if (expr.Text.empty()) return std::nullopt;

            if (!m_ImplicitWidthParams.empty())
            {
                const char classChar = static_cast<char>(
                    std::tolower(static_cast<unsigned char>(expr.Text[0])));
                auto it = m_ImplicitWidthParams.find(classChar);
                if (it == m_ImplicitWidthParams.end()) return std::nullopt;
                return it->second;
            }
            return std::nullopt;
        }

        case TypeExpressionKind::Name:
        {
            if (expr.Text.empty())
            {
                return std::nullopt;
            }
            // Usa o resolvedor do contexto para preservar o scope atual (um
            // nome simples como 'Big' dentro de future<Big> tem de ser
            // procurado no modulo/estrutura onde o tipo foi escrito).
            if (ctx.ResolveName)
            {
                return ctx.ResolveName(expr.Text);
            }
            return ResolveType(expr.Text, "", std::nullopt);
        }

        case TypeExpressionKind::Generic:
        {
            if (!expr.Left || expr.Left->Text.empty()) return std::nullopt;
            std::string fullText = expr.Left->Text + expr.Text;

            // Genericos embutidos (future<T>, atomic<T>): resolve o argumento
            // pela propria arvore de expressoes de tipo.
            std::string base = expr.Left->Text;
            for (char& c : base)
            {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if ((base == "future" || base == "atomic") &&
                expr.Text.size() >= 2 && expr.Text.front() == '<' &&
                expr.Text.back() == '>')
            {
                const TypeExpression innerExpr = TypeExpressionParser::Parse(
                    std::string_view(expr.Text).substr(1, expr.Text.size() - 2));
                const auto inner = ResolveTypeExpressionWithWidths(innerExpr, ctx);
                if (!inner || !inner->IsValid())
                {
                    return std::nullopt;
                }
                return base == "future"
                    ? Type::MakeFuture(*inner, ctx.PointerBits)
                    : Type::MakeAtomic(*inner);
            }

            // User-defined struct generics (vec<T>, hashmap<K,V>, ...).
            // Resolve aqui mesmo, sem reentrar em ResolveType com a mesma
            // entrada diferida (isso causaria recursao infinita).
            if (auto inst = InstantiateStructTemplate(
                    expr.Left->Text,
                    expr.Text,
                    ctx.ScopePrefix,
                    std::nullopt,
                    ctx.EvaluateTypeof))
            {
                return inst;
            }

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

            const auto inner = ResolveTypeExpressionWithWidths(*expr.Left, ctx);
            if (!inner || !inner->IsValid()) return std::nullopt;

            return Type::MakePointer(*inner, m_PointerBits);
        }

        case TypeExpressionKind::Array:
        {
            if (!expr.Left) return std::nullopt;

            const auto inner = ResolveTypeExpressionWithWidths(*expr.Left, ctx);
            if (!inner || !inner->IsValid()) return std::nullopt;

            std::uint32_t count = expr.ArrayCount;
            if (count == 0 && !expr.Text.empty())
            {
                std::uint64_t parsed = 0;
                const auto result = std::from_chars(
                    expr.Text.data(), expr.Text.data() + expr.Text.size(), parsed);
                if (result.ec == std::errc{} &&
                    result.ptr == expr.Text.data() + expr.Text.size() &&
                    parsed > 0 && parsed <= UINT32_MAX)
                {
                    count = static_cast<std::uint32_t>(parsed);
                }
            }

            if (count == 0) return std::nullopt;
            return Type::MakeArray(*inner, count);
        }

        case TypeExpressionKind::Alternate:
        {
            if (!expr.Left || !expr.Right) return std::nullopt;

            if (auto left = ResolveTypeExpressionWithWidths(*expr.Left, ctx);
                left && left->IsValid())
            {
                return left;
            }

            return ResolveTypeExpressionWithWidths(*expr.Right, ctx);
        }

        case TypeExpressionKind::Conditional:
        {
            if (!expr.Left || !expr.Right) return std::nullopt;

            const auto condition = ComptimeResolver::EvaluateConditionText(expr.Text, ctx);
            if (!condition.has_value()) return std::nullopt;

            return ResolveTypeExpressionWithWidths(
                *condition ? *expr.Left : *expr.Right, ctx);
        }

        case TypeExpressionKind::Where:
        {
            if (!expr.Left) return std::nullopt;

            const auto base = ResolveTypeExpressionWithWidths(*expr.Left, ctx);
            if (!base || !base->IsValid()) return std::nullopt;

            const auto ok = ComptimeResolver::EvaluateConditionText(expr.Text, ctx, &*base);
            if (ok.has_value() && *ok) return base;

            return std::nullopt;
        }

        case TypeExpressionKind::Constraint:
        {
            const auto ok = ComptimeResolver::EvaluateConditionText(expr.Text, ctx);
            if (!ok.has_value() || !*ok) return std::nullopt;

            int depth = 0;
            for (std::size_t i = 0; i < expr.Text.size(); ++i)
            {
                const char c = expr.Text[i];
                if (c == '(' || c == '[') ++depth;
                else if (c == ')' || c == ']') { if (depth > 0) --depth; }
                else if (depth == 0 && (c == '>' || c == '<' || c == '=' || c == '!'))
                {
                    const std::string lhs = expr.Text.substr(0, i);
                    ComptimeResolver::Context rctx = MakeComptimeContext("");
                    return ResolveTypeExpressionWithWidths(
                        TypeExpressionParser::Parse(lhs), rctx);
                }
            }

            return std::nullopt;
        }
    }

    return std::nullopt;
}

std::optional<Type> TypeAnalyzer::ResolveAlias(
    const std::string& key,
    int depth,
    std::optional<SourceLocation> useLoc)
{
    if (auto it = m_Semantic.ResolvedTypes.find(key); it != m_Semantic.ResolvedTypes.end())
    {
        if (!it->second.IsValid())
        {
            return std::nullopt;
        }

        Type& cached = it->second;
        const Type* deferred = cached.IsDeferred() ? &cached : nullptr;
        if (!deferred && cached.IsNominal() && cached.SubType && cached.SubType->IsDeferred())
        {
            deferred = cached.SubType.get();
        }

        if (deferred && deferred->DeferredLoc.has_value())
        {
            auto width = m_DeferredWidths.find(*deferred->DeferredLoc);
            if (width != m_DeferredWidths.end() && width->second.has_value())
            {
                if (cached.IsDeferred())
                {
                    cached = *width->second;
                    return cached;
                }
                cached.SubType = std::make_shared<Type>(*width->second);
            }
        }

        return cached;
    }

    auto definition = m_Semantic.TypeAliases.find(key);
    if (definition == m_Semantic.TypeAliases.end())
    {
        return std::nullopt;
    }

    if (depth > 64 || !m_ResolvingAliases.insert(key).second)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            definition->second.Location,
            "Circular type alias '" + key + "'."
        );
        m_Semantic.ResolvedTypes.emplace(key, Type::MakeInvalid());
        return std::nullopt;
    }

    auto underlying = ResolveType(definition->second.Target, definition->second.Scope, definition->second.Location);
    m_ResolvingAliases.erase(key);

    if (underlying.has_value() && underlying->IsValid() && underlying->IsDeferred())
    {
        underlying = std::nullopt;
    }

    if (!underlying.has_value() || !underlying->IsValid())
    {
        const TypeExpression expr = TypeExpressionParser::Parse(definition->second.Target);
        std::string classes;
        if (ContainsAnyWidth(expr) && CollectAnyWidthClasses(expr, classes))
        {
            if (definition->second.IsConst &&
                expr.Kind == TypeExpressionKind::AnyWidth &&
                !classes.empty())
            {
                const auto sep = key.rfind("::");
                const std::string_view simple = sep == std::string::npos
                    ? std::string_view(key)
                    : std::string_view(key).substr(sep + 2);

                bool sawNegative = false;
                std::uint64_t maxUnsigned = 0;
                std::int64_t minSigned = 0;
                std::int64_t maxSigned = 0;
                ScanDeclInitializers(
                    m_Program, key, simple, sawNegative, maxUnsigned, minSigned, maxSigned);

                char chosen = classes.front();
                if (sawNegative && classes.find('i') != std::string::npos)
                {
                    chosen = 'i';
                }
                else if (!sawNegative && classes.find('u') != std::string::npos &&
                         classes.size() > 1)
                {
                    chosen = 'u';
                }

                switch (chosen)
                {
                    case 'i':
                    {
                        const std::uint32_t bits = std::max(
                            MinBitsForSigned(minSigned), MinBitsForSigned(maxSigned));
                        underlying = Type::MakeSigned(bits);
                        break;
                    }
                    case 'u':
                        underlying = Type::MakeUnsigned(MinBitsForUnsigned(maxUnsigned));
                        break;
                    case 'f':
                        underlying = Type::MakeFloat(32);
                        break;
                    case 'b':
                        underlying = Type::MakeBuffer(1);
                        break;
                    default:
                        break;
                }

                if (underlying.has_value() && underlying->IsValid())
                {
                    m_DeferredWidths.erase(definition->second.Location);
                    m_PendingDeferred.erase(definition->second.Location);
                }
            }

            if ((!underlying.has_value() || !underlying->IsValid()) &&
                (definition->second.IsConst ||
                 expr.Kind == TypeExpressionKind::AnyWidth ||
                 expr.Kind == TypeExpressionKind::Alternate))
            {
                const SourceLocation deferredLoc =
                    definition->second.IsConst
                        ? definition->second.Location
                        : (useLoc.value_or(definition->second.Location));

                Type deferred = Type::MakeDeferred(
                    definition->second.Target, deferredLoc);

                m_DeferredWidths.emplace(deferredLoc, std::nullopt);
                m_PendingDeferred.insert(deferredLoc);

                if (definition->second.IsConst)
                {
                    m_Semantic.ResolvedTypes.emplace(key, deferred);
                }

                return deferred;
            }
        }
        else if (ContainsAnyWidth(expr))
        {
            const SourceLocation deferredLoc =
                definition->second.IsConst
                    ? definition->second.Location
                    : (useLoc.value_or(definition->second.Location));

            Type deferred = Type::MakeDeferred(definition->second.Target, deferredLoc);
            m_DeferredWidths.emplace(deferredLoc, std::nullopt);
            m_PendingDeferred.insert(deferredLoc);

            if (definition->second.IsConst)
            {
                m_Semantic.ResolvedTypes.emplace(key, deferred);
            }

            return deferred;
        }

        if (!underlying.has_value() || !underlying->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                definition->second.Location,
                "Unknown or invalid type '" + definition->second.Target +
                "' in using '" + key + "'."
            );
            m_Semantic.ResolvedTypes.emplace(key, Type::MakeInvalid());
            return std::nullopt;
        }
    }

    Type resolved = definition->second.Unrestricted
        ? *underlying
        : Type::MakeNominal(definition->second.Name, *underlying);

    m_Semantic.ResolvedTypes.emplace(key, resolved);
    return resolved;
}
std::optional<Type> TypeAnalyzer::ResolveNamedType(
    std::string_view name,
    const std::string& scope,
    std::optional<SourceLocation> useLoc)
{
    const std::string base = std::string(name);

    if (!scope.empty())
    {
        const std::string scoped = scope + "::" + base;
        if (m_Semantic.ResolvedTypes.contains(scoped) || m_Semantic.TypeAliases.contains(scoped))
        {
            return ResolveAlias(scoped, 0, useLoc);
        }
    }

    if (m_Semantic.ResolvedTypes.contains(base) || m_Semantic.TypeAliases.contains(base))
    {
        return ResolveAlias(base, 0, useLoc);
    }

    std::optional<std::string> unique;
    for (const auto& [key, definition] : m_Semantic.TypeAliases)
    {
        (void)definition;

        const auto separator = key.rfind("::");
        const std::string simple = separator == std::string::npos
            ? key
            : key.substr(separator + 2);

        if (simple != base)
            continue;

        if (unique.has_value())
        {
            return std::nullopt;
        }

        unique = key;
    }

    if (unique.has_value())
    {
        return ResolveAlias(*unique, 0, useLoc);
    }

    return std::nullopt;
}
std::optional<Type> TypeAnalyzer::InstantiateStructTemplate(
    std::string_view baseName,
    std::string_view argsText,
    const std::string& scope,
    std::optional<SourceLocation> loc,
    std::function<std::optional<Type>(std::string_view)> evaluateTypeof
)
{
    if (argsText.size() < 2 || argsText.front() != '<' || argsText.back() != '>')
    {
        return std::nullopt;
    }

    auto findTemplate = [&](std::string_view name) -> StructNode*
    {
        const std::string key(name);
        if (auto it = m_StructTemplates.find(key); it != m_StructTemplates.end())
        {
            return it->second;
        }
        // Se o nome e qualificado (Modulo::Nome), tenta apenas a parte apos '::'.
        if (const std::size_t sep = key.rfind("::"); sep != std::string::npos)
        {
            const std::string shortKey = key.substr(sep + 2);
            if (auto it = m_StructTemplates.find(shortKey); it != m_StructTemplates.end())
            {
                return it->second;
            }
        }
        if (!scope.empty() && key.find("::") == std::string::npos)
        {
            const std::string scoped = scope + "::" + key;
            if (auto it = m_StructTemplates.find(scoped); it != m_StructTemplates.end())
            {
                return it->second;
            }
        }
        return nullptr;
    };

    StructNode* tmpl = findTemplate(baseName);
    std::string ownerModule;

    // Se nao encontrado localmente e houver mundo partilhado, procura noutro modulo.
    if (!tmpl && m_World)
    {
        // Se baseName ja e qualificado (contem '::'), usa direto.
        // Caso contrario, tenta chave qualificada do modulo atual (Modulo::Nome).
        std::string worldKey;
        if (baseName.find("::") != std::string::npos)
        {
            worldKey = std::string(baseName);
        }
        else
        {
            worldKey = m_Semantic.ModuleName + "::" + std::string(baseName);
        }
        auto worldIt = m_World->StructTemplates.find(worldKey);
        if (worldIt == m_World->StructTemplates.end())
        {
            // Busca por nome curto (apenas a parte apos '::').
            for (auto& [k, v] : m_World->StructTemplates)
            {
                auto pos = k.rfind("::");
                if (pos != std::string::npos && k.substr(pos + 2) == baseName)
                {
                    worldIt = m_World->StructTemplates.find(k);
                    break;
                }
            }
        }
        if (worldIt != m_World->StructTemplates.end())
        {
            ownerModule = worldIt->second.OwnerModule;
            if (ownerModule != m_Semantic.ModuleName)
            {
                // Cross-module: delega ao analisador dono, depois importa o resultado.
                auto ownerIt = m_World->Analyzers.find(ownerModule);
                if (ownerIt != m_World->Analyzers.end() && ownerIt->second)
                {
                    auto result = ownerIt->second->InstantiateStructTemplate(
                        baseName, argsText, scope, loc);
                    if (result && result->IsValid() && result->IsNominal() && !result->Name.empty())
                    {
                        // Importa StructInfo e ResolvedTypes do modulo dono.
                        auto ownerInfoIt = ownerIt->second->GetSemantic().Structs.find(result->Name);
                        if (ownerInfoIt != ownerIt->second->GetSemantic().Structs.end())
                        {
                            m_Semantic.Structs.emplace(result->Name, ownerInfoIt->second);
                            m_Semantic.ResolvedTypes.emplace(result->Name, *result);
                        }
                    }
                    return result;
                }
            }
            tmpl = worldIt->second.Node;
        }
    }

    if (!tmpl)
    {
        return std::nullopt;
    }

    // Divide argsText (sem '<' e '>') respeitando nesting de <>, (), [].
    const std::string_view inner = argsText.substr(1, argsText.size() - 2);
    std::vector<std::string_view> rawArgs;
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < inner.size(); ++i)
    {
        const char c = inner[i];
        if (c == '<' || c == '(' || c == '[') ++depth;
        else if ((c == '>' || c == ')' || c == ']') && depth > 0) --depth;
        else if (c == ',' && depth == 0)
        {
            rawArgs.push_back(Trim(inner.substr(start, i - start)));
            start = i + 1;
        }
    }
    const std::string_view tail = Trim(inner.substr(start));
    if (!tail.empty())
    {
        rawArgs.push_back(tail);
    }

    if (rawArgs.size() != tmpl->TemplateParams.size())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            loc.value_or(tmpl->Name.Location),
            "Generic struct '" + tmpl->Name.Text + "' expects " +
            std::to_string(tmpl->TemplateParams.size()) +
            " type argument(s), got " + std::to_string(rawArgs.size()) + "."
        );
        return std::nullopt;
    }

    // Cache deterministico: o nome concreto incorpora o Mangle canonico de
    // cada argumento (mesma convencao das funcoes genericas).
    std::vector<Type> resolvedArgs;
    resolvedArgs.reserve(rawArgs.size());
    std::string mangledName = tmpl->Name.Text;
    for (std::size_t i = 0; i < rawArgs.size(); ++i)
    {
        auto argTy = ResolveType(rawArgs[i], scope, loc, evaluateTypeof);
        if (!argTy || !argTy->IsValid())
        {
            return std::nullopt;
        }
        mangledName.push_back('$');
        mangledName += argTy->Mangle();
        resolvedArgs.push_back(*argTy);
    }

    if (auto existing = m_Semantic.ResolvedTypes.find(mangledName);
        existing != m_Semantic.ResolvedTypes.end())
    {
        return existing->second;
    }

    auto instNode = std::make_unique<StructNode>(tmpl->GetLocation());
    instNode->Name = Token{ TokenType::Identifier, mangledName, tmpl->Name.Location };
    instNode->Fields = tmpl->Fields;
    instNode->BaseName = tmpl->BaseName;
    instNode->Attrs = tmpl->Attrs;
    instNode->IsExported = tmpl->IsExported;
    // Carrega os metodos do template para a instancia (especializados depois).
    // Deep-clone: MethodDecl contem unique_ptr, nao e copiavel diretamente.
    for (auto& mdecl : tmpl->Methods)
    {
        MethodDecl md;
        md.ReceiverName = mdecl.ReceiverName;
        md.ReceiverType = mdecl.ReceiverType;
        md.IsPointerReceiver = mdecl.IsPointerReceiver;
        if (mdecl.Function)
        {
            md.Function = CloneFunction(*mdecl.Function);
        }
        instNode->Methods.push_back(std::move(md));
    }

    StructInfo info;
    info.Name = mangledName;
    info.Packed = instNode->Attrs.Has(AttrId::Packed);
    info.IsExported = instNode->IsExported;
    info.Unrestricted = instNode->Attrs.BoolValue(AttrId::Restrict) == false;
    if (instNode->BaseName.has_value())
    {
        info.BaseName = instNode->BaseName->Text;
    }

    m_Semantic.Structs.emplace(mangledName, info); // placeholder; layout preenche depois
    m_Semantic.ResolvedTypes.emplace(mangledName, Type::MakeNominal(mangledName, Type::MakeBuffer(0)));
    StructNode* instPtr = instNode.get();
    m_StructNodes.emplace(mangledName, instPtr);
    m_InstantiatedStructNodes.push_back(std::move(instNode));

    const auto prevTemplateParams = m_TemplateTypeParams;
    for (std::size_t i = 0; i < tmpl->TemplateParams.size(); ++i)
    {
        m_TemplateTypeParams[tmpl->TemplateParams[i].Text] = resolvedArgs[i];
    }
    ComputeStructLayout(*instPtr);
    m_TemplateTypeParams = prevTemplateParams;

    // Regista a instancia no mundo partilhado para visibilidade cross-module.
    if (m_World)
    {
        StructInstanceInfo instanceInfo;
        instanceInfo.MangledName = mangledName;
        instanceInfo.OwnerModule = m_Semantic.ModuleName;
        instanceInfo.Info = m_Semantic.Structs.at(mangledName);
        instanceInfo.ResolvedArgs = resolvedArgs;
        instanceInfo.Type = m_Semantic.ResolvedTypes.at(mangledName);
        m_World->StructInstances.emplace(mangledName, std::move(instanceInfo));
    }

    return m_Semantic.ResolvedTypes.at(mangledName);
}

std::optional<Type> TypeAnalyzer::ResolveType(
    std::string_view text,
    const std::string& scope,
    std::optional<SourceLocation> loc,
    std::function<std::optional<Type>(std::string_view)> evaluateTypeof)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    {
        text.remove_prefix(1);
    }

    if (m_Types)
    {
        if (const TypeAnalysis* analysis = m_Types->Find(text))
        {
            if (analysis->IsResolved())
            {
                return analysis->Resolved;
            }
            if (analysis->Resolution == TypeResolution::Deferred &&
                analysis->Expression.Kind != TypeExpressionKind::Name &&
                !ContainsAnyWidth(analysis->Expression))
            {
                if (analysis->Expression.Kind == TypeExpressionKind::Generic &&
                    analysis->Expression.Left && !analysis->Expression.Left->Text.empty())
                {
                    if (auto inst = InstantiateStructTemplate(
                            analysis->Expression.Left->Text,
                            analysis->Expression.Text,
                            scope, loc, evaluateTypeof))
                    {
                        return inst;
                    }
                }

                ComptimeResolver::Context rctx = MakeComptimeContext(scope, evaluateTypeof);
                if (auto resolved = ResolveTypeExpressionWithWidths(
                        analysis->Expression, rctx))
                {
                    return resolved;
                }

                ResolveContext taCtx = MakeTypeResolverContext(scope);
                return ResolveTypeExpression(analysis->Expression, taCtx);
            }
        }
    }

    {
        const TypeExpression expr = TypeExpressionParser::Parse(text);
        if (expr.Kind != TypeExpressionKind::Name)
        {
            if (expr.Kind == TypeExpressionKind::AnyWidth && !expr.Text.empty() &&
                !m_ImplicitWidthParams.empty())
            {
                ComptimeResolver::Context rctx = MakeComptimeContext(scope, evaluateTypeof);
                if (auto resolved = ResolveTypeExpressionWithWidths(expr, rctx))
                {
                    return resolved;
                }
            }

            if (expr.Kind == TypeExpressionKind::AnyWidth && !expr.Text.empty())
            {
                Type deferred = Type::MakeDeferred(text, loc);
                if (loc.has_value())
                {
                    const auto known = m_DeferredWidths.find(*loc);
                    if (known == m_DeferredWidths.end())
                    {
                        m_DeferredWidths.emplace(*loc, std::nullopt);
                        m_PendingDeferred.insert(*loc);
                    }
                    else if (known->second.has_value())
                    {
                        return *known->second;
                    }
                }
                return deferred;
            }

            if (expr.Kind == TypeExpressionKind::Generic &&
                expr.Left && !expr.Left->Text.empty())
            {
                if (auto inst = InstantiateStructTemplate(
                        expr.Left->Text, expr.Text, scope, loc, evaluateTypeof))
                {
                    return inst;
                }
            }

            if (ContainsAnyWidth(expr))
            {
                Type deferred = Type::MakeDeferred(text, loc);
                if (loc.has_value())
                {
                    const auto known = m_DeferredWidths.find(*loc);
                    if (known == m_DeferredWidths.end())
                    {
                        m_DeferredWidths.emplace(*loc, std::nullopt);
                        m_PendingDeferred.insert(*loc);
                    }
                    else if (known->second.has_value())
                    {
                        return *known->second;
                    }
                }
                return deferred;
            }

            ComptimeResolver::Context rctx = MakeComptimeContext(scope, evaluateTypeof);
            if (auto resolved = ResolveTypeExpressionWithWidths(expr, rctx))
            {
                return resolved;
            }

            ResolveContext taCtx = MakeTypeResolverContext(scope);
            return ResolveTypeExpression(expr, taCtx);
        }
    }

    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    {
        text.remove_suffix(1);
    }

    std::size_t stars = 0;
    while (!text.empty() && text.back() == '*')
    {
        text.remove_suffix(1);
        ++stars;
    }

    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    {
        text.remove_suffix(1);
    }

    if (text.empty())
    {
        return std::nullopt;
    }

    std::optional<Type> base;
    if (!m_TemplateTypeParams.empty())
    {
        const std::string key(text);
        auto it = m_TemplateTypeParams.find(key);
        if (it == m_TemplateTypeParams.end())
        {
            if (const std::size_t sep = key.rfind("::"); sep != std::string::npos)
            {
                it = m_TemplateTypeParams.find(key.substr(sep + 2));
            }
        }
        if (it != m_TemplateTypeParams.end())
        {
            base = it->second;
        }
    }

    if (!base.has_value())
    {
        base = ParsePrimitiveType(text);
    }

    if (!base.has_value() || !base->IsValid())
    {
        std::uint32_t arrayCount = 0;
        std::string_view baseText = text;
        if (text.ends_with(']'))
        {
            const std::size_t bracket = text.find_last_of('[');
            if (bracket != std::string_view::npos && bracket > 0)
            {
                std::string_view countText = text.substr(
                    bracket + 1, text.size() - bracket - 2
                );
                if (!countText.empty())
                {
                    std::uint64_t count = 0;
                    auto countResult = std::from_chars(
                        countText.data(),
                        countText.data() + countText.size(),
                        count
                    );
                    if (countResult.ec == std::errc{} &&
                        countResult.ptr == countText.data() + countText.size() &&
                        count > 0 && count <= 1000000)
                    {
                        arrayCount = static_cast<std::uint32_t>(count);
                        baseText = text.substr(0, bracket);
                    }
                }
            }
        }

        if (arrayCount > 0)
        {
            auto named = ResolveType(std::string(baseText), scope);
            if (named.has_value() && named->IsValid())
            {
                base = Type::MakeArray(*named, arrayCount);
            }
        }

        if (!base.has_value() || !base->IsValid())
        {
            base = ResolveNamedType(text, scope, loc);
        }
    }

    if (!base.has_value() || !base->IsValid())
    {
        return std::nullopt;
    }

    for (std::size_t i = 0; i < stars; ++i)
    {
        base = Type::MakePointer(*base, m_PointerBits);
    }

    return base;
}

} // namespace Emux





