#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/Semantic/Type.hpp>
#include <Emux/Compiler/Semantic/TypeExpression.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Emux
{

// Resolve condicoes de compilacao em statements 'if' e templates,
// extrai valores comptime de nos AST (literais, bytesof, bitsof, typeof,
// chamadas de variavel, operacoes binarias simples).
// A resolucao de TypeExpressions (typeof, A || B, cond ? A : B,
// T where cond, constrangimentos, i(auto)/u(auto)/...) e feita
// pelo TypeAnalyzer; este so avalia condicoes e extrai valores.
class ComptimeResolver
{
public:
    struct Context
    {
        std::uint32_t PointerBits = 64;
        // Escopo textual onde a expressao de tipo foi escrita (para resolver
        // structs genericas do modulo certo).
        std::string ScopePrefix;
        // Resolve um nome para o seu tipo (using, struct, enum, template).
        std::function<std::optional<Type>(std::string_view)> ResolveName;
        // Resolve um padrao de tipo (para MatchesTypePattern).
        std::function<std::optional<TypeExpression>(std::string_view)> ResolveTypePattern;
        // Avalia typeof(expr) -> Type.
        std::function<std::optional<Type>(std::string_view)> EvaluateTypeof;
        // Analisa o tipo de um no AST (para typeof, bytesof, bitsof em nos).
        std::function<std::optional<Type>(const Node*)> AnalyzeNodeType;
        // Avalia uma expressao inteira textual (para arrays com tamanho expressao).
        std::function<std::optional<std::int64_t>(std::string_view)> EvaluateInt;
    };

    // Verifica se um tipo concreto satisfaz um padrao (incluindo i(auto),
    // u(auto), f(auto), q(auto), b(auto)). Usa TypeAnalyzer::MatchesTypePattern.
    static bool MatchesTypePattern(
        const Type& concrete,
        const TypeExpression& pattern,
        const Context& ctx
    );

    // Avalia uma condicao textual de compilacao (ex.: "T > 32", "T == i32",
    // "T == i(auto)", "bytesof(T) >= 8", "true", "!false", "A && B", "A || B").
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
