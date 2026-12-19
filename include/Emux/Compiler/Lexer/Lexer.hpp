#pragma once
#include <vector>
#include <cstdint>

#include <Emux/Compiler/FrontendContext.hpp>
#include <Emux/Compiler/SourceFile.hpp>
#include <Emux/Compiler/Token.hpp>

namespace Emux
{


class Lexer
{

public:

    Lexer(
        FrontendContext& context,
        const SourceFile& source
    );


    void Tokenize();


private:

    char Current() const;
    char Peek() const;
    char PeekNext() const;

    void Advance();

    Token ScanToken();
    Token ScanIdentifierOrKeyword();
    Token ScanNumber();
    Token ScanString();
    Token ScanChar();

    void SkipLineComment();
    void SkipBlockComment();

private:

    FrontendContext& m_Context;
    const SourceFile& m_Source;

    size_t m_Position = 0;

    uint32_t m_Line = 1;

    uint32_t m_Column = 1;

};

};