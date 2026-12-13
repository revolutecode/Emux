#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Compiler/Semantic/TypeContext.hpp"
#include "Emux/Compiler/Semantic/TypeExpression.hpp"

namespace Emux
{

struct Module;
struct SemanticContext;

// Primeira passagem de analise de tipos, por modulo. Reconhece os tipos
// obvios (primitivos, ponteiros, arrays de tamanho literal) e **resolve
// completamente** as expressoes de tipo que nao dependem de comptime:
// nomes (usings, structs, enums, templates ja conhecidos), ponteiros,
// arrays com tamanho literal, AnyWidth que possa ser inferido do contexto.
// Expressoes que precisam de comptime (typeof, alternate, conditional,
// where, constraints, arrays com tamanho expressao) sao registradas e
// resolvidas depois pelo ComptimeResolver/TypeAnalyzer(2).
class TypeAnalyzer
{
public:
    // Contexto para resolucao de nomes (usings, structs, enums, templates).
    struct ResolveContext
    {
        // Resolve um nome para o seu tipo (using, struct, enum, template).
        // Deve ser fornecido pelo modulo (via TypeContext/SemanticContext).
        using ResolveNameFn = std::function<std::optional<Type>(std::string_view)>;
        ResolveNameFn ResolveName;

        // Largura do ponteiro do target.
        std::uint32_t PointerBits = 64;

        // Larguras ja inferidas para classes i/u/f/q/b (para templates implicitos).
        const std::unordered_map<char, Type>* InferredWidths = nullptr;
    };

    // Primeira passagem: percorre o modulo, regista todas as expressoes de tipo
    // no TypeContext e resolve as que nao precisam de comptime.
    // Nao emite diagnosticos; nomes desconhecidos ficam diferidos.
    static void AnalyzeAll(std::vector<Module>& modules, std::uint32_t pointerBits);
    static void AnalyzeModule(Module& module, std::uint32_t pointerBits);

    // Segunda passagem: resolve as expressoes diferidas no TypeContext usando
    // informacoes ja disponiveis (apos ComptimeResolver). Deve ser chamada
    // depois que o ComptimeResolver processou condições e inferiu larguras.
    static void ResolveDeferred(std::vector<Module>& modules);

    // Resolve uma TypeExpression completa. Usa o ResolveContext para nomes.
    // Devolve nullopt se a expressao precisar de comptime (typeof, alternate
    // onde ambos os lados falham, conditional/where/constraint com condicao
    // indeterminada, AnyWidth sem inferencia, array com tamanho expressao).
    static std::optional<Type> ResolveTypeExpression(
        const TypeExpression& expr,
        const ResolveContext& ctx
    );

    // Verifica se um tipo concreto casa com um padrao (AnyWidth, Alternate,
    // ou nome que expande para padrao via ResolveTypePattern).
    static bool MatchesTypePattern(
        const Type& concrete,
        const TypeExpression& pattern,
        const ResolveContext& ctx
    );
};

} // namespace Emux
