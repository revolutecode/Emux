#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/Semantic/Type.hpp>
#include <Emux/Compiler/Semantic/TypeExpression.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace Emux
{

// Resolve expressoes de tipo diferidas (typeof, A || B, cond ? A : B,
// T where cond, constrangimentos implicitos e i(auto)/u(auto)/...) e
// condicoes de compilacao em statements 'if'.
class ComptimeResolver
{
public:
    struct Context
    {
        std::uint32_t PointerBits = 64;
        std::function<std::optional<Type>(std::string_view)> ResolveName;
        std::function<std::optional<TypeExpression>(std::string_view)> ResolveTypePattern;
        std::function<std::optional<Type>(std::string_view)> EvaluateTypeof;
        std::function<std::optional<Type>(const Node*)> AnalyzeNodeType;
        std::function<std::optional<std::int64_t>(std::string_view)> EvaluateInt;
    };

    // Resolve uma TypeExpression diferida para um Type concreto.
    static std::optional<Type> ResolveTypeExpression(
        const TypeExpression& expr,
        const Context& ctx
    );

    // Verifica se um tipo concreto satisfaz um padrao (incluindo i(auto),
    // u(auto), f(auto), q(auto), b(auto)).
    static bool MatchesTypePattern(
        const Type& concrete,
        const TypeExpression& pattern,
        const Context& ctx
    );

    // Avalia uma condicao textual de compilacao (ex.: "T > 32", "T == i32",
    // "T == i(auto)", "sizeof(T) >= 8", "true", "!false", "A && B", "A || B").
    // Devolve std::nullopt se nao for reconhecida como condicao de compilacao.
    static std::optional<bool> EvaluateConditionText(
        std::string_view text,
        const Context& ctx,
        const Type* subjectType = nullptr
    );

    // Avalia uma condicao AST (ex.: em 'if (T > 32)' ou 'if (T == i(auto))').
    // Devolve std::nullopt se for uma condicao de runtime normal.
    static std::optional<bool> EvaluateConditionNode(
        const Node* node,
        const Context& ctx
    );
};

} // namespace Emux
