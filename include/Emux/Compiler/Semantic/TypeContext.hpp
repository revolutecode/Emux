#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Compiler/Semantic/TypeExpression.hpp"

namespace Emux
{

// Estado de uma entrada do TypeContext. Nesta fase (TypeAnalyzer(1)) apenas os
// tipos obvios e independentes de contexto sao resolvidos; tudo o que dependa
// de usings, structs, templates ou de avaliacao em comptime fica diferido para
// o TypeAnalyzer(2)/ComptimeResolver.
enum class TypeResolution : std::uint8_t
{
    Resolved,
    Deferred
};

struct TypeAnalysis
{
    // Forma sintatica escrita na fonte.
    TypeExpression Expression;

    // Tipo concreto quando Resolution == Resolved. Invalido quando diferido.
    Type Resolved;

    TypeResolution Resolution = TypeResolution::Deferred;

    bool IsResolved() const
    {
        return Resolution == TypeResolution::Resolved && Resolved.IsValid();
    }
};

// Contexto de tipos de um modulo. Vive em Module, ao lado das tabelas
// semanticas, e e preenchido pela primeira passagem do TypeAnalyzer antes de
// qualquer analise semantica.
class TypeContext
{
public:
    explicit TypeContext(std::uint32_t pointerBits = 64)
        : m_PointerBits(pointerBits)
    {
    }

    std::uint32_t PointerBits() const
    {
        return m_PointerBits;
    }

    // Registra a analise de um texto de tipo. A chave e o texto normalizado
    // (espacos colapsados), por isso a mesma grafia vinda de sitios diferentes
    // partilha a entrada. A primeira classificacao vence: nao ha rerresolucao
    // dentro da mesma passagem.
    void Record(
        std::string_view text,
        TypeExpression expression,
        std::optional<Type> resolved
    );

    const TypeAnalysis* Find(std::string_view text) const;

    bool Empty() const
    {
        return m_Types.empty();
    }

    std::size_t Size() const
    {
        return m_Types.size();
    }

    const std::unordered_map<std::string, TypeAnalysis>& All() const
    {
        return m_Types;
    }

    // Texto canonico usado como chave: remove espacos nas pontas e colapsa
    // sequencias interiores num unico espaco.
    static std::string Normalize(std::string_view text);

private:
    std::uint32_t m_PointerBits = 64;
    std::unordered_map<std::string, TypeAnalysis> m_Types;
};

} // namespace Emux
