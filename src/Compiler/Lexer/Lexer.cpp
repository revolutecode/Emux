#include <Emux/Compiler/Lexer/Lexer.hpp>
#include <Emux/Compiler/Lexer/Keywords.hpp>

#include <cctype>


namespace Emux
{


Lexer::Lexer(FrontendContext& context, const SourceFile& source):
    m_Context(context),
    m_Source(source)
{
}


void Lexer::Tokenize()
{
    std::vector<Token> tokens;


    while(Current() != '\0')
    {
        tokens.push_back(
            ScanToken()
        );
    }


    tokens.push_back(
    {
        TokenType::EndOfFile,
        "",
        {
            m_Source.GetName(),
            m_Line,
            m_Column
        }
    });

    m_Context.Tokens = std::move(tokens);
}


char Lexer::Current() const
{
    if (m_Position >= m_Source.Size())
        return '\0';
    return m_Source[m_Position];
}

char Lexer::Peek() const
{
    if(m_Position + 1 >= m_Source.Size())
    {
        return '\0';
    }


    return m_Source[m_Position + 1];
}

char Lexer::PeekNext() const
{
    const auto& source = m_Source;


    if(m_Position + 2 >= source.Size())
    {
        return '\0';
    }


    return source[m_Position + 2];
}

void Lexer::Advance()
{
    if (Current() == '\0') {
        return;
    }

    if(Current() == '\n')
    {
        m_Line++;
        m_Column = 1;
    }
    else
    {
        m_Column++;
    }


    m_Position++;
}


Token Lexer::ScanToken()
{
    SourceLocation location
    {
        .File = m_Source.GetName(),
        .Line = m_Line,
        .Column = m_Column,
        .Offset = m_Position
    };

    // Comentário: '//' (linha) e '/* ... */' (bloco). Detetados antes dos
    // operadores '/' (Div) e '/=' (DivAssign), que partilham o prefixo '/'.
    if(Current() == '/' && Peek() == '/')
    {
        SkipLineComment();

        return ScanToken();
    }

    if(Current() == '/' && Peek() == '*')
    {
        SkipBlockComment();

        return ScanToken();
    }

    if(Current() == '\'')
    {
        return ScanChar();
    }

    if(Current() == '"')
    {
        return ScanString();
    }

    // Ignorar espaços e carriage return (Windows \r\n)
    char c = Current();
    if(c == ' ' || c == '\t' || c == '\r')
    {
        Advance();

        return ScanToken();
    }


    // Nova linha
    if(c == '\n')
    {
        Advance();

        return
        {
            TokenType::NewLine,
            "\\n",
            location
        };
    }


    // Símbolos

    // Operadores de três caracteres primeiro (partilham prefixo com os de dois)
    if (c == '<' && Peek() == '<' && PeekNext() == '=')
    {
        Advance();
        Advance();
        Advance();
        return
        {
            TokenType::LeftShiftAssign,
            "<<=",
            location
        };
    } else if (c == '>' && Peek() == '>' && PeekNext() == '=')
    {
        Advance();
        Advance();
        Advance();
        return
        {
            TokenType::RightShiftAssign,
            ">>=",
            location
        };
    }

    // Operadores de dois caracteres
    if (c  == '-' && Peek() == '>')
    {
        Advance();
        Advance();
        return
        {
            TokenType::Pointer,
            "->",
            location
        };
    } else if (c == '+' && Peek() == '+')
    {
        Advance();
        Advance();
        return
        {
            TokenType::PlusPlus,
            "++",
            location
        };
    } else if (c == '-' && Peek() == '-')
    {
        Advance();
        Advance();
        return
        {
            TokenType::MinusMinus,
            "--",
            location
        };
    } else if (c  == '>' && Peek() == '>')
    {
        Advance();
        Advance();
        return
        {
            TokenType::RightShift,
            ">>",
            location
        };
    } else if (c  == '<' && Peek() == '<')
    {
        Advance();
        Advance();
        return
        {
            TokenType::LeftShift,
            "<<",
            location
        };
    } else if (c == '+' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::PlusAssign,
            "+=",
            location
        };
    } else if (c == '-' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::MinusAssign,
            "-=",
            location
        };
    } else if (c == '*' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::MulAssign,
            "*=",
            location
        };
    } else if (c == '/' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::DivAssign,
            "/=",
            location
        };
    } else if (c == '%' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::ModAssign,
            "%=",
            location
        };
    } else if (c == '&' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::AndAssign,
            "&=",
            location
        };
    } else if (c == '|' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::OrAssign,
            "|=",
            location
        };
    } else if (c == '^' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::XorAssign,
            "^=",
            location
        };
    } else if (c == '&' && Peek() == '&')
    {
        // Curto-circuito logico. O '&=' de cima ja nao casa (Peek e '&') e a
        // '&' bit-a-bit continua no switch de um caractere; 'a & &b' passa a
        // ser lido como 'a && b', exactamente como em C.
        Advance();
        Advance();
        return
        {
            TokenType::LogicalAnd,
            "&&",
            location
        };
    } else if (c == '|' && Peek() == '|')
    {
        Advance();
        Advance();
        return
        {
            TokenType::LogicalOr,
            "||",
            location
        };
    } else if (c == '=' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::Equal,
            "==",
            location
        };
    } else if (c == '!' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::NotEqual,
            "!=",
            location
        };
    } else if (c == '<' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::LessEqual,
            "<=",
            location
        };
    } else if (c == '>' && Peek() == '=')
    {
        Advance();
        Advance();
        return
        {
            TokenType::GreaterEqual,
            ">=",
            location
        };
    }

    switch(c)
    {

        case '#':
            Advance();

            return
            {
                TokenType::Hash,
                "#",
                location
            };

        case '(':
            Advance();

            return
            {
                TokenType::LeftParen,
                "(",
                location
            };

        case ')':
            Advance();

            return
            {
                TokenType::RightParen,
                ")",
                location
            };

        case '[':
            Advance();

            return
            {
                TokenType::LeftBracket,
                "[",
                location
            };


        case ']':
            Advance();

            return
            {
                TokenType::RightBracket,
                "]",
                location
            };

        case '{':
            Advance();

            return
            {
                TokenType::LeftBrace,
                "{",
                location
            };


        case '}':
            Advance();

            return
            {
                TokenType::RightBrace,
                "}",
                location
            };


        case ':':
            // Verifica se o próximo caractere é ':' para formar '::' (qualificador de módulo).
            if (Peek() == ':')
            {
                Advance(); // consome o primeiro ':'
                Advance(); // consome o segundo ':'

                return
                {
                    TokenType::DoubleColon,
                    "::",
                    location
                };
            }

            Advance();

            return
            {
                TokenType::Colon,
                ":",
                location
            };


        case ',':
            Advance();

            return
            {
                TokenType::Comma,
                ",",
                location
            };


        case '=':
            Advance();

            return
            {
                TokenType::Assign,
                "=",
                location
            };

        case ';':
            Advance();

            return
            {
                TokenType::Semicolon,
                ";",
                location
            };

        case '+':
            Advance();

            return
            {
                TokenType::Plus,
                "+",
                location
            };

        case '-':
            Advance();

            return
            {
                TokenType::Minus,
                "-",
                location
            };

        case '*':
            Advance();

            return
            {
                TokenType::Mul,
                "*",
                location
            };

        case '<':
            Advance();

            return
            {
                TokenType::Less,
                "<",
                location
            };

        case '>':
            Advance();

            return
            {
                TokenType::Greater,
                ">",
                location
            };

        case '/':
            Advance();

            return
            {
                TokenType::Div,
                "/",
                location
            };

        case '%':
            Advance();

            return
            {
                TokenType::Mod,
                "%",
                location
            };


        case '&':
            Advance();

            return
            {
                TokenType::And,
                "&",
                location
            };

        case '|':
            Advance();

            return
            {
                TokenType::Or,
                "|",
                location
            };

        case '^':
            Advance();

            return
            {
                TokenType::Xor,
                "^",
                location
            };

        case '~':
            Advance();

            return
            {
                TokenType::Not,
                "~",
                location
            };

        case '!':
            Advance();

            return
            {
                TokenType::LogicalNot,
                "!",
                location
            };

        case '.':
            if (Peek() == '.' && PeekNext() == '.') {
                Advance();
                Advance();
                Advance();

                return
                {
                    TokenType::Ellipsis,
                    "...",
                    location
                };
            }

            Advance();

            return
            {
                TokenType::Dot,
                ".",
                location
            };

        case '?':
            Advance();

            return
            {
                TokenType::Question,
                "?",
                location
            };
    }


    // Número

    if(std::isdigit(static_cast<unsigned char>(c)) || (Current() == '0' && Peek() == 'x'))
    {
        return ScanNumber();
    }


    // Identificador

    if(std::isalpha(static_cast<unsigned char>(c)) || c == '_')
    {
        return ScanIdentifierOrKeyword();
    }


    // Desconhecido

    Advance();

    return
    {
        TokenType::Unknown,
        std::string(1,c),
        location
    };
}


Token Lexer::ScanIdentifierOrKeyword()
{
    SourceLocation location
    {
        .File = m_Source.GetName(),
        .Line = m_Line,
        .Column = m_Column,
        .Offset = m_Position
    };


    std::string text;


    while(
        std::isalnum(static_cast<unsigned char>(Current()))
        ||
        Current() == '_'
    )
    {
        text += Current();
        Advance();
    }

    location.Length = text.size();
    TokenType type = TokenType::Identifier;

    // Tipos primitivos (u8, i32, f64, q32.16, ...) continuam a ser
    // identificadores: o TypeExpressionParser e que os interpreta a partir do texto.
    // Isto evita colisoes com identificadores comuns como 'i2' ou 'b1'.
    for (const Keyword& keyword : kKeywords)
    {
        if (text == keyword.Text)
        {
            type = keyword.Type;
            break;
        }
    }

    return
    {
        type,
        text,
        location
    };
}

Token Lexer::ScanNumber()
{
    SourceLocation location
    {
        .File = m_Source.GetName(),
        .Line = m_Line,
        .Column = m_Column,
        .Offset = m_Position
    };


    std::string text;


    // hexadecimal

    if(Current() == '0' && Peek() == 'x')
    {
        text += Current();
        Advance();

        text += Current();
        Advance();


        while(
            std::isxdigit(static_cast<unsigned char>(Current()))
        )
        {
            text += Current();

            Advance();
        }
    }
    else
    {

        while(
            std::isdigit(static_cast<unsigned char>(Current()))
        )
        {
            text += Current();

            Advance();
        }

        // Literal decimal: parte fracionaria opcional.
        if (Current() == '.' && std::isdigit(static_cast<unsigned char>(Peek())))
        {
            text += Current();
            Advance();

            while (
                std::isdigit(static_cast<unsigned char>(Current()))
            )
            {
                text += Current();
                Advance();
            }
        }

    }


    location.Length = text.size();


    return
    {
        TokenType::Number,
        text,
        location
    };
}

Token Lexer::ScanString()
{
    SourceLocation location
    {
        .File = m_Source.GetName(),
        .Line = m_Line,
        .Column = m_Column,
        .Offset = m_Position
    };

    Advance();

    std::string text;

    while(
        Current() != '"'
        &&
        Current() != '\0'
        &&
        Current() != '\n'
        &&
        Current() != '\r'
    )
    {
        if (Current() == '\\')
        {
            const SourceLocation escapeLocation
            {
                .File = m_Source.GetName(),
                .Line = m_Line,
                .Column = m_Column,
                .Offset = m_Position
            };

            Advance();

            const char escaped = Current();

            switch (escaped)
            {
                case '0': text.push_back('\0'); Advance(); break;
                case 'n': text.push_back('\n'); Advance(); break;
                case 'r': text.push_back('\r'); Advance(); break;
                case 't': text.push_back('\t'); Advance(); break;
                case '\\': text.push_back('\\'); Advance(); break;
                case '"': text.push_back('"'); Advance(); break;
                case 'x':
                {
                    Advance();

                    int value = 0;
                    int digits = 0;

                    while (digits < 2 &&
                           std::isxdigit(static_cast<unsigned char>(Current())))
                    {
                        const char digit = Current();
                        const int nibble = std::isdigit(static_cast<unsigned char>(digit))
                            ? digit - '0'
                            : (digit | 0x20) - 'a' + 10;
                        value = value * 16 + nibble;
                        ++digits;
                        Advance();
                    }

                    if (digits != 2)
                    {
                        m_Context.Diagnostics.Add(
                            DiagnosticLevel::Error,
                            escapeLocation,
                            "Invalid \\x escape; expected two hex digits."
                        );
                    }

                    text.push_back(static_cast<char>(value));
                    break;
                }
                default:
                    m_Context.Diagnostics.Add(
                        DiagnosticLevel::Error,
                        escapeLocation,
                        std::string("Invalid escape sequence '\\") + escaped + "'."
                    );
                    text.push_back(escaped);
                    Advance();
                    break;
            }

            continue;
        }

        text += Current();

        Advance();
    }

    if(Current() == '"')
    {
        Advance();
    }
    else
    {
        m_Context.Diagnostics.Add(
            DiagnosticCode::E0002_UnterminatedString,
            DiagnosticLevel::Error,
            location,
            "Unterminated string literal."
        );
    }

    location.Length = m_Position - location.Offset;

    return
    {
        TokenType::String,
        text,
        location
    };
}

Token Lexer::ScanChar()
{
    SourceLocation location
    {
        .File = m_Source.GetName(),
        .Line = m_Line,
        .Column = m_Column,
        .Offset = m_Position
    };

    Advance(); // consome o aspas simples de abertura

    char value = '\0';

    if (Current() == '\\')
    {
        Advance();
        const char escaped = Current();
        switch (escaped)
        {
            case '0': value = '\0'; Advance(); break;
            case 'n': value = '\n'; Advance(); break;
            case 'r': value = '\r'; Advance(); break;
            case 't': value = '\t'; Advance(); break;
            case '\\': value = '\\'; Advance(); break;
            case '\'': value = '\''; Advance(); break;
            default:
                value = escaped;
                Advance();
                break;
        }
    }
    else
    {
        value = Current();
        Advance();
    }

    if (Current() == '\'')
    {
        Advance(); // consome o aspas simples de fechamento
    }
    else
    {
        m_Context.Diagnostics.Add(
            DiagnosticCode::E0002_UnterminatedString,
            DiagnosticLevel::Error,
            location,
            "Unterminated character literal."
        );
    }

    location.Length = m_Position - location.Offset;

    return
    {
        TokenType::Char,
        std::string(1, value),
        location
    };
}

void Lexer::SkipLineComment()
{
    while(
        Current() != '\n'
        &&
        Current() != '\0'
    )
    {
        Advance();
    }
}

void Lexer::SkipBlockComment()
{

    // pula o '/*' inicial

    Advance();
    Advance();


    while(Current() != '\0')
    {

        if(
            Current() == '*'
            &&
            Peek() == '/'
        )
        {
            Advance();
            Advance();

            return;
        }


        Advance();
    }

}

}
