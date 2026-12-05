#pragma once

#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/Diagnostics.hpp>
#include <Emux/Compiler/Token.hpp>

#include <cstddef>
#include <optional>
#include <vector>

namespace Emux
{

// Componente dedicado ao parsing de grupos de atributos [[...]] e de
// atributos inline em seccoes ([[a] Nome]). Produz AttrListBuilder / AttrList
// normalizados e tipados, mantendo o Parser comum focado na gramatica.
class AttrParser
{
public:
    struct ParseResult
    {
        AttrListBuilder Attrs;
        std::optional<Token> InlineScopeName;
    };

    AttrParser(
        const std::vector<Token>& tokens,
        std::size_t& position,
        Diagnostics& diagnostics
    );

    std::size_t& GetPosition() { return m_Position; }

    bool IsGroupAttrStart() const;
    ParseResult ParseGroup();

private:
    const std::vector<Token>& m_Tokens;
    std::size_t& m_Position;
    Diagnostics& m_Diagnostics;

    bool IsAtEnd() const;
    const Token& Current() const;
    const Token& Peek(std::size_t offset) const;
    void Advance();
    bool Check(TokenType type) const;
    bool Match(TokenType type);
    void SkipNewLines();
    bool Consume(TokenType type, const char* message);
    void Synchronize();
};

} // namespace Emux
