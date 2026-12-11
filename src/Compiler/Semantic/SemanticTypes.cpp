#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>

#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/AST/ControlFlowNodes.hpp>
#include <Emux/Compiler/AST/DeclarationNode.hpp>
#include <Emux/Compiler/AST/EnumNode.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/UsingNode.hpp>
#include <Emux/Compiler/DiagnosticCode.hpp>
#include <Emux/Compiler/Semantic/ComptimeResolver.hpp>
#include <Emux/Compiler/Semantic/SemanticSupport.hpp>
#include <Emux/Compiler/Semantic/StructLayout.hpp>
#include <Emux/Compiler/Semantic/TypeAnalyzer.hpp>
#include <Emux/Compiler/Semantic/TypeContext.hpp>
#include <Emux/Compiler/Semantic/TypeExpression.hpp>
#include <Emux/Compiler/Semantic/TypeExpressionParser.hpp>
#include <Emux/Compiler/Semantic/TypeParser.hpp>
#include <Emux/Compiler/Parser/Parser.hpp>
#include <Emux/Compiler/Comptime/ComptimeValue.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace Emux
{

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

std::uint32_t MinBitsForSigned(std::int64_t val)
{
    for (std::uint32_t bits : { 8u, 16u, 32u })
    {
        const std::int64_t minV = -(1ll << (bits - 1));
        const std::int64_t maxV = (1ll << (bits - 1)) - 1;
        if (val >= minV && val <= maxV) return bits;
    }
    return 64u;
}

std::uint32_t MinBitsForUnsigned(std::uint64_t val)
{
    for (std::uint32_t bits : { 8u, 16u, 32u })
    {
        const std::uint64_t maxV = (1ull << bits) - 1;
        if (val <= maxV) return bits;
    }
    return 64u;
}

void ScanDeclInitializers(
    const Node* node,
    std::string_view fullName,
    std::string_view simpleName,
    bool& sawNegative,
    std::uint64_t& maxUnsigned,
    std::int64_t& minSigned,
    std::int64_t& maxSigned
)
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

} // namespace

std::optional<Type> SemanticAnalyzer::ResolveAlias(
    const std::string& key,
    int depth
)
{
    if (auto it = m_Semantic.ResolvedTypes.find(key); it != m_Semantic.ResolvedTypes.end())
    {
        return it->second.IsValid() ? std::optional<Type>(it->second) : std::nullopt;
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

    auto underlying = ResolveType(definition->second.Target, definition->second.Scope);
    m_ResolvingAliases.erase(key);

    if (!underlying.has_value() || !underlying->IsValid())
    {
        const TypeExpression expr = TypeExpressionParser::Parse(definition->second.Target);
        std::string classes;
        // Permite aliases com largura diferida (AnyWidth, Alternate com AnyWidth)
        // a serem resolvidos no ponto de uso, desde que nao seja um alias
        // nao-const que exija resolucao imediata.
        if (ContainsAnyWidth(expr) && CollectAnyWidthClasses(expr, classes))
        {
            // Para aliases [[const]] ou AnyWidth simples, tenta inferir largura
            // dos inicializadores. Para Alternate com AnyWidth, deixa diferido
            // para ser resolvido no ponto de uso (ex.: T == Integer).
            if (definition->second.IsConst || expr.Kind == TypeExpressionKind::AnyWidth)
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
                    &m_Program, key, simple, sawNegative, maxUnsigned, minSigned, maxSigned);

                char chosen = classes.front();

                if (sawNegative && classes.find('i') != std::string::npos)
                {
                    chosen = 'i';
                }
                else if (!sawNegative && classes.find('u') != std::string::npos && classes.size() > 1)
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
                    {
                        underlying = Type::MakeUnsigned(MinBitsForUnsigned(maxUnsigned));
                        break;
                    }
                    case 'f':
                        underlying = Type::MakeFloat(32);
                        break;
                    case 'b':
                        underlying = Type::MakeBuffer(1);
                        break;
                    default:
                        break;
                }
            }
            // Se ainda nao resolveu e e um alias [[const]] ou AnyWidth simples,
            // marca como diferido para resolucao posterior no ponto de uso.
            // Para Alternate com AnyWidth (ex.: (i || u)(auto)), permite ficar
            // diferido mesmo sem [[const]] - sera resolvido quando usado.
            if ((!underlying.has_value() || !underlying->IsValid()) &&
                (definition->second.IsConst || expr.Kind == TypeExpressionKind::AnyWidth ||
                 expr.Kind == TypeExpressionKind::Alternate))
            {
                // Marca como tipo diferido valido (nao erro)
                m_Semantic.ResolvedTypes.emplace(key, Type::MakeDeferred(definition->second.Target));
                return std::make_optional(Type::MakeDeferred(definition->second.Target));
            }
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

    // O nome vive na propria identidade: o using e um tipo distinto mesmo
    // que a representacao seja igual a de outro.
    Type resolved = definition->second.Unrestricted
        ? *underlying
        : Type::MakeNominal(definition->second.Name, *underlying);

    m_Semantic.ResolvedTypes.emplace(key, resolved);
    return resolved;
}

std::optional<Type> SemanticAnalyzer::ResolveNamedType(
    std::string_view name,
    const std::string& scope
)
{
    const std::string base = std::string(name);

    if (!scope.empty())
    {
        const std::string scoped = scope + "::" + base;
        if (m_Semantic.ResolvedTypes.contains(scoped) || m_Semantic.TypeAliases.contains(scoped))
        {
            return ResolveAlias(scoped, 0);
        }
    }

    if (m_Semantic.ResolvedTypes.contains(base) || m_Semantic.TypeAliases.contains(base))
    {
        return ResolveAlias(base, 0);
    }

    // Fora do escopo: aceita um using de nome simples unico.
    std::optional<std::string> unique;
    for (const auto& [key, definition] : m_Semantic.TypeAliases)
    {
        (void)definition;

        const auto separator = key.rfind("::");
        const std::string simple = separator == std::string::npos
            ? key
            : key.substr(separator + 2);

        if (simple != base)
        {
            continue;
        }

        if (unique.has_value())
        {
            return std::nullopt; // ambiguo entre escopos
        }

        unique = key;
    }

    if (unique.has_value())
    {
        return ResolveAlias(*unique, 0);
    }

    return std::nullopt;
}

std::optional<Type> SemanticAnalyzer::ResolveType(
    std::string_view text,
    const std::string& scope
)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    {
        text.remove_prefix(1);
    }

    // TypeAnalyzer(1): se o tipo e obvio e independente de contexto, o
    // TypeContext ja tem a resposta (incluindo ponteiros/arrays literais).
    // Se estiver diferido (typeof, ||, ?:, where, i(auto), etc.), o
    // ComptimeResolver resolve a TypeExpression usando este analisador.
    if (m_Types)
    {
        if (const TypeAnalysis* analysis = m_Types->Find(text))
        {
            if (analysis->IsResolved())
            {
                return analysis->Resolved;
            }
            if (analysis->Resolution == TypeResolution::Deferred &&
                analysis->Expression.Kind != TypeExpressionKind::Name)
            {
                if (auto resolved = ResolveTypeExpressionWithWidths(
                        analysis->Expression, scope))
                {
                    return resolved;
                }

                TypeAnalyzer::ResolveContext taCtx = MakeTypeResolverContext(scope);
                return TypeAnalyzer::ResolveTypeExpression(analysis->Expression, taCtx);
            }
        }
    }

    // Mesmo que o texto nao esteja pre-registado em m_Types (ex.: gerado durante
    // instanciacao ou substituicao), verifica se e uma TypeExpression diferida.
    {
        const TypeExpression expr = TypeExpressionParser::Parse(text);
        if (expr.Kind != TypeExpressionKind::Name)
        {
            if (!m_ImplicitWidthParams.empty())
            {
                if (auto resolved = ResolveTypeExpressionWithWidths(expr, scope))
                {
                    return resolved;
                }
            }

            TypeAnalyzer::ResolveContext taCtx = MakeTypeResolverContext(scope);
            return TypeAnalyzer::ResolveTypeExpression(expr, taCtx);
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

    // Parametro de tipo de template (ex: 'T' em 'Foo<T>(T x) T'). O sufixo de
    // ponteiros ja foi removido acima e volta a ser aplicado no fim, por isso
    // 'T*' funciona do mesmo modo que 'i32*'.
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
        base = TypeParser::Parse(text, m_PointerBits);
    }

    if (!base.has_value() || !base->IsValid())
    {
        // Sufixo de array sobre tipo nominal (ex.: Row[2]): separa o [N] e
        // resolve o tipo base como usando/struct nominal.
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
            base = ResolveNamedType(text, scope);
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

std::optional<Type> SemanticAnalyzer::ResolveTypeExpressionWithWidths(
    const TypeExpression& expr,
    const std::string& scope
)
{
    ComptimeResolver::Context ctx = MakeComptimeContext(scope);

    switch (expr.Kind)
    {
        case TypeExpressionKind::AnyWidth:
        {
            if (expr.Text.empty()) return std::nullopt;

            const char classChar = static_cast<char>(
                std::tolower(static_cast<unsigned char>(expr.Text[0])));

            auto it = m_ImplicitWidthParams.find(classChar);
            if (it == m_ImplicitWidthParams.end()) return std::nullopt;

            return it->second;
        }

        case TypeExpressionKind::Name:
        {
            if (expr.Text.empty())
            {
                return std::nullopt;
            }
            return ResolveType(expr.Text, scope);
        }
        case TypeExpressionKind::Typeof:
        {
            ComptimeResolver::Context cctx = MakeComptimeContext(scope);
            if (expr.Text.empty() || !cctx.EvaluateTypeof)
            {
                return std::nullopt;
            }
            return cctx.EvaluateTypeof(expr.Text);
        }

        case TypeExpressionKind::Pointer:
        {
            if (!expr.Left) return std::nullopt;

            const auto inner = ResolveTypeExpressionWithWidths(*expr.Left, scope);
            if (!inner || !inner->IsValid()) return std::nullopt;

            return Type::MakePointer(*inner, m_PointerBits);
        }

        case TypeExpressionKind::Array:
        {
            if (!expr.Left) return std::nullopt;

            const auto inner = ResolveTypeExpressionWithWidths(*expr.Left, scope);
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

            if (auto left = ResolveTypeExpressionWithWidths(*expr.Left, scope);
                left && left->IsValid())
            {
                return left;
            }

            return ResolveTypeExpressionWithWidths(*expr.Right, scope);
        }

        case TypeExpressionKind::Conditional:
        {
            if (!expr.Left || !expr.Right) return std::nullopt;

            const auto condition = ComptimeResolver::EvaluateConditionText(expr.Text, ctx);
            if (!condition.has_value()) return std::nullopt;

            return ResolveTypeExpressionWithWidths(
                *condition ? *expr.Left : *expr.Right, scope);
        }

        case TypeExpressionKind::Where:
        {
            if (!expr.Left) return std::nullopt;

            const auto base = ResolveTypeExpressionWithWidths(*expr.Left, scope);
            if (!base || !base->IsValid()) return std::nullopt;

            const auto ok = ComptimeResolver::EvaluateConditionText(expr.Text, ctx, &*base);
            if (ok.has_value() && *ok) return base;

            return std::nullopt;
        }

        case TypeExpressionKind::Constraint:
        {
            const auto ok = ComptimeResolver::EvaluateConditionText(expr.Text, ctx);
            if (!ok.has_value() || !*ok) return std::nullopt;

            // Extrai o lado esquerdo da comparacao (ex.: 'i(auto) > 32'
            // devolve 'i(auto)').
            int depth = 0;
            for (std::size_t i = 0; i < expr.Text.size(); ++i)
            {
                const char c = expr.Text[i];
                if (c == '(' || c == '[') ++depth;
                else if (c == ')' || c == ']') { if (depth > 0) --depth; }
                else if (depth == 0 && (c == '>' || c == '<' || c == '=' || c == '!'))
                {
                    const std::string lhs = expr.Text.substr(0, i);
                    return ResolveTypeExpressionWithWidths(
                        TypeExpressionParser::Parse(lhs), scope);
                }
            }

            return std::nullopt;
        }
    }

    return std::nullopt;
}

TypeAnalyzer::ResolveContext SemanticAnalyzer::MakeTypeResolverContext(
    std::string_view scopePrefix
)
{
    TypeAnalyzer::ResolveContext ctx;
    ctx.PointerBits = m_PointerBits;
    const std::string scope = scopePrefix.empty() ? m_CurrentScopePrefix : std::string(scopePrefix);

    ctx.ResolveName = [this, scope](std::string_view name) -> std::optional<Type>
    {
        const TypeExpression expr = TypeExpressionParser::Parse(name);
        if (expr.Kind != TypeExpressionKind::Name)
        {
            // Para expressoes nao-nome (ponteiro, array, etc.), usa TypeAnalyzer
            return TypeAnalyzer::ResolveTypeExpression(expr, MakeTypeResolverContext(scope));
        }
        return ResolveType(name, scope);
    };

    // Larguras inferidas para templates implicitos (i(auto)/u(auto)/...)
    if (!m_ImplicitWidthParams.empty())
    {
        ctx.InferredWidths = &m_ImplicitWidthParams;
    }

    return ctx;
}

ComptimeResolver::Context SemanticAnalyzer::MakeComptimeContext(
    std::string_view scopePrefix
)
{
    ComptimeResolver::Context ctx;
    ctx.PointerBits = m_PointerBits;
    const std::string scope = scopePrefix.empty() ? m_CurrentScopePrefix : std::string(scopePrefix);

    ctx.ResolveName = [this, scope](std::string_view name) -> std::optional<Type>
    {
        const TypeExpression expr = TypeExpressionParser::Parse(name);
        if (expr.Kind != TypeExpressionKind::Name)
        {
            return TypeAnalyzer::ResolveTypeExpression(expr, MakeTypeResolverContext(scope));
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

    ctx.EvaluateTypeof = [this, scope](std::string_view exprText) -> std::optional<Type>
    {
        NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, scope);
        if (!expr) return std::nullopt;
        const Type t = AnalyzeExpression(*expr);
        if (!t.IsValid()) return std::nullopt;
        return t;
    };

    ctx.AnalyzeNodeType = [this, scope](const Node* node) -> std::optional<Type>
    {
        if (!node) return std::nullopt;
        if (node->GetType() == NodeType::VariableCall)
        {
            const auto& var = static_cast<const VariableCallNode&>(*node);
            if (const auto t = ResolveType(var.Name.Text, scope); t && t->IsValid())
            {
                return t;
            }
        }
        const Type t = AnalyzeExpression(*const_cast<Node*>(node));
        if (!t.IsValid()) return std::nullopt;
        return t;
    };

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

void SemanticAnalyzer::RegisterEnums()
{
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Enum)
        {
            continue;
        }

        AnalyzeEnum(*static_cast<EnumNode*>(child));
    }
}

void SemanticAnalyzer::RegisterStructs()
{
    m_StructNodes.clear();

    // Primeira passagem: regista o nome de cada struct (tipo placeholder) para
    // que um campo de struct aninhada resolva independentemente da ordem.
    for (Node* child : TopLevelNodes(m_Program))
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

        StructInfo info;
        info.Name = key;
        info.Packed = node.Attrs.Has(AttrId::Packed);
        info.IsExported = node.IsExported;
        info.Unrestricted =
            node.Attrs.BoolValue(AttrId::Restrict) == false;
        // Replacement (ideia 2): regista o nome da base se houver ':'
        if (node.BaseName.has_value())
        {
            info.BaseName = node.BaseName->Text;
        }

        m_Semantic.Structs.emplace(key, std::move(info));
        m_Semantic.ResolvedTypes.emplace(key, Type::MakeNominal(key, Type::MakeBuffer(0)));
        m_StructNodes.emplace(key, &node);
    }

    // Segunda passagem: calcula os layouts (recursivo para structs aninhadas).
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Struct)
        {
            continue;
        }

        ComputeStructLayout(static_cast<StructNode&>(*child));
    }
}

void SemanticAnalyzer::ComputeStructLayout(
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

    // Replacement (ideia 2): se a struct tem base, garante o layout da base
    // e prefixa todos os seus campos com os mesmos offsets (hierarquia sem
    // vtable, Zero Runtime Bloat). A base deve estar no mesmo modulo ou ser
    // exportada; ciclos sao detetados pelo m_ComputingStructs ja activo.
    if (!info.BaseName.empty())
    {
        // Resolve o nome da base: pode ser simples ('base') ou qualificado
        // ('modulo::base'). Primeiro tenta com o escopo atual como prefixo
        // (scope nao inclui '::'); se falhar, usa o nome literal (pode ja
        // estar qualificado na fonte como 'Modulo::Base').
        std::string baseKey = scope.empty()
            ? info.BaseName
            : scope + "::" + info.BaseName;
        if (!m_Semantic.Structs.contains(baseKey))
        {
            baseKey = info.BaseName; // ja qualificado na fonte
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

        // Garante que o layout da base esta calculado (detecta ciclos).
        ComputeStructLayout(*baseNodeIt->second);

        const auto baseInfoIt = m_Semantic.Structs.find(baseKey);
        if (baseInfoIt == m_Semantic.Structs.end() ||
            !baseInfoIt->second.LaidOut)
        {
            // Ciclo ou base invalida: ja diagnosticado acima
            m_ComputingStructs.erase(key);
            m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
            node.EvaluatedType = Type::MakeInvalid();
            return;
        }

        // Actualiza o BaseName canonico (pode ter sido resolvido por escopo)
        info.BaseName = baseKey;

        const StructInfo& base = baseInfoIt->second;
        // Prefixa todos os campos da base com os seus offsets originais.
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

        // Campo de struct aninhada: garante o layout e atualiza o tipo, que
        // ainda era o placeholder de tamanho zero da primeira passagem.
        if (IsStructType(fieldType))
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
        else if (const StructInfo* nested = FindStruct(fieldType))
        {
            fieldAlign = packed ? 1 : nested->Align;
        }
        else if (fieldType.IsArray())
        {
            // Array T[N]: alinha pelo elemento, nao pelo tamanho total.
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

    // Sem [[packed]] o alinhamento da struct e o maior dos membros, com o piso
    // da palavra nativa (8 em x64, 4 em x86); [[align(N)]] força esse valor.
    const std::uint32_t nativeWord = m_PointerBits / 8;
    const std::uint32_t structAlign = alignOverride != 0
        ? alignOverride
        : (packed ? 1 : std::max(maxFieldAlign, nativeWord));

    info.Fields = std::move(fields);
    info.Align = structAlign;
    info.SizeBytes = RoundUpTo(offset, structAlign);
    info.LaidOut = true;

    node.EvaluatedType = Type::MakeNominal(key, Type::MakeBuffer(info.SizeBytes * 8));
    m_Semantic.ResolvedTypes[key] = node.EvaluatedType;
}

bool SemanticAnalyzer::IsStructType(
    const Type& type
) const
{
    return Emux::IsStructType(m_Semantic, type);
}

const StructInfo* SemanticAnalyzer::FindStruct(
    const Type& type
) const
{
    return Emux::FindStruct(m_Semantic, type);
}

bool SemanticAnalyzer::StructsCompatible(
    const Type& dst,
    const Type& src
) const
{
    return Emux::StructsCompatible(m_Semantic, dst, src);
}

} // namespace Emux
