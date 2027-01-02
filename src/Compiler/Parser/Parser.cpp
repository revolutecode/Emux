#include "Emux/Compiler/AST/IRNode.hpp"
#include "Emux/Compiler/AttrList.hpp"
#include "Emux/Compiler/Diagnostic.hpp"
#include "Emux/Compiler/Parser/OptionalToken.hpp"
#include "Emux/Compiler/Token.hpp"
#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Compiler/SourceLocation.hpp"
#include "Emux/Compiler/TokenType.hpp"
#include <Emux/Compiler/Parser/Parser.hpp>
#include <Emux/Compiler/Lexer/Lexer.hpp>
#include <sstream>
#include <Emux/Compiler/AST/VariableCallNode.hpp>
#include <Emux/Compiler/AST/UsingNode.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/FunctionCallNode.hpp>
#include <Emux/Compiler/AST/AssignmentNode.hpp>
#include <Emux/Compiler/AST/CastNode.hpp>
#include <Emux/Compiler/AST/SizeNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/ReturnNode.hpp>
#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/TernaryNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/IndexNode.hpp>
#include <Emux/Compiler/AST/EnumNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/MemberAccessNode.hpp>
#include <Emux/Compiler/AST/AggregateNode.hpp>
#include <Emux/Compiler/AST/ControlFlowNodes.hpp>
#include <Emux/Compiler/AST/ConcurrencyNode.hpp>
#include <Emux/Utilities/BigInt.hpp>
#include <Emux/Utilities/NumericLiteral.hpp>
#include <optional>
#include <stdexcept>
#include <charconv>
#include <cctype>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

namespace
{

// Operação correspondente a um token de atribuição composta ('+=', '-='...).
std::optional<BinaryOperation> CompoundOperation(TokenType type)
{
    switch (type)
    {
        case TokenType::PlusAssign:      return BinaryOperation::Add;
        case TokenType::MinusAssign:     return BinaryOperation::Sub;
        case TokenType::MulAssign:       return BinaryOperation::Mul;
        case TokenType::DivAssign:       return BinaryOperation::Div;
        case TokenType::ModAssign:       return BinaryOperation::Mod;
        case TokenType::AndAssign:       return BinaryOperation::And;
        case TokenType::OrAssign:        return BinaryOperation::Or;
        case TokenType::XorAssign:       return BinaryOperation::Xor;
        case TokenType::LeftShiftAssign: return BinaryOperation::Lshift;
        case TokenType::RightShiftAssign:return BinaryOperation::Rshift;
        default:                         return std::nullopt;
    }
}

// '=' ou qualquer atribuição composta.
bool IsAssignToken(TokenType type)
{
    return type == TokenType::Assign || CompoundOperation(type).has_value();
}

} // namespace

Parser::Parser(
    FrontendContext& context
):
    m_Context(context)
{
}

bool Parser::IsAtEnd() const
{
    return Current().Type == TokenType::EndOfFile || m_Position >= m_Context.Tokens.size();
}

const Token& Parser::Current() const
{
    return m_Context.Tokens[m_Position];
}

const Token& Parser::Previous() const
{
    return m_Context.Tokens[m_Position - 1];
}

const Token& Parser::Peek(size_t offset) const
{
    if (m_Position + offset >= m_Context.Tokens.size())
        return m_Context.Tokens[m_Context.Tokens.size()-1];
    return m_Context.Tokens[m_Position + offset];
}

void Parser::Advance()
{
    if(!IsAtEnd())
    {
        ++m_Position;
    }
}

bool Parser::Check(TokenType type) const
{
    if(IsAtEnd())
    {
        return false;
    }

    return Current().Type == type;
}

OptionalToken Parser::Match(TokenType type)
{
    if(!Check(type))
    {
        return std::nullopt;
    }

    Advance();

    return Previous();
}

OptionalToken Parser::Consume(
    TokenType type,
    std::string_view message
)
{
    auto token = Match(type);

    if (token)
    {
        return token;
    }

    m_Context.Diagnostics.Add(
    	DiagnosticLevel::Error,
        Current().Location,
        message
    );

    return std::nullopt;
}

bool Parser::CheckTypeArgumentEnd() const
{
    return Check(TokenType::Greater) || Check(TokenType::RightShift);
}

std::optional<Token> Parser::ConsumeTypeArgumentEnd(std::string_view message)
{
    if (Check(TokenType::Greater))
    {
        const Token consumed = Current();
        Advance();
        return consumed;
    }

    if (Check(TokenType::RightShift))
    {
        const Token original = Current();

        Token consumed = original;
        consumed.Type = TokenType::Greater;
        consumed.Text = ">";
        consumed.Location.Length = 1;

        Token remaining = original;
        remaining.Type = TokenType::Greater;
        remaining.Text = ">";
        remaining.Location.Offset += 1;
        remaining.Location.Column += 1;
        remaining.Location.Length = 1;

        // Consome o primeiro '>' e deixa o segundo no token atual para o
        // nivel exterior de um generico aninhado.
        m_Context.Tokens[m_Position] = remaining;
        return consumed;
    }

    m_Context.Diagnostics.Add(
        DiagnosticLevel::Error,
        Current().Location,
        message
    );

    return std::nullopt;
}

std::optional<Token> Parser::ParseTypeToken(std::string_view message)
{
    Token type;
    
    // Function pointer: ^(args) retorno
    // Ex: ^(int, int) i32
    if (Check(TokenType::Xor))
    {
        const SourceLocation xorLoc = Current().Location;
        Advance(); // '^'
        SkipNewLines();

        if (!Consume(TokenType::LeftParen, "Expected '(' after '^' in function pointer type."))
        {
            return std::nullopt;
        }

        std::string argsText;
        bool firstArg = true;

        while (!Check(TokenType::RightParen) && !IsAtEnd())
        {
            if (!firstArg)
            {
                // Espera vírgula entre argumentos
                if (!Consume(TokenType::Comma, "Expected ',' between function pointer parameters."))
                {
                    return std::nullopt;
                }
                SkipNewLines();
            }

            auto argType = ParseTypeToken("Expected parameter type in function pointer.");
            if (!argType.has_value())
            {
                return std::nullopt;
            }
            if (!firstArg)
            {
                argsText += ", ";
            }
            argsText += argType->Text;
            firstArg = false;

            if (!Check(TokenType::RightParen) && !Check(TokenType::Comma))
            {
                // Se não vem ',' nem ')', algo está errado
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected ',' or ')' in function pointer parameter list."
                );
                return std::nullopt;
            }
        }

        if (!Consume(TokenType::RightParen, "Expected ')' after function pointer parameters."))
        {
            return std::nullopt;
        }

        SkipNewLines();

        // Tipo de retorno
        auto retType = ParseTypeToken(message);
        if (!retType.has_value())
        {
            return std::nullopt;
        }

        type.Type = TokenType::Identifier;
        type.Text = "^(" + argsText + ") " + retType->Text;
        type.Location = xorLoc;
        
        // Pinteiros/arrays após o tipo de retorno
        while (Check(TokenType::Mul))
        {
            type.Text += '*';
            Advance();
        }

        while (Check(TokenType::LeftBracket))
        {
            const SourceLocation bracketLoc = Current().Location;
            Advance(); // Consome '['
            SkipNewLines();

            int depth = 1;
            std::string sizeText;
            while (!IsAtEnd() && depth > 0)
            {
                const Token& tok = Current();
                if (tok.Type == TokenType::LeftBracket)
                {
                    ++depth;
                }
                else if (tok.Type == TokenType::RightBracket)
                {
                    --depth;
                    if (depth == 0)
                    {
                        Advance();
                        break;
                    }
                }

                if (tok.Type == TokenType::NewLine)
                {
                    if (!sizeText.empty() && sizeText.back() != ' ') sizeText.push_back(' ');
                    Advance();
                    continue;
                }

                if (!sizeText.empty())
                {
                    const char last = sizeText.back();
                    const char first = tok.Text.empty() ? '\0' : tok.Text.front();
                    if ((std::isalnum(static_cast<unsigned char>(last)) || last == '_') &&
                        (std::isalnum(static_cast<unsigned char>(first)) || first == '_'))
                    {
                        sizeText.push_back(' ');
                    }
                }

                sizeText += tok.Text;
                Advance();
            }

            if (depth != 0)
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    bracketLoc,
                    "Expected ']' after array size."
                );
                return std::nullopt;
            }

            if (sizeText.empty())
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    bracketLoc,
                    "Expected array size in '[' ... ']'."
                );
                return std::nullopt;
            }

            type.Text += '[' + sizeText + ']';
        }

        return type;
    }
    
    if (Check(TokenType::LeftParen))
    {
        const SourceLocation parenLoc = Current().Location;
        Advance(); // '('
        SkipNewLines();
        auto inner = ParseTypeToken(message);
        if (!inner.has_value())
        {
            return std::nullopt;
        }
        SkipNewLines();
        if (!Consume(TokenType::RightParen, "Expected ')' in type expression."))
        {
            return std::nullopt;
        }
        type = *inner;
        type.Location = parenLoc;
        type.Text = "(" + inner->Text + ")";

        if (Check(TokenType::LeftParen) &&
            Peek(1).Type == TokenType::Identifier &&
            Peek(1).Text == "auto" &&
            Peek(2).Type == TokenType::RightParen)
        {
            Advance(); // '('
            Advance(); // 'auto'
            Advance(); // ')'
            type.Text += "(auto)";
        }
    }
    else
    {
        // Aceita identificadores comuns, as palavras-chave 'atomic'/'future'
        // e tipos primitivos reconhecidos pelo lexer (u8, i32, f64, q32.16, etc.).
        std::optional<Token> base;
        if (Check(TokenType::Atomic) || Check(TokenType::Future))
        {
            base = Consume(Current().Type, message);
        }
        else if (Check(TokenType::UIntType) || Check(TokenType::IntType) ||
                 Check(TokenType::BufType) || Check(TokenType::FloatType) ||
                 Check(TokenType::FixedType))
        {
            base = Consume(Current().Type, message);
        }
        else
        {
            base = Consume(TokenType::Identifier, message);
        }

        if (!base.has_value())
        {
            return std::nullopt;
        }

        type = *base;
    }

    // typeof(expr): o texto da expressao e guardado tal como escrito entre
    // parenteses. A resolucao e adiada (TypeAnalyzer(2)/ComptimeResolver).
    if (type.Text == "typeof" && Check(TokenType::LeftParen))
    {
        int depth = 0;
        bool closed = false;

        auto appendToken = [](std::string& out, const Token& token)
        {
            if (token.Type == TokenType::NewLine)
            {
                out.push_back(' ');
                return;
            }

            if (!out.empty())
            {
                const char last = out.back();
                const char first = token.Text.empty() ? '\0' : token.Text.front();
                if ((std::isalnum(static_cast<unsigned char>(last)) || last == '_') &&
                    (std::isalnum(static_cast<unsigned char>(first)) || first == '_'))
                {
                    out.push_back(' ');
                }
            }

            if (token.Type == TokenType::String)
            {
                out.push_back('"');
                for (const char c : token.Text)
                {
                    if (c == '"' || c == '\\')
                    {
                        out.push_back('\\');
                    }
                    out.push_back(c);
                }
                out.push_back('"');
                return;
            }

            out += token.Text;
        };

        while (!IsAtEnd())
        {
            const Token& token = Current();
            if (token.Type == TokenType::LeftParen)
            {
                ++depth;
            }
            else if (token.Type == TokenType::RightParen)
            {
                --depth;
            }

            appendToken(type.Text, token);
            Advance();

            if (depth == 0)
            {
                closed = true;
                break;
            }
        }

        if (!closed)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                type.Location,
                "Expected ')' after typeof expression."
            );
            return std::nullopt;
        }
    }
    // i(auto), u(auto), f(auto), q(auto), b(auto): classe de tipo com largura
    // livre. A largura concreta e decidida pela resolucao em comptime.
    else if (type.Text.size() == 1 &&
        std::string_view("uUiIfFqQbB").find(type.Text[0]) != std::string_view::npos &&
        Check(TokenType::LeftParen) &&
        Peek(1).Type == TokenType::Identifier &&
        Peek(1).Text == "auto" &&
        Peek(2).Type == TokenType::RightParen)
    {
        Advance(); // '('
        Advance(); // 'auto'
        Advance(); // ')'
        type.Text += "(auto)";
    }

    // Ponto fixo q<bits>.<scale>: o lexer separa o '.' do numero.
    if ((type.Text.starts_with("q") || type.Text.starts_with("Q")) &&
        Check(TokenType::Dot) &&
        Peek(1).Type == TokenType::Number)
    {
        Advance();
        type.Text += "." + Current().Text;
        Advance();
    }

    // Tipo qualificado por escopo: Secao::Tipo (usings definidos noutro módulo).
    std::vector<std::string> typeParts{type.Text};
    while (Check(TokenType::DoubleColon))
    {
        Advance();

        OptionalToken part = Consume(TokenType::Identifier, message);
        if (!part.has_value() &&
            (Check(TokenType::UIntType) || Check(TokenType::IntType) ||
             Check(TokenType::BufType) || Check(TokenType::FloatType) ||
             Check(TokenType::FixedType)))
        {
            part = Consume(Current().Type, message);
        }
        if (!part.has_value())
        {
            return std::nullopt;
        }

        typeParts.push_back(part->get().Text);
    }

    // Aplica renomeacoes ativas de 'from ... to ...' ao nome do tipo. Tipos
    // compostos (typeof/parenteses) nao sao nomes simples de simbolo.
    const bool translateName = HasActiveRenames() &&
        !typeParts.empty() &&
        typeParts.front().find('(') == std::string::npos &&
        typeParts.front().find(')') == std::string::npos &&
        typeParts.front() != "typeof";
    type.Text = translateName
        ? ResolveTypeReferenceName(typeParts, type.Location)
        : JoinNameParts(typeParts);

    // Parametros de tipo generico: Tipo<Arg1, Arg2, ...>
    // Ex: atomic<i32>, future<T>. Vem antes dos sufixos de ponteiro/array para
    // aceitar atomic<i32>*, future<atomic<i32>>[2], etc.
    if (Check(TokenType::Less))
    {
        Advance(); // '<'
        std::string argsText;
        bool firstArg = true;

        while (!CheckTypeArgumentEnd() && !IsAtEnd())
        {
            if (!firstArg)
            {
                if (!Consume(TokenType::Comma, "Expected ',' between type arguments."))
                {
                    return std::nullopt;
                }
                SkipNewLines();
            }

            auto argType = ParseTypeToken("Expected type argument.");
            if (!argType.has_value())
            {
                return std::nullopt;
            }
            if (!firstArg)
            {
                argsText += ", ";
            }
            argsText += argType->Text;
            firstArg = false;

            if (!CheckTypeArgumentEnd() && !Check(TokenType::Comma))
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected ',' or '>' in type argument list."
                );
                return std::nullopt;
            }
        }

        if (!ConsumeTypeArgumentEnd("Expected '>' after type arguments."))
        {
            return std::nullopt;
        }

        type.Text += '<' + argsText + '>';
    }

    while (Check(TokenType::Mul))
    {
        type.Text += '*';
        Advance();
    }

    // Sufixo de array: T[N] ou T[expr] (VLA)...
    while (Check(TokenType::LeftBracket))
    {
        const SourceLocation bracketLoc = Current().Location;
        Advance(); // Consome '['
        SkipNewLines();

        int depth = 1;
        std::string sizeText;
        while (!IsAtEnd() && depth > 0)
        {
            const Token& tok = Current();
            if (tok.Type == TokenType::LeftBracket)
            {
                ++depth;
            }
            else if (tok.Type == TokenType::RightBracket)
            {
                --depth;
                if (depth == 0)
                {
                    Advance();
                    break;
                }
            }

            if (tok.Type == TokenType::NewLine)
            {
                if (!sizeText.empty() && sizeText.back() != ' ') sizeText.push_back(' ');
                Advance();
                continue;
            }

            if (!sizeText.empty())
            {
                const char last = sizeText.back();
                const char first = tok.Text.empty() ? '\0' : tok.Text.front();
                if ((std::isalnum(static_cast<unsigned char>(last)) || last == '_') &&
                    (std::isalnum(static_cast<unsigned char>(first)) || first == '_'))
                {
                    sizeText.push_back(' ');
                }
            }

            sizeText += tok.Text;
            Advance();
        }

        if (depth != 0)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                bracketLoc,
                "Expected ']' after array size."
            );
            return std::nullopt;
        }

        if (sizeText.empty())
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                bracketLoc,
                "Expected array size in '[' ... ']'."
            );
            return std::nullopt;
        }

        type.Text += '[' + sizeText + ']';
    }

    // Alternancia de tipos A || B: decisao em tempo de compilacao (o resultado
    // e A ou B, nunca uma uniao). Fica como expressao diferida ate ao
    // ComptimeResolver.
    while (Check(TokenType::LogicalOr))
    {
        Advance();

        auto right = ParseTypeToken(message);
        if (!right.has_value())
        {
            return std::nullopt;
        }

        type.Text = "(" + type.Text + " || " + right->Text + ")";
    }

    return type;
}

void Parser::SkipNewLines()
{
    while(Match(TokenType::NewLine).has_value()){}
}

void Parser::AdvanceAndSNL()
{
    Advance();
    SkipNewLines();
}

void Parser::Synchronize()
{
    while(!IsAtEnd())
    {
        if(Match(TokenType::LeftBracket))
        {
            return;
        } else if(IsKeyword(Current().Type))
        {
            return;
        } else if(Match(TokenType::RightParen))
        {
            SkipNewLines();
            if (Match(TokenType::LeftBrace))
            {
                continue;
            }
            return;
        } else if(Match(TokenType::RightBrace))
        {
            return;
        }


        Advance();
    }
}

bool Parser::IsGroupAttrStart() const
{
    return Check(TokenType::LeftBracket) && Peek(1).Type == TokenType::LeftBracket;
}

bool Parser::IsLiteral() const
{
    return Check(TokenType::Number) || Check(TokenType::String) || Check(TokenType::Char);
}

bool Parser::IsLiteral(
    const Token& token
) const
{
    return (token.Type == TokenType::Number) || (token.Type == TokenType::String) || (token.Type == TokenType::Char);
}

bool Parser::IsBinary() const
{
    return IsBinary(Current());
}

// `nome(` ou `Escopo::nome(`. O lookahead de 4 tokens só vale quando os
// tokens intermédios são realmente '::', senão `a + b + (c)` seria lido
// como uma chamada.
bool Parser::IsCallStart() const
{
    if (Peek(1).Type == TokenType::LeftParen)
    {
        return true;
    }

    return Peek(1).Type == TokenType::DoubleColon &&
        Peek(2).Type == TokenType::Identifier &&
        Peek(3).Type == TokenType::LeftParen;
}

// Reconhece 'Nome<Tipo, ...>(' sem consumir. Aceita tipos simples,
// qualificados (A::B), ponteiros e arrays; e' o suficiente para decidir entre
// uma chamada generica e uma comparacao 'a < b'.
bool Parser::IsTemplateCallStart() const
{
    if (!Check(TokenType::Less))
    {
        return false;
    }

    std::size_t i = 1;
    // Um token '>>' fecha dois genericos aninhados: pendingGreater representa
    // o segundo '>' que fica disponivel no mesmo indice.
    int pendingGreater = 0;

    auto atGreater = [&]() -> bool
    {
        if (pendingGreater > 0)
        {
            return true;
        }
        const TokenType type = Peek(i).Type;
        return type == TokenType::Greater || type == TokenType::RightShift;
    };

    auto consumeGreater = [&]() -> bool
    {
        if (pendingGreater > 0)
        {
            pendingGreater = 0;
            ++i;
            return true;
        }

        const TokenType type = Peek(i).Type;
        if (type == TokenType::Greater)
        {
            ++i;
            return true;
        }
        if (type == TokenType::RightShift)
        {
            pendingGreater = 1;
            return true;
        }
        return false;
    };

    std::function<bool()> parseType = [&]() -> bool
    {
        if (pendingGreater > 0)
        {
            return false;
        }

        const TokenType base = Peek(i).Type;
        const bool typeStart =
            base == TokenType::Identifier ||
            base == TokenType::Atomic ||
            base == TokenType::Future ||
            base == TokenType::UIntType ||
            base == TokenType::IntType ||
            base == TokenType::BufType ||
            base == TokenType::FloatType ||
            base == TokenType::FixedType;

        if (!typeStart)
        {
            return false;
        }

        ++i;

        while (Peek(i).Type == TokenType::DoubleColon &&
               Peek(i + 1).Type == TokenType::Identifier)
        {
            i += 2;
        }

        if (Peek(i).Type == TokenType::Less)
        {
            ++i; // '<'
            if (atGreater())
            {
                return false;
            }

            while (true)
            {
                if (!parseType())
                {
                    return false;
                }

                if (pendingGreater == 0 && Peek(i).Type == TokenType::Comma)
                {
                    ++i;
                    continue;
                }
                break;
            }

            if (!atGreater() || !consumeGreater())
            {
                return false;
            }
        }

        while (true)
        {
            if (pendingGreater == 0 && Peek(i).Type == TokenType::Mul)
            {
                ++i;
                continue;
            }
            if (pendingGreater == 0 &&
                Peek(i).Type == TokenType::LeftBracket &&
                Peek(i + 1).Type == TokenType::Number &&
                Peek(i + 2).Type == TokenType::RightBracket)
            {
                i += 3;
                continue;
            }
            break;
        }

        return true;
    };

    if (atGreater())
    {
        return false;
    }

    while (true)
    {
        if (!parseType())
        {
            return false;
        }

        if (pendingGreater == 0 && Peek(i).Type == TokenType::EndOfFile)
        {
            return false;
        }

        if (pendingGreater == 0 && Peek(i).Type == TokenType::Comma)
        {
            ++i;
            continue;
        }
        break;
    }

    if (!atGreater() || !consumeGreater())
    {
        return false;
    }

    return pendingGreater == 0 && Peek(i).Type == TokenType::LeftParen;
}

bool Parser::IsAssignmentStart() const
{
    if (IsAssignToken(Peek(1).Type))
    {
        return true;
    }

    return Peek(1).Type == TokenType::DoubleColon &&
        Peek(2).Type == TokenType::Identifier &&
        IsAssignToken(Peek(3).Type);
}

void Parser::Parse()
{
    if (!m_Context.AST)
    {
        m_Context.AST = std::make_unique<Program>();
    }

    // Multi-arquivo: cada arquivo é parseado em sequência e seus nós são
    // anexados ao mesmo Program; escopos ([Main], [stl], ...) são preservados
    // entre arquivos para que reabrir uma seção continue a mesma.
    Program& program = *m_Context.AST;
    m_Program = &program;
    m_CurrentSection = nullptr;
    m_SectionNodes.clear();
    m_Scopes = m_Context.Scopes;
    m_Position = 0;
    m_FileRenames.clear();
    m_ModuleRenames.clear();
    m_BlockRenames.clear();

    while(!IsAtEnd())
    {
        // Ignora linhas vazias e terminadores ';' soltos.
        while (true)
        {
            SkipNewLines();
            if (!Match(TokenType::Semicolon)) break;
        }

        if(IsAtEnd())
            break;

        SkipNewLines(); // Pula newlines antes de verificar atributos ou declaracoes

        if(Check(TokenType::LeftBracket))
        {
            ParseGroupAttr();    
        }
        else if (!m_CurrentScope.Name.Text.empty() && IsFromDirectiveStart())
        {
            // 'from' dentro de uma secao: renomeacao com escopo de modulo.
            Advance(); // consome 'from'
            ParseFromDirective(RenameScope::Module);
        }
        else if (m_CurrentScope.Name.Text.empty() && IsFromDirectiveStart())
        {
            // 'from' antes de qualquer secao: renomeacao com escopo de ficheiro.
            Advance(); // consome 'from'
            ParseFromDirective(RenameScope::File);
        }
        else
        {
            if (m_CurrentScope.Name.Text.empty())
            {
                m_Context.Diagnostics.Add(
            	    DiagnosticLevel::Fatal,
                    Current().Location,
                    "The file must start with a section, e.g. [Main]."
                );
                return;    
            }

            // 'func' e 'var' foram removidos. Como agora sao identificadores
            // comuns, o diagnostico e emitido antes do despacho geral para nao
            // cair numa mensagem de expressao sem contexto.
            if (Current().Type == TokenType::Identifier &&
                (Current().Text == "func" || Current().Text == "var"))
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "'" + Current().Text + "' foi removido; use 'global' ou 'local'."
                );
                Advance();
                Synchronize();
                continue;
            }

            switch(Current().Type)
            {
                case TokenType::Global:
                case TokenType::Local:
                {
                    const bool isLocal = Current().Type == TokenType::Local;
                    const SourceLocation keywordLocation = Current().Location;
                    Advance();

                    if (Check(TokenType::Struct))
                    {
                        ParseStruct(*m_CurrentSection, !isLocal);
                    }
                    else if (Check(TokenType::LeftParen))
                    {
                        // Metodo Go-style fora da struct:
                        //   global (s : Point) add(i : i32) i32 { ... }
                        //   local  (s : Point*) helper() void { ... }
                        AttrList attrs = m_Pending.Build();
                        m_Pending.Clear();
                        if (auto method = ParseMethod())
                        {
                            auto fn = std::move(method->Function);
                            fn->IsExported = !isLocal;
                            fn->IsMethod = true;
                            fn->MethodShortName = fn->Name;
                            fn->ReceiverName = method->ReceiverName;
                            fn->ReceiverType = method->ReceiverType;
                            fn->IsPointerReceiver = method->IsPointerReceiver;
                            fn->Attrs.Merge(attrs);

                            std::string structKey = method->ReceiverType.Text;
                            if (structKey.find("::") == std::string::npos)
                            {
                                structKey = m_CurrentScope.Name.Text + "::" + structKey;
                            }
                            fn->ReceiverType.Text = structKey;
                            fn->Name.Text = structKey + "::" + fn->MethodShortName.Text;
                            m_CurrentSection->Children.push_back(std::move(fn));
                        }
                    }
                    else if (Check(TokenType::Identifier) &&
                             Peek(1).Type == TokenType::Colon)
                    {
                        ParseVariable(*m_CurrentSection, !isLocal);
                    }
                    else if (Check(TokenType::Identifier) &&
                             (Peek(1).Type == TokenType::LeftParen ||
                              Peek(1).Type == TokenType::Less))
                    {
                        ParseFunction(*m_CurrentSection, !isLocal);
                    }
                    else
                    {
                        m_Context.Diagnostics.Add(
                            DiagnosticLevel::Error,
                            keywordLocation,
                            std::string("Expected function, variable or struct declaration after '") +
                            (isLocal ? "local" : "global") + "'."
                        );
                        Synchronize();
                    }
                    break;
                }
                case TokenType::Exir:
                    ParseIR(*m_CurrentSection);
                    break;
                case TokenType::Using:
                    ParseUsing(*m_CurrentSection);
                    break;
                case TokenType::Import:
                    ParseImport();
                    break;
                case TokenType::Friend:
                    ParseFriend();
                    break;
                case TokenType::CImport:
                    ParseCImport();
                    break;
                case TokenType::Enum:
                    ParseEnum(*m_CurrentSection);
                    break;
                case TokenType::Struct:
                    ParseStruct(*m_CurrentSection);
                    break;
                case TokenType::Identifier:
                {
                    if (Peek(1).Type == TokenType::Colon)
                    {
                        m_Context.Diagnostics.Add(
                            DiagnosticLevel::Error,
                            Current().Location,
                            "Variables must be declared with 'global' or 'local': '" +
                            Current().Text + " : <type>'."
                        );
                        ParseVariable(*m_CurrentSection, true);
                        break;
                    }
                    [[fallthrough]];
                }
                default:
                    ParseExpression(*m_CurrentSection);
                    EndStatement();
                    break;
            }
        }
    }

    m_Context.Scopes = m_Scopes;
}

NodePtr Parser::ParseStandaloneExpression(
    std::string_view text,
    Diagnostics& diagnostics,
    std::string_view scopePrefix
)
{
    FrontendContext ctx;
    SourceFile source("<comptime>", std::string(text));

    Lexer lexer(ctx, source);
    lexer.Tokenize();
    if (ctx.Diagnostics.HasErrors())
    {
        diagnostics.Append(ctx.Diagnostics);
        return nullptr;
    }

    Parser parser(ctx);
    parser.m_Position = 0;
    std::unique_ptr<SectionNode> dummySection;
    if (!scopePrefix.empty())
    {
        Token secTok;
        secTok.Text = std::string(scopePrefix);
        dummySection = std::make_unique<SectionNode>(secTok, SourceLocation{});
        parser.m_CurrentSection = dummySection.get();
        parser.m_CurrentScope = Scope{secTok, AttrList{}};
    }
    parser.SkipNewLines();
    NodePtr expr = parser.ParseExpression();
    if (ctx.Diagnostics.HasErrors())
    {
        diagnostics.Append(ctx.Diagnostics);
    }
    return expr;
}

void Parser::ParseGroupAttr()
{
    // Se nao estivermos em '[', nao ha o que fazer.
    if (!Check(TokenType::LeftBracket))
    {
        Advance();
        Synchronize();
        return;
    }

    // Se o proximo token tambem for '[', temos '[[...]]' (grupo de atributos)
    // ou '[[attr] Nome]' (atributos inline em secao). Delegar ao AttrParser.
    if (Peek(1).Type == TokenType::LeftBracket)
    {
        AttrParser attrParser(m_Context.Tokens, m_Position, m_Context.Diagnostics);

        if (!attrParser.IsGroupAttrStart())
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected '[[' for attribute set"
            );
            return;
        }

        auto result = attrParser.ParseGroup();

        // Atualizar a posicao do Parser para onde o AttrParser parou.
        m_Position = attrParser.GetPosition();

        // Se houver um nome de escopo inline (forma [[a] Nome]), abrir o escopo.
        if (result.InlineScopeName.has_value())
        {
            OpenGlobalScope(*result.InlineScopeName, result.Attrs.Build());
            return;
        }

        // Caso contrario, acumular os atributos no m_Pending para a proxima declaracao.
        m_Pending.Merge(result.Attrs.Build());
        return;
    }

    // Caso contrario: secao simples '[Nome]'.
    // Consome o '['
    Advance();

    AttrList scopeAttrs = m_Pending.Build();
    m_Pending.Clear();

    if (Check(TokenType::Identifier))
    {
        OpenGlobalScope(Current(), scopeAttrs);
        Advance();
    }
    else
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected scope identifier inside '[' ']'"
        );
    }

    if (!Consume(
        TokenType::RightBracket,
        "Expected ']' in Scope declaration"
    ))
    {
        Advance();
        Synchronize();
    }
}

void Parser::ParseDependencies(
    Node& /*section*/
)
{

    auto dependency = Consume(
        TokenType::Identifier,
        "Expected dependency name."
    );


    if(!dependency)
    {
        Synchronize();
        return;
    }

/*
    section.Dependencies.push_back(
        dependency->get()
    );


    while(Match(TokenType::Comma))
    {

        dependency = Consume(
            TokenType::Identifier,
            "Expected dependency name."
        );


        if(!dependency)
        {
            Synchronize();
            return;
        }


        section.Dependencies.push_back(
            dependency->get()
        );
    }
*/
}

void Parser::ParseVariable(
    Node& node,
    bool exported
)
{
    // O 'global'/'local' ja foi consumido pelo despacho de seccao. Em nivel de
    // seccao a regiao e sempre estatica; 'local' aqui significa apenas
    // visibilidade de modulo.
    auto variable = std::make_unique<DeclarationNode>(
        StorageClass::Global,
        Current().Location
    );
    variable->IsExported = exported;
    if (ParseDeclaration(*variable))
    {
        node.Children.push_back(std::move(variable));
    }
}

void Parser::ParseLocal(
    Node& node
)
{
    Consume(TokenType::Local, "Expected 'local'.");

    auto local = std::make_unique<DeclarationNode>(
        StorageClass::Local,
        Current().Location
    );
    local->IsExported = false;
    if (ParseDeclaration(*local))
    {
        node.Children.push_back(std::move(local));
    }
}

// Nome ':' Tipo ['=' literal]. Gramatica partilhada por 'var' (nivel de seccao,
// regiao estatica) e 'local' (corpo de funcao, slot da frame); o que muda e o
// no criado por cada chamada, nao a leitura. Devolve false quando o cabeca nao
// se completou, para a chamada nao registar uma declaracao inacabada.
bool Parser::ParseDeclaration(
    DeclarationNode& declaration
)
{
    auto name = Consume(
        TokenType::Identifier,
        "Expected variable name."
    );


    Consume(
        TokenType::Colon,
        "Expected ':'."
    );


    auto type = ParseTypeToken(
        "Expected type."
    );


    if(!name || !type)
    {
        Synchronize();
        return false;
    }

    std::string scopedName;
    if (declaration.Storage == StorageClass::Local)
    {
        // Se o nome ja existe num escopo visível, faz shadowing: gera um nome
        // unico com #N para evitar colisao. Caso contrario mantem o nome
        // simples (sem #N), preservando as mensagens de diagnostico atuais.
        std::string localName = name->get().Text;
        if (LocalNameExists(localName) || m_FunctionLocalNames.contains(localName))
        {
            scopedName = MangleLocalName(localName);
        }
        else
        {
            scopedName = m_CurrentScope.Name.Text + "::" + localName;
        }
        m_FunctionLocalNames.insert(localName);
        // Registra no escopo lexical mais interno para resolucao de referencias.
        if (!m_LocalScopeStack.empty())
        {
            m_LocalScopeStack.back()[localName] = scopedName;
        }
    }
    else
    {
        scopedName = m_CurrentScope.Name.Text + "::" + name->get().Text;
    }

    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = scopedName,
        .Location = name->get().Location
    };

    StampAttrs(declaration);
    declaration.Name = scopedToken;

    declaration.Type = *type;

    // Inicializador de declaracao: um literal de string ou numero. Com
    // [[const]] o valor vive em .rdata; sem ele a variavel e mutavel e nasce
    // inicializada em .data. Nos locais o inicializador e um store em runtime.
    if (Match(TokenType::Assign))
    {
        const bool signedLiteral =
            Check(TokenType::Minus) && Peek(1).Type == TokenType::Number;

        if (declaration.Storage == StorageClass::Local)
        {
            // Um 'local' e um slot escrito em runtime, por isso o seu
            // inicializador pode ser qualquer expressao. Este ramo tem de vir
            // ANTES do literal fechado: uma expressao que comeca por um
            // numero ('6 & 3') tambem e um literal aos olhos de IsLiteral(),
            // e ParseLiteral deixaria o resto da expressao para tras.
            auto expression = ParseExpression(0);
            if (expression)
            {
                declaration.Children.push_back(std::move(expression));
            }
        }
        else if (IsLiteral() || signedLiteral)
        {
            ParseLiteral(declaration);
        }
        else
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Initializer of '" + name->get().Text +
                "' must be a literal number, string or character."
            );
            Synchronize();
        }
    }

    EndStatement();
    return true;
}

void Parser::ParseUsing(
    Node& node
)
{
    // using Nome = Tipo
    Consume(TokenType::Using, "Expected 'using'.");

    auto name = Consume(
        TokenType::Identifier,
        "Expected type alias name."
    );

    Consume(
        TokenType::Assign,
        "Expected '=' after type alias name."
    );

    auto type = ParseTypeToken(
        "Expected aliased type."
    );

    if (!name || !type)
    {
        Synchronize();
        return;
    }

    std::string scopedName = m_CurrentScope.Name.Text + "::" + name->get().Text;

    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = scopedName,
        .Location = name->get().Location
    };

    auto usingNode = std::make_unique<UsingNode>(
        *type,
        scopedToken.Location
    );

    // So os atributos explicitamente pendentes definem a restricao; os do
    // escopo (ex: [[nowarn]]) nao devem mudar o tipo de todos os usings.
    AttrListBuilder usingAttrs;
    usingAttrs.Merge(usingNode->Attrs);
    usingAttrs.Merge(m_Pending.Build());
    m_Pending = AttrListBuilder{};
    usingNode->Attrs = usingAttrs.Build();

    usingNode->Name = scopedToken;

    node.Children.push_back(std::move(usingNode));

    EndStatement();
}

void Parser::ParseImport()
{
    const Token keyword = Current();
    Consume(TokenType::Import, "Expected 'import'.");

    if (!m_CurrentSection)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            keyword.Location,
            "'import' must appear inside a module section, e.g. [Main]."
        );
        Synchronize();
        return;
    }

    SkipNewLines();
    auto name = Consume(TokenType::Identifier, "Expected module name after 'import'.");
    if (!name)
    {
        Synchronize();
        return;
    }

    // Importar o mesmo módulo duas vezes é válido e não duplica a aresta; o
    // registo é deduplicado mais tarde, no grafo de módulos.
    m_CurrentSection->Imports.push_back(name->get());
    EndStatement();
}

void Parser::ParseFriend()
{
    const Token keyword = Current();
    Consume(TokenType::Friend, "Expected 'friend'.");

    if (!m_CurrentSection)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            keyword.Location,
            "'friend' must appear inside a module section, e.g. [Main]."
        );
        Synchronize();
        return;
    }

    SkipNewLines();
    auto name = Consume(TokenType::Identifier, "Expected module name after 'friend'.");
    if (!name)
    {
        Synchronize();
        return;
    }

    m_CurrentSection->Friends.push_back(name->get());
    EndStatement();
}

void Parser::ParseEnum(
    Node& node
)
{
    // enum Nome : Tipo {
    //   Elemento = Valor,
    //   Outro
    // }
    // O nome é opcional: sem ele os elementos ficam diretamente no escopo.
    // Entre elementos aceitam-se vírgula e/ou quebra de linha, ambas opcionais.
    const Token keyword = Current();

    Consume(TokenType::Enum, "Expected 'enum'.");

    SkipNewLines();

    const OptionalToken name = Match(TokenType::Identifier);

    Token type{TokenType::Identifier, "u32", {}};
    if (Match(TokenType::Colon))
    {
        SkipNewLines();
        type = ParseTypeToken(
            "Expected enum type."
        ).value_or(type);
    }

    if (!Consume(TokenType::LeftBrace, "Expected '{' after the enum header."))
    {
        Synchronize();
        return;
    }

    std::vector<EnumElement> elements;

    while (true)
    {
        SkipNewLines();

        if (IsAtEnd() || Check(TokenType::RightBrace))
        {
            break;
        }

        auto elemName = Consume(
            TokenType::Identifier,
            "Expected enum element name."
        );

        if (!elemName)
        {
            Synchronize();
            break;
        }

        EnumElement element;
        element.Name = *elemName;

        // Sem '= valor' o elemento fica dependente do auto-incremento.
        if (Match(TokenType::Assign))
        {
            SkipNewLines();
            element.Value = ParseExpression();
        }

        elements.emplace_back(std::move(element));

        SkipNewLines();
        while (Match(TokenType::Comma))
        {
            SkipNewLines();
        }
    }

    if (!Consume(TokenType::RightBrace, "Expected '}' after the enum elements."))
    {
        Synchronize();
        return;
    }

    // Chave do enum: 'escopo::nome' quando nomeado, só 'escopo' quando anónimo.
    // A semântica deriva cada elemento acrescentando '::elemento', o que dá
    // 'main::color::red' no primeiro caso e 'main::red' no segundo.
    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = m_CurrentScope.Name.Text,
        .Location = keyword.Location
    };

    if (name.has_value())
    {
        scopedToken.Text += "::";
        scopedToken.Text += name->get().Text;
        scopedToken.Location = name->get().Location;
    }

    auto enumNode = std::make_unique<EnumNode>(
        scopedToken.Location
    );
    enumNode->Name = scopedToken;
    enumNode->ElementType = type;
    enumNode->Elements = std::move(elements);
    enumNode->IsAnonymous = !name.has_value();

    StampAttrs(*enumNode);

    node.Children.push_back(std::move(enumNode));

    EndStatement();
}

void Parser::ParseStruct(
    Node& node,
    bool exported
)
{
    // [[packed]] struct Nome { x:u24, y:u8 }
    // Campos: 'nome : tipo', separados por vírgula e/ou quebra de linha. Cada
    // campo pode ter o seu proprio [[align(N)]]; os atributos da struct
    // (packed/align/unrestrict) sao capturados antes de ler os campos.
    const Token keyword = Current();

    AttrList structAttrs = m_Pending.Build();
    m_Pending.Clear();

    Consume(TokenType::Struct, "Expected 'struct'.");

    SkipNewLines();

    const OptionalToken name = Match(TokenType::Identifier);
    if (!name)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            keyword.Location,
            "Expected struct name after 'struct'."
        );
        Synchronize();
        return;
    }

    // Parametros de tipo generico: struct Nome<T, U> { ... }
    std::vector<Token> templateParams;
    if (Check(TokenType::Less))
    {
        Advance(); // Consome '<'
        while (!Check(TokenType::Greater) && !IsAtEnd())
        {
            SkipNewLines();
            if (!Check(TokenType::Identifier))
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected type parameter name in struct template."
                );
                Synchronize();
                return;
            }
            templateParams.push_back(Current());
            Advance();
            SkipNewLines();
            if (Check(TokenType::Comma))
            {
                AdvanceAndSNL();
                continue;
            }
            break;
        }
        if (!Consume(TokenType::Greater, "Expected '>' after struct template parameters."))
        {
            Synchronize();
            return;
        }
        SkipNewLines();
    }

    // Replacement (ideia 2): 'struct Derived replace Base { ... }' ou
    // 'struct Derived : Base { ... }' (forma antiga, mantida por compatibilidade).
    // A palavra 'replace' e um identificador contextual usado apenas apos o
    // nome da struct. Funcoes de replacement nunca sao inline; o layout concreto
    // e calculado pela semantica (hierarquia sem vtable, Zero Runtime Bloat).
    std::optional<Token> baseName;
    bool hasReplacement = false;
    if (Check(TokenType::Identifier) && Current().Text == "replace")
    {
        Advance(); // consome 'replace'
        hasReplacement = true;
    }
    else if (Check(TokenType::Colon))
    {
        Advance(); // consome ':' (forma antiga)
        hasReplacement = true;
    }

    if (hasReplacement)
    {
        SkipNewLines();
        // Aceita 'Base' ou 'Escopo::Base' (duas leituras de Identifier com '::')
        // Tipos primitivos (u8, i32, etc.) tambem sao aceitos como base.
        OptionalToken baseTok = Consume(TokenType::Identifier,
            "Expected base struct name after 'replace' or ':'.");
        if (!baseTok &&
            (Check(TokenType::UIntType) || Check(TokenType::IntType) ||
             Check(TokenType::BufType) || Check(TokenType::FloatType) ||
             Check(TokenType::FixedType)))
        {
            baseTok = Consume(Current().Type,
                "Expected base struct name after 'replace' or ':'.");
        }
        if (!baseTok)
        {
            Synchronize();
            return;
        }
        Token baseToken = baseTok->get();
        // Se vier '::Ident' e um qualificador de modulo ('Escopo::Nome'),
        // consume os dois ':' e o sufixo (mesmo mecanismo de ParseTypeToken).
        if (Check(TokenType::DoubleColon))
        {
            Advance(); // consume '::'
            const OptionalToken baseSuffix = Consume(TokenType::Identifier,
                "Expected struct name after '::'.");
            if (!baseSuffix)
            {
                Synchronize();
                return;
            }
            baseToken.Text = baseToken.Text + "::" + baseSuffix->get().Text;
        }
        baseName = baseToken;
        SkipNewLines();
    }

    if (!Consume(TokenType::LeftBrace, "Expected '{' after the struct name."))
    {
        Synchronize();
        return;
    }

    std::vector<StructFieldDecl> fields;
    std::vector<MethodDecl> methods;

    while (true)
    {
        SkipNewLines();

        if (IsAtEnd() || Check(TokenType::RightBrace))
        {
            break;
        }

        // Metodo Go-style: 'func (s: Struct) nome(params) ret { body }'
        // Dentro de uma struct, 'func' seguido de '(' e um metodo.
        if (Check(TokenType::Identifier) && Current().Text == "func" &&
            Peek(1).Type == TokenType::LeftParen)
        {
            auto method = ParseMethod();
            if (method)
            {
                methods.push_back(std::move(*method));
            }
            SkipNewLines();
            while (Match(TokenType::Comma))
            {
                SkipNewLines();
            }
            continue;
        }

        AttrList fieldAttrs;
        if (Check(TokenType::LeftBracket) && Peek(1).Type == TokenType::LeftBracket)
        {
            ParseGroupAttr();
            fieldAttrs = m_Pending.Build();
            m_Pending.Clear();
            SkipNewLines();
        }

        auto fieldName = Consume(TokenType::Identifier, "Expected field name.");
        if (!fieldName)
        {
            Synchronize();
            break;
        }

        if (!Consume(TokenType::Colon, "Expected ':' after field name."))
        {
            Synchronize();
            break;
        }

        auto fieldType = ParseTypeToken("Expected field type.");
        if (!fieldType)
        {
            Synchronize();
            break;
        }

        StructFieldDecl field;
        field.Name = *fieldName;
        field.Type = *fieldType;
        field.Attrs = std::move(fieldAttrs);
        fields.emplace_back(std::move(field));

        SkipNewLines();
        while (Match(TokenType::Comma))
        {
            SkipNewLines();
        }
    }

    if (!Consume(TokenType::RightBrace, "Expected '}' after the struct fields."))
    {
        Synchronize();
        return;
    }

    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = m_CurrentScope.Name.Text + "::" + name->get().Text,
        .Location = name->get().Location
    };

    auto structNode = std::make_unique<StructNode>(scopedToken.Location);
    structNode->Name = scopedToken;
    structNode->Fields = std::move(fields);
    structNode->TemplateParams = std::move(templateParams);
    structNode->Methods = std::move(methods);
    structNode->BaseName = baseName;
    structNode->IsExported = exported;
    // So os atributos explicitos definem o layout/restricao da struct, como no
    // 'using'; os do escopo nao devem alterar o tipo de todas as structs.
    AttrListBuilder structAttrsMerged;
    structAttrsMerged.Merge(structNode->Attrs);
    structAttrsMerged.Merge(structAttrs);
    structNode->Attrs = structAttrsMerged.Build();

    node.Children.push_back(std::move(structNode));

    EndStatement();
}

std::optional<MethodDecl> Parser::ParseMethod()
{
    // Quando chamado dentro de struct, 'func' ainda esta no cursor.
    // Quando chamado fora da struct ('global (s: T) nome(...)'), ja estamos em '('.
    const Token funcTok = Current();
    if (!Check(TokenType::LeftParen))
    {
        Advance(); // consome 'func'
    }

    // Espera: '(' receiver ')'
    if (!Consume(TokenType::LeftParen, "Expected '(' after 'func' in method."))
    {
        Synchronize();
        return std::nullopt;
    }

    SkipNewLines();

    // Receiver: 'nome : Tipo' ou 'nome : Tipo*'
    auto receiverName = Consume(TokenType::Identifier, "Expected receiver name.");
    if (!receiverName)
    {
        Synchronize();
        return std::nullopt;
    }

    SkipNewLines();

    if (!Consume(TokenType::Colon, "Expected ':' after receiver name."))
    {
        Synchronize();
        return std::nullopt;
    }

    SkipNewLines();

    auto receiverType = ParseTypeToken("Expected receiver type.");
    if (!receiverType)
    {
        Synchronize();
        return std::nullopt;
    }

    bool isPtr = false;
    if (receiverType->Text.ends_with('*'))
    {
        isPtr = true;
        receiverType->Text.pop_back();
        while (!receiverType->Text.empty() &&
               std::isspace(static_cast<unsigned char>(receiverType->Text.back())))
        {
            receiverType->Text.pop_back();
        }
    }

    SkipNewLines();

    if (!Consume(TokenType::RightParen, "Expected ')' after receiver."))
    {
        Synchronize();
        return std::nullopt;
    }

    // Nome do metodo (tambem aceita 'lock'/'unlock' como nomes contextuais para
    // permitir structs compatíveis com LockNode estrutural — Q20).
    if (!Check(TokenType::Identifier) && !Check(TokenType::Lock) && !Check(TokenType::Unlock))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected method name after receiver."
        );
        Synchronize();
        return std::nullopt;
    }
    Token methodName = Current();
    methodName.Type = TokenType::Identifier;
    Advance(); // Consome o nome do metodo

    auto funcNode = std::make_unique<FunctionNode>(
        methodName,
        methodName.Location
    );

    // Adiciona o receiver como primeiro parametro do metodo.
    // Usa o nome totalmente qualificado da struct para que a analise
    // semantica consiga resolver o tipo do receiver.
    Token receiverParamTypeTok = *receiverType;
    if (!receiverParamTypeTok.Text.empty() &&
        receiverParamTypeTok.Text.find("::") == std::string::npos)
    {
        receiverParamTypeTok.Text = m_CurrentScope.Name.Text + "::" +
            receiverParamTypeTok.Text;
    }
    if (isPtr)
        receiverParamTypeTok.Text += '*';
    funcNode->Parameters.emplace_back(
        receiverParamTypeTok,
        *receiverName,
        AttrList{}
    );

    // Parametros: ( tipo nome, tipo nome, ... )
    if (!Check(TokenType::LeftParen))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '(' after method name"
        );
        Advance();
        Synchronize();
        return std::nullopt;
    }
    AdvanceAndSNL(); // Consome "("

    while (!Check(TokenType::RightParen) && !IsAtEnd())
    {
        // Atributos do parametro
        AttrList paramAttrs;
        while (Check(TokenType::LeftBracket) && Peek(1).Type == TokenType::LeftBracket)
        {
            ParseGroupAttr();
            SkipNewLines();
            paramAttrs = m_Pending.Build();
            m_Pending.Clear();
        }

        if (!Check(TokenType::Identifier))
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected parameter name"
            );
            Advance();
            Synchronize();
            return std::nullopt;
        }
        Token paramName = Current();
        Advance();

        SkipNewLines();

        if (!Consume(TokenType::Colon, "Expected ':' after parameter name."))
        {
            Synchronize();
            return std::nullopt;
        }
        SkipNewLines();

        auto paramTypeOpt = ParseTypeToken("Expected parameter type");
        if (!paramTypeOpt.has_value())
        {
            Advance();
            Synchronize();
            return std::nullopt;
        }

        Token paramType = *paramTypeOpt;

        funcNode->Parameters.emplace_back(paramType, paramName, paramAttrs);

        if (Check(TokenType::Comma))
        {
            AdvanceAndSNL();
        }
        else if (!Check(TokenType::RightParen))
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected ',' or ')' in parameter list"
            );
            Advance();
            Synchronize();
            return std::nullopt;
        }
    }

    if (!Check(TokenType::RightParen))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected ')' after parameters"
        );
        return std::nullopt;
    }
    Advance(); // Consome ")"

    // Tipo de retorno
    auto returnTypeOpt = ParseTypeToken("Expected return type after '->'");
    if (!returnTypeOpt.has_value())
    {
        Advance();
        Synchronize();
        return std::nullopt;
    }
    funcNode->ReturnType = *returnTypeOpt;
    SkipNewLines();

    // Corpo: { ... }
    if (!Check(TokenType::LeftBrace))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '{' before method body"
        );
        Advance();
        Synchronize();
        return std::nullopt;
    }

    SkipNewLines();
    Advance(); // Consome "{"

    // Escopo lexical do corpo do metodo: o receiver e um local implicito.
    PushLocalScope();
    PushRenameScope();
    m_FunctionLocalNames.clear();

    // Registra o receiver como um local para que possa ser referenciado no corpo.
    std::string receiverScopedName = m_CurrentScope.Name.Text + "::" +
        receiverName->get().Text;
    m_FunctionLocalNames.insert(receiverName->get().Text);
    if (!m_LocalScopeStack.empty())
    {
        m_LocalScopeStack.back()[receiverName->get().Text] = receiverScopedName;
    }

    while (!Check(TokenType::RightBrace) && !IsAtEnd())
    {
        // Ignora linhas vazias e terminadores ';' soltos.
        while (true)
        {
            SkipNewLines();
            if (!Match(TokenType::Semicolon)) break;
        }

        if (Check(TokenType::RightBrace) || IsAtEnd())
        {
            break;
        }

        ParseStatement(*funcNode);
    }

    // Sai do escopo do metodo: locais deixam de ser visiveis.
    PopRenameScope();
    PopLocalScope();

    if (!Check(TokenType::RightBrace))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '}' after method body"
        );
        Advance();
        Synchronize();
        return std::nullopt;
    }
    Advance(); // Consome "}"

    MethodDecl method;
    method.ReceiverName = *receiverName;
    method.ReceiverType = *receiverType;
    method.IsPointerReceiver = isPtr;
    method.Function = std::move(funcNode);

    return method;
}

void Parser::ParseFunction(
    Node& node,
    bool exported
)
{
    // Espera: "[local|global] nomeFuncao ( params ) retType { body }". O
    // 'local'/'global' ja foi consumido pelo despacho de seccao, que deixou o
    // atributo de armazenamento em m_Pending.

    // Pega nome da função
    if (!Check(TokenType::Identifier))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected function name"
        );
        Synchronize();
        return;
    }
    Token funcName = Current();
    Advance(); // Consome "name"
    
    auto funcNode = std::make_unique<FunctionNode>(
        funcName,
        funcName.Location
    );
    funcNode->IsExported = exported;
    StampAttrs(*funcNode);
    
    // Parametros de tipo (template): global Nome<T, U>(...)
    if (Check(TokenType::Less))
    {
        Advance(); // Consome '<'

        while (!Check(TokenType::Greater) && !IsAtEnd())
        {
            if (!Check(TokenType::Identifier))
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected type parameter name in template."
                );
                Synchronize();
                return;
            }

            funcNode->TemplateParams.push_back(Current());
            Advance();

            SkipNewLines();
            if (Check(TokenType::Comma))
            {
                AdvanceAndSNL();
                continue;
            }
            break;
        }

        if (!Consume(TokenType::Greater, "Expected '>' after template parameters."))
        {
            Synchronize();
            return;
        }
    }
    
    // Parâmetros: ( tipo nome, tipo nome, ... )
    if (!Check(TokenType::LeftParen))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '(' after function name"
        );
        Advance();
        Synchronize();
        return;
    }
    AdvanceAndSNL(); // Consome "("
    
    // Parse parâmetros
    while (!Check(TokenType::RightParen) && !IsAtEnd())
    {
        // Atributos do parâmetro: func f([[restrict]] valor : Tipo)
        AttrList paramAttrs;
        while (Check(TokenType::LeftBracket) && Peek(1).Type == TokenType::LeftBracket)
        {
            ParseGroupAttr();
            SkipNewLines();
            paramAttrs = m_Pending.Build();
            m_Pending.Clear();
        }

        // Nome do parâmetro (primeiro; o tipo vem depois de ':')
        if (!Check(TokenType::Identifier))
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected parameter name"
            );
            Advance();
            Synchronize();
            return;
        }
        Token paramName = Current();
        Advance(); // Consome o nome do parâmetro
        SkipNewLines();

        // Separador entre nome e tipo.
        if (!Consume(TokenType::Colon, "Expected ':' after parameter name."))
        {
            Synchronize();
            return;
        }
        SkipNewLines();

        // Tipo do parâmetro
        auto paramTypeOpt = ParseTypeToken("Expected parameter type");
        if (!paramTypeOpt.has_value())
        {
            Advance();
            Synchronize();
            return;
        }

        Token paramType = *paramTypeOpt;

        // Adiciona ao vetor de parâmetros
        funcNode->Parameters.emplace_back(paramType, paramName, paramAttrs);
        
        // Verifica se há mais parâmetros
        if (Check(TokenType::Comma))
        {
            AdvanceAndSNL(); // Consome ","
        }
        else if (!Check(TokenType::RightParen))
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected ',' or ')' in parameter list"
            );
            Advance();
            Synchronize();
            return;
        }
    }

    if (!Check(TokenType::RightParen))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected ')' after parameters"
        );
        return;
    }
    Advance(); // Consome ")"

    std::string scopedName = m_CurrentScope.Name.Text + "::" + funcName.Text;
    CheckDeclarationNameConflict(funcName.Text, funcName.Location);
    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = scopedName,
        .Location = funcName.Location
    };

    // Pega tipo de retorno
    auto returnTypeOpt = ParseTypeToken("Expected return type after '->'");
    if (!returnTypeOpt.has_value())
    {
        Advance();
        Synchronize();
        return;
    }
    funcNode->ReturnType = *returnTypeOpt;
    SkipNewLines();

    funcNode->Name = scopedToken;

    const bool imported = funcNode->Attrs.Has(AttrId::DllImport);

    // Corpo: { ... }
    if (!Check(TokenType::LeftBrace))
    {
        // [[import]] declara uma função nativa: a implementação vem do
        // símbolo externo, portanto não tem corpo Emux.
        if (imported)
        {
            node.Children.push_back(std::move(funcNode));
            return;
        }

        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '{' before function body"
        );
        Advance();
        Synchronize();
        return;
    }

    if (imported)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            funcName.Location,
            "Imported function '" + funcName.Text + "' must not have a body."
        );
    }

    SkipNewLines();
    Advance(); // Consome "{"

    // Escopo lexical do corpo da funcao: locais declarados aqui sao visiveis
    // ate o fim do corpo, e blocos internos podem fazer shadowing.
    PushLocalScope();
    PushRenameScope();
    m_FunctionLocalNames.clear();

    // Parse statements do corpo
    while (!Check(TokenType::RightBrace) && !IsAtEnd())
    {
        // Ignora linhas vazias e terminadores ';' soltos.
        while (true)
        {
            SkipNewLines();
            if (!Match(TokenType::Semicolon)) break;
        }

        if (Check(TokenType::RightBrace) || IsAtEnd())
        {
            break;
        }

        ParseStatement(*funcNode);
    }

    // Sai do escopo da funcao: locais deixam de ser visiveis.
    PopRenameScope();
    PopLocalScope();
    
    if (!Check(TokenType::RightBrace))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '}' after function body"
        );
        Advance();
        Synchronize();
        return;
    }
    Advance(); // Consome "}"
    
    funcNode->Name = scopedToken;
    node.Children.push_back(
        std::move(funcNode)
    );
}

std::optional<BinaryOperation> Parser::TokenToBinaryOperation(TokenType type) const
{
    switch (type)
    {
        case TokenType::Plus:       return BinaryOperation::Add;
        case TokenType::Minus:      return BinaryOperation::Sub;
        case TokenType::Mul:        return BinaryOperation::Mul;
        case TokenType::Div:        return BinaryOperation::Div;
        case TokenType::Mod:        return BinaryOperation::Mod;
        case TokenType::And:        return BinaryOperation::And;
        case TokenType::Or:         return BinaryOperation::Or;
        case TokenType::Xor:        return BinaryOperation::Xor;
        case TokenType::LeftShift:  return BinaryOperation::Lshift;
        case TokenType::RightShift: return BinaryOperation::Rshift;
        case TokenType::Equal:        return BinaryOperation::Eq;
        case TokenType::NotEqual:     return BinaryOperation::Ne;
        case TokenType::Less:         return BinaryOperation::Lt;
        case TokenType::Greater:      return BinaryOperation::Gt;
        case TokenType::LessEqual:    return BinaryOperation::Le;
        case TokenType::GreaterEqual: return BinaryOperation::Ge;
        case TokenType::LogicalAnd:   return BinaryOperation::LogicalAnd;
        case TokenType::LogicalOr:    return BinaryOperation::LogicalOr;
        default:                    return std::nullopt;
    }
}

bool Parser::IsBinary(const Token& token) const
{
    return TokenToBinaryOperation(token.Type).has_value();
}

// Analisa operandos primários: Literais, Variáveis, Chamadas de Função e Parênteses ()
std::unique_ptr<Node> Parser::ParsePrimary()
{
    SkipNewLines();

    // 0. Operadores Unários: Neg (-) e Not (~ / !)
    if (Check(TokenType::Minus))
    {
        SourceLocation loc = Current().Location;
        Advance();
        auto operand = ParsePrimary();
        if (!operand)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                loc,
                "Expected expression after '-' unary operator."
            );
            return nullptr;
        }
        return std::make_unique<UnaryNode>(UnaryOperation::Neg, std::move(operand), loc);
    }

    if (Check(TokenType::Not))
    {
        SourceLocation loc = Current().Location;
        Advance();
        auto operand = ParsePrimary();
        if (!operand)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                loc,
                "Expected expression after '~' unary operator."
            );
            return nullptr;
        }
        return std::make_unique<UnaryNode>(UnaryOperation::Not, std::move(operand), loc);
    }

    if (Check(TokenType::LogicalNot))
    {
        SourceLocation loc = Current().Location;
        Advance();
        auto operand = ParsePrimary();
        if (!operand)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                loc,
                "Expected expression after '!' unary operator."
            );
            return nullptr;
        }
        return std::make_unique<UnaryNode>(UnaryOperation::LogicalNot, std::move(operand), loc);
    }

    if (Check(TokenType::And))
    {
        SourceLocation loc = Current().Location;
        Advance();
        auto operand = ParsePrimary();
        if (!operand)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                loc,
                "Expected variable after '&' address-of operator."
            );
            return nullptr;
        }
        return std::make_unique<UnaryNode>(UnaryOperation::AddressOf, std::move(operand), loc);
    }

    if (Check(TokenType::Mul))
    {
        SourceLocation loc = Current().Location;
        Advance();
        auto operand = ParsePrimary();
        if (!operand)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                loc,
                "Expected pointer expression after '*' dereference operator."
            );
            return nullptr;
        }
        return std::make_unique<UnaryNode>(UnaryOperation::Deref, std::move(operand), loc);
    }

    // 1. Suporte a Parênteses
    if (Match(TokenType::LeftParen))
    {
        ++m_ParenDepth;
        auto expr = ParseExpression(0);
        --m_ParenDepth;
        if (!Consume(TokenType::RightParen, "Expected ')' after expression."))
        {
            Synchronize();
            return nullptr;
        }
        return ParsePostfix(std::move(expr));
    }

    // 1b. Literal agregado anonimo '{ a, b, ... }' para inicializar/atribuir
    // structs. So aparece em contexto de expressao; um '{' no inicio de um
    // statement abre um bloco (tratado antes de chegar aqui).
    if (Check(TokenType::LeftBrace))
    {
        SourceLocation loc = Current().Location;
        Advance(); // Consome '{'

        auto aggregate = std::make_unique<AggregateNode>(loc);

        SkipNewLines();
        while (!Check(TokenType::RightBrace) && !IsAtEnd())
        {
            auto element = ParseExpression(0);
            if (!element)
            {
                Synchronize();
                return nullptr;
            }
            aggregate->Children.push_back(std::move(element));

            SkipNewLines();
            if (!Match(TokenType::Comma))
            {
                break;
            }
            SkipNewLines();
        }

        if (!Consume(TokenType::RightBrace, "Expected '}' after aggregate elements."))
        {
            Synchronize();
            return nullptr;
        }

        return aggregate;
    }

    // 2. Literais
    if (IsLiteral())
    {
        // Cria nó temporário para capturar o Literal do ParseLiteral existente
        auto tempContainer = std::make_unique<Node>(NodeType::Program, Token{}, Current().Location);
        ParseLiteral(*tempContainer);
        if (!tempContainer->Children.empty())
        {
            auto node = std::move(tempContainer->Children.back());
            tempContainer->Children.pop_back();
            return node;
        }
    }

    // 3. Casts explícitos: static_cast<T>(expr) e reinterpret_cast<T>(expr).
    if ((Check(TokenType::StaticCast) || Check(TokenType::ReinterpretCast)) &&
        Peek(1).Type == TokenType::Less)
    {
        return ParseCast();
    }

    // 3b. bytesof(Type) / bytesof(expr) e bitsof(Type) / bitsof(expr)
    if (Check(TokenType::Sizeof) || Check(TokenType::Bitsof))
    {
        return ParseSize();
    }

    // 3c. thread f(args): spawn de thread em contexto de expressao, retorna future<T>.
    // A chamada e lida sem consumir operadores binarios nem postfixos; esses
    // aplicam-se ao no ThreadSpawn resultante: (thread f(args)).join().
    if (Check(TokenType::Thread))
    {
        const SourceLocation loc = Current().Location;
        Advance(); // consome 'thread'

        auto tempContainer = std::make_unique<Node>(NodeType::Program, Token{}, Current().Location);
        if (IsCallStart())
        {
            ParseFunctionCall(*tempContainer);
        }
        else
        {
            ParseVariableCall(*tempContainer);
        }

        if (tempContainer->Children.empty())
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected function call after 'thread'."
            );
            return nullptr;
        }
        auto calleeExpr = std::move(tempContainer->Children.back());
        tempContainer->Children.pop_back();

        // Se o callee for uma VariavelCall (ex.: 'table' de 'table[0](args)'),
        // executa ParsePostfix para tratar sufixos [indice] e (args),
        // produzindo um FunctionCallNode (chamada indireta).
        if (calleeExpr &&
            calleeExpr->GetType() == NodeType::VariableCall)
        {
            calleeExpr = ParsePostfix(std::move(calleeExpr));
        }

        if (calleeExpr &&
            calleeExpr->GetType() == NodeType::VariableCall &&
            Check(TokenType::Less) &&
            IsTemplateCallStart())
        {
            calleeExpr = ParseTemplateCall(std::move(calleeExpr));
        }

        if (!calleeExpr || calleeExpr->GetType() != NodeType::FunctionCall)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected function call after 'thread'."
            );
            return nullptr;
        }

        auto concurrencyNode = std::make_unique<ConcurrencyNode>(ConcurrencyKind::ThreadSpawn, loc);
        concurrencyNode->Children.push_back(std::move(calleeExpr));
        return ParsePostfix(std::move(concurrencyNode));
    }

    // 3.9. Acesso implicito ao guard de um lock estrutural: lock s { .write(...) }
    if (m_LockDepth > 0 && Check(TokenType::Dot) &&
        (Peek(1).Type == TokenType::Identifier ||
         Peek(1).Type == TokenType::Lock ||
         Peek(1).Type == TokenType::Unlock))
    {
        const SourceLocation dotLoc = Current().Location;
        Advance(); // consome '.'
        Token fieldTok = Current();
        fieldTok.Type = TokenType::Identifier;
        Advance(); // consome identificador
        Token targetTok{ TokenType::Identifier, "__emux_lock_target", dotLoc };
        auto base = std::make_unique<VariableCallNode>(targetTok, dotLoc);
        auto member = std::make_unique<MemberAccessNode>(std::move(base), fieldTok, dotLoc);
        return ParsePostfix(std::move(member));
    }

    // 4. Identificadores (Variáveis e Chamadas de Função)
    if (Check(TokenType::Identifier))
    {
        auto tempContainer = std::make_unique<Node>(NodeType::Program, Token{}, Current().Location);
        
        if (IsCallStart())
        {
            ParseFunctionCall(*tempContainer);
        }
        else
        {
            ParseVariableCall(*tempContainer);
        }

        if (!tempContainer->Children.empty())
        {
            auto node = std::move(tempContainer->Children.back());
            tempContainer->Children.pop_back();
            return ParsePostfix(std::move(node));
        }
    }

    m_Context.Diagnostics.Add(
        DiagnosticLevel::Error,
        Current().Location,
        "Expected expression."
    );
    Advance();
    Synchronize();
    return nullptr;
}

std::unique_ptr<Node> Parser::ParsePostfix(std::unique_ptr<Node> base)
{
    // Chamada de template: Nome<Tipo>(args). O '<' após um nome e' reconhecido
    // aqui para nao conflitar com o operador menor '<' em expressoes.
    if (base &&
        (base->GetType() == NodeType::VariableCall ||
         base->GetType() == NodeType::FunctionCall) &&
        Check(TokenType::Less) &&
        IsTemplateCallStart())
    {
        // Substitui o nome base pela chamada concreta e continua os sufixos
        // normais (indice, acesso a campo) depois do ')'.
        base = ParseTemplateCall(std::move(base));
    }

    while (base && (Check(TokenType::LeftBracket) || Check(TokenType::Dot) || Check(TokenType::LeftParen)))
    {
        SourceLocation location = Current().Location;

        // Chamada de metodo: base.metodo(args).
        // Só é método quando o base é um MemberAccess (receiver.metodo).
        // Caso contrário (ex.: table[0](args) ou f(args) com fp), segue como
        // chamada normal/indireta.
        if (Check(TokenType::LeftParen))
        {
            if (base->GetType() == NodeType::MemberAccess)
            {
                auto& member = static_cast<MemberAccessNode&>(*base);
                const std::string methodName = member.FieldName.Text;

                auto methodCall = std::make_unique<FunctionCallNode>(
                    Token{ TokenType::Identifier, methodName, location },
                    location
                );
                methodCall->IsMethodCall = true;
                methodCall->CalleeBase = std::move(base);

                Advance(); // Consome "("

                ++m_ParenDepth;
                SkipNewLines();
                while (Current().Type != TokenType::RightParen && 
                       Current().Type != TokenType::EndOfFile)
                {
                    ParseExpression(*methodCall);

                    if (Check(TokenType::Comma))
                    {
                        AdvanceAndSNL();
                        continue;
                    }

                    if (!Check(TokenType::RightParen))
                    {
                        m_Context.Diagnostics.Add(
                            DiagnosticLevel::Error,
                            Current().Location,
                            "Expected ',' or ')' after argument in method call."
                        );
                        break;
                    }
                }
                --m_ParenDepth;

                if (!Consume(TokenType::RightParen, "Expected ')' after method arguments."))
                {
                    Advance();
                    Synchronize();
                    return methodCall;
                }

                base = std::move(methodCall);
                continue;
            }

            // Chamada indireta: callee é uma expressão (ex.: table[0](args)
            // ou f(args) com fp). O base fica como CalleeBase e o nome fica
            // vazio; a semantica resolve o tipo do callee.
            auto indirectCall = std::make_unique<FunctionCallNode>(
                Token{ TokenType::Identifier, "", location },
                location
            );
            indirectCall->IsIndirectCall = true;
            indirectCall->CalleeBase = std::move(base);

            Advance(); // Consome "("

            ++m_ParenDepth;
            SkipNewLines();
            while (Current().Type != TokenType::RightParen &&
                   Current().Type != TokenType::EndOfFile)
            {
                ParseExpression(*indirectCall);

                if (Check(TokenType::Comma))
                {
                    AdvanceAndSNL();
                    continue;
                }

                if (!Check(TokenType::RightParen))
                {
                    m_Context.Diagnostics.Add(
                        DiagnosticLevel::Error,
                        Current().Location,
                        "Expected ',' or ')' after argument in indirect call."
                    );
                    break;
                }
            }
            --m_ParenDepth;

            if (!Consume(TokenType::RightParen, "Expected ')' after indirect call arguments."))
            {
                Advance();
                Synchronize();
                return indirectCall;
            }

            base = std::move(indirectCall);
            continue;
        }

        // Acesso a campo/metodo: base.campo (encadeavel: s.inner.x).
        // Aceita tambem 'lock' e 'unlock' como nomes contextuais (Q20).
        if (Check(TokenType::Dot))
        {
            Advance(); // Consome '.'

            Token fieldTok;
            if (Check(TokenType::Identifier) || Check(TokenType::Lock) || Check(TokenType::Unlock))
            {
                fieldTok = Current();
                fieldTok.Type = TokenType::Identifier;
                Advance();
            }
            else
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected field name after '.'."
                );
                Synchronize();
                break;
            }

            base = std::make_unique<MemberAccessNode>(
                std::move(base),
                fieldTok,
                location
            );
            continue;
        }

        Advance(); // Consome '['

        auto index = ParseExpression(0);
        if (!index)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                location,
                "Expected index expression after '['."
            );
            Synchronize();
            break;
        }

        // Largura explicita: b[indice...tipo] indexa o buffer por bits.
        std::optional<Token> bitType;
        if (Check(TokenType::Ellipsis))
        {
            Advance(); // Consome '...'

            auto parsedType = ParseTypeToken(
                "Expected bit width type after '...' in index."
            );
            if (!parsedType.has_value())
            {
                Synchronize();
                break;
            }
            bitType = *parsedType;
        }

        if (!Consume(TokenType::RightBracket, "Expected ']' after index expression."))
        {
            Synchronize();
            break;
        }

        auto indexNode = std::make_unique<IndexNode>(
            std::move(base),
            std::move(index),
            location
        );
        indexNode->BitType = bitType;
        base = std::move(indexNode);
    }

    // Incremento é uma forma de atribuição; dentro de uma expressão de valor
    // não há representação para o resultado antigo.
    if (base && (Check(TokenType::PlusPlus) || Check(TokenType::MinusMinus)))
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "'" + Current().Text +
            "' must be used as a statement; write 'x++' on its own line."
        );
        Advance();
    }

    return base;
}

// Chamada de template: Nome<Tipo1, Tipo2>(args). Os tipos ficam em
// TemplateArgs; a analise semantica resolve-os, instancia a funcao generica e
// substitui o nome da chamada pelo nome mangled concreto.
std::unique_ptr<Node> Parser::ParseTemplateCall(std::unique_ptr<Node> base)
{
    const SourceLocation location = base->GetLocation();

    // Consome '<'
    Advance();

    // Recolhe os tipos de template como tipos completos (i32, T*, A::B[4]).
    std::vector<Token> typeArgs;
    while (!CheckTypeArgumentEnd() && !IsAtEnd())
    {
        auto typeArg = ParseTypeToken("Expected type argument in template call.");
        if (!typeArg.has_value())
        {
            Synchronize();
            return nullptr;
        }

        typeArgs.push_back(*typeArg);

        SkipNewLines();
        if (Check(TokenType::Comma))
        {
            AdvanceAndSNL();
            continue;
        }
        break;
    }

    if (!ConsumeTypeArgumentEnd("Expected '>' after template type arguments."))
    {
        Synchronize();
        return nullptr;
    }

    if (!Consume(TokenType::LeftParen, "Expected '(' after template call type arguments."))
    {
        Synchronize();
        return nullptr;
    }

    ++m_ParenDepth;
    auto callNode = std::make_unique<FunctionCallNode>(
        Token{ TokenType::Identifier, base->Name.Text, location },
        location
    );
    callNode->TemplateArgs = std::move(typeArgs);

    while (Current().Type != TokenType::RightParen && !IsAtEnd())
    {
        auto arg = ParseExpression(0);
        if (!arg)
        {
            --m_ParenDepth;
            Synchronize();
            return nullptr;
        }
        if (Check(TokenType::Ellipsis))
        {
            Advance();
            callNode->ExpandedArgIndices.push_back(callNode->Children.size());
        }
        callNode->Children.push_back(std::move(arg));

        SkipNewLines();
        if (Check(TokenType::Comma))
        {
            AdvanceAndSNL();
            continue;
        }
        break;
    }

    --m_ParenDepth;

    if (!Consume(TokenType::RightParen, "Expected ')' after template call arguments."))
    {
        Synchronize();
        return nullptr;
    }

    // Os tipos ficam no no; o semantico resolve-os e reescreve Name para o
    // nome mangled concreto durante a instanciacao.
    return callNode;
}

// Reconhece 'nome[idx] =' (incluindo 'escopo::nome[idx] =') sem consumir.
bool Parser::IsIndexAssignment() const
{
    if (!Check(TokenType::Identifier))
    {
        return false;
    }

    std::size_t i = 1;

    // Salta qualificadores de escopo: '::' Identifier.
    while (Peek(i).Type == TokenType::DoubleColon &&
           Peek(i + 1).Type == TokenType::Identifier)
    {
        i += 2;
    }

    if (Peek(i).Type != TokenType::LeftBracket)
    {
        return false;
    }

    int depth = 0;
    for (;; ++i)
    {
        const TokenType type = Peek(i).Type;

        if (type == TokenType::EndOfFile || type == TokenType::NewLine)
        {
            return false;
        }

        if (type == TokenType::LeftBracket)
        {
            ++depth;
        }
        else if (type == TokenType::RightBracket)
        {
            --depth;
            if (depth == 0)
            {
                return IsAssignToken(Peek(i + 1).Type);
            }
        }
    }
}

void Parser::ParseIndexAssignment(Node& node)
{
    if (!IsIndexAssignment())
    {
        return;
    }

    SourceLocation location = Current().Location;
    auto name = HelperScopedName();

    if (!name.has_value())
    {
        return;
    }

    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = *name,
        .Location = location
    };

    auto base = std::make_unique<VariableCallNode>(scopedToken, location);

    if (!Consume(TokenType::LeftBracket, "Expected '[' in index assignment."))
    {
        Synchronize();
        return;
    }

    auto index = ParseExpression(0);
    if (!index)
    {
        Synchronize();
        return;
    }

    // Largura explicita: b[indice...tipo] indexa o buffer por bits.
    std::optional<Token> bitType;
    if (Check(TokenType::Ellipsis))
    {
        Advance(); // Consome '...'

        auto parsedType = ParseTypeToken(
            "Expected bit width type after '...' in index."
        );
        if (!parsedType.has_value())
        {
            Synchronize();
            return;
        }
        bitType = *parsedType;
    }

    if (!Consume(TokenType::RightBracket, "Expected ']' after index expression."))
    {
        Synchronize();
        return;
    }

    auto indexNode = std::make_unique<IndexNode>(
        std::move(base),
        std::move(index),
        location
    );
    indexNode->BitType = bitType;

    auto assignNode = std::make_unique<AssignmentNode>(scopedToken, location);
    assignNode->Target = std::move(indexNode);

    const TokenType assignType = Current().Type;
    assignNode->CompoundOp = CompoundOperation(assignType);
    StampAttrs(*assignNode);

    if (!Consume(assignType, "Expected an assignment operator after index target."))
    {
        Advance();
        Synchronize();
        return;
    }

    ParseExpression(*assignNode);

    node.Children.push_back(std::move(assignNode));
}

// Algoritmo de Pratt Parsing para resolver Precedência e Associatividade
std::unique_ptr<Node> Parser::ParseExpression(int precedence)
{
    SkipNewLines();

    auto left = ParsePrimary();
    if (!left) return nullptr;

    while (true)
    {
        // Fora de parênteses a expressão termina na nova linha: sem isto uma
        // linha iniciada por '*' (deref) seria lida como multiplicação.
        if (m_ParenDepth > 0)
        {
            SkipNewLines();
        }

        auto opOpt = TokenToBinaryOperation(Current().Type);
        if (!opOpt.has_value())
        {
            break;
        }

        BinaryOperation op = *opOpt;
        int opPrecedence = GetOperationPrecedence(op);

        // Se a precedência do próximo operador for menor ou igual à atual, interrompe o loop
        if (opPrecedence <= precedence)
        {
            break;
        }

        Token opToken = Current();
        Advance(); // Consome o operador

        // Recursão com a precedência atual para respeitar a associação à esquerda
        auto right = ParseExpression(opPrecedence);
        if (!right)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected right operand."
            );
            break;
        }

        // Reconstrói a árvore mantendo o nó binário no topo com a precedência correta
        left = std::make_unique<BinaryNode>(
            op,
            std::move(left),
            std::move(right),
            opToken.Location
        );
    }

    // Operador ternario: cond ? trueVal : falseVal
    // Tem precedencia menor que todos os operadores binarios e e associativo
    // à direita. So e consumido no nivel mais baixo: dentro do operando direito
    // de um binario (precedence > 0), 'a < b ? c : d' tem de construir o
    // ternario com 'a < b' como condicao, nao 'a < (b ? c : d)'.
    if (precedence == 0 && Check(TokenType::Question))
    {
        Advance(); // Consome '?'

        auto trueValue = ParseExpression(0);
        if (!trueValue)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected expression after '?' in ternary operator."
            );
            return left;
        }

        if (!Consume(TokenType::Colon, "Expected ':' in ternary operator"))
        {
            return left;
        }

        auto falseValue = ParseExpression(0);
        if (!falseValue)
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected expression after ':' in ternary operator."
            );
            return left;
        }

        left = std::make_unique<TernaryNode>(
            std::move(left),
            std::move(trueValue),
            std::move(falseValue),
            Current().Location
        );
    }

    return left;
}

// Adaptação da interface antiga ParseExpression(Node& node) para o novo retorno
void Parser::ParseExpression(Node& node)
{
    SkipNewLines();

    // Atribuição não é um "valor" combinável com operadores — precisa ser
    // reconhecida aqui, antes de entrar no núcleo de precedência, senão
    // ParsePrimary nunca a vê (Assign não é literal, '(' nem Identifier
    // seguido de '(' — cai no branch de VariableCall e o '=' fica sem consumir).
    // Escrita por índice (base[i] = valor) tem de ser reconhecida antes da
    // atribuição simples, porque o nome é seguido de '[' e não de '='.
    if (Check(TokenType::Identifier) && IsIncrementStart())
    {
        ParseIncrement(node);
        return;
    }

    if (Check(TokenType::Identifier) && IsIndexAssignment())
    {
        ParseIndexAssignment(node);
        return;
    }

    if (Check(TokenType::Identifier) && IsAssignmentStart())
    {
        ParseAssignment(node);
        return;
    }

    if (Check(TokenType::Mul) && IsDerefAssignment())
    {
        ParseDerefAssignment(node);
        return;
    }

    auto expr = ParseExpression(0);

    // Formas fechadas acima cobrem 'nome =', 'nome[i] =' e '*nome ='. Qualquer
    // outro alvo — '*(b + K) =', 'First(p)[0] =' — chega aqui como expressao
    // desenrolada e e convertida em atribuicao quando o token seguinte o pede.
    if (expr && IsAssignToken(Current().Type))
    {
        ParseExpressionAssignment(node, std::move(expr));
        return;
    }

    if (expr)
    {
        node.Children.push_back(std::move(expr));
    }
}

void Parser::ParseFunctionCall(Node& node)
{
    if (!IsCallStart())
    {
        return;
    }

    SourceLocation location = Current().Location;
    auto name = HelperScopedName();

    if (!name.has_value())
    {
        return;
    }

    std::string nameText = *name;

    Token scopedToken;
    scopedToken.Type = TokenType::Identifier;
    scopedToken.Text = nameText;
    scopedToken.Location = location;

    auto funcCallNode = std::make_unique<FunctionCallNode>(
        scopedToken,
        scopedToken.Location
    );

    if(!Consume(TokenType::LeftParen, 
        "Expected ( after '"+
        nameText + "'."
    )) // Consome '('
    {
        Advance();
        Synchronize();
        return;
    }

    ++m_ParenDepth;
    SkipNewLines();
    while (Current().Type != TokenType::RightParen && 
           Current().Type != TokenType::EndOfFile)
    {
        const std::size_t argIndex = funcCallNode->Children.size();
        ParseExpression(*funcCallNode);
        if (Check(TokenType::Ellipsis))
        {
            Advance();
            funcCallNode->ExpandedArgIndices.push_back(argIndex);
        }

        if (Check(TokenType::Comma))  // Consome ,
        {
            AdvanceAndSNL();
            continue;
        }

        if (!Check(TokenType::RightParen))
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected ',' or ')' after argument in call to '" + nameText + "'."
            );
            break;
        }
    }
    --m_ParenDepth;
    
    if (!Consume(TokenType::RightParen, "Expected ')' after parameters"))
    {
        Advance();
        Synchronize();
        return;
    } // Consome ")"

    node.Children.push_back(
        std::move(funcCallNode)
    );
}

void Parser::ParseVariableCall(Node& node)
{
    SourceLocation location = Current().Location;
    auto name = HelperScopedName();

    if (!name.has_value())
    {
        return;
    }

    std::string nameText = *name;
    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = nameText,
        .Location = location
    };

    auto varCallNode = std::make_unique<VariableCallNode>(
        scopedToken,
        scopedToken.Location
    );

    node.Children.push_back(std::move(varCallNode));
}

void Parser::ParseAssignment(Node& node)
{
    // Main::test =
    // test = 
    if (!IsAssignmentStart())
    {
        return;
    }

    SourceLocation location = Current().Location;
    auto name = HelperScopedName();

    if (!name.has_value())
    {
        return;
    }

    std::string nameText = *name;
    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = nameText,
        .Location = location
    };

    const TokenType assignType = Current().Type;

    if(!Consume(assignType, "Expected an assignment operator after '"+nameText+"'."))
    {
        Advance();
        Synchronize();
        return;
    }

    auto assignNode = std::make_unique<AssignmentNode>(
        scopedToken,
        scopedToken.Location
    );
    assignNode->Target = std::make_unique<VariableCallNode>(
        scopedToken,
        scopedToken.Location
    );
    assignNode->CompoundOp = CompoundOperation(assignType);
    StampAttrs(*assignNode);

    ParseExpression(*assignNode);

    node.Children.push_back(std::move(assignNode));  
}

bool Parser::IsDerefAssignment() const
{
    if (!Check(TokenType::Mul) || Peek(1).Type != TokenType::Identifier)
    {
        return false;
    }

    if (IsAssignToken(Peek(2).Type))
    {
        return true;
    }

    return Peek(2).Type == TokenType::DoubleColon &&
        Peek(3).Type == TokenType::Identifier &&
        IsAssignToken(Peek(4).Type);
}

void Parser::ParseDerefAssignment(Node& node)
{
    SourceLocation location = Current().Location;
    Advance(); // Consome '*'

    auto name = HelperScopedName();

    if (!name.has_value())
    {
        return;
    }

    std::string nameText = *name;
    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = nameText,
        .Location = location
    };

    auto assignNode = std::make_unique<AssignmentNode>(scopedToken, location);
    assignNode->Target = std::make_unique<UnaryNode>(
        UnaryOperation::Deref,
        std::make_unique<VariableCallNode>(scopedToken, location),
        location
    );

    const TokenType assignType = Current().Type;
    assignNode->CompoundOp = CompoundOperation(assignType);
    StampAttrs(*assignNode);

    if (!Consume(assignType, "Expected an assignment operator after '*" + nameText + "'."))
    {
        Advance();
        Synchronize();
        return;
    }

    ParseExpression(*assignNode);

    node.Children.push_back(std::move(assignNode));
}

std::string Parser::LeftmostVariableName(const Node& expr)
{
    if (expr.GetType() == NodeType::VariableCall)
    {
        return expr.Name.Text;
    }

    for (const auto& child : expr.Children)
    {
        if (!child || child->GetType() == NodeType::FunctionCall)
        {
            // Argumentos de chamadas ficam de fora: o nome da chamada nao e o
            // nome do alvo e serviria apenas para enganar as mensagens.
            continue;
        }

        auto found = LeftmostVariableName(*child);
        if (!found.empty())
        {
            return found;
        }
    }

    return {};
}

// Alvo expressao: o nucleo de precedencia ja desenrolou o lado esquerdo, por
// isso aqui so se classifica a forma (deref, indice ou nome) e se liga o RHS.
void Parser::ParseExpressionAssignment(Node& node, std::unique_ptr<Node> expr)
{
    const SourceLocation location = expr->GetLocation();
    const TokenType assignType = Current().Type;

    auto assignNode = std::make_unique<AssignmentNode>(location);
    assignNode->Target = std::move(expr);

    const bool validTarget =
        assignNode->Target->GetType() == NodeType::VariableCall ||
        assignNode->Target->GetType() == NodeType::Index ||
        assignNode->Target->GetType() == NodeType::MemberAccess ||
        assignNode->Target->GetType() == NodeType::Cast ||
        (assignNode->Target->GetType() == NodeType::Unary &&
         static_cast<const UnaryNode&>(*assignNode->Target).Operation == UnaryOperation::Deref);

    if (!validTarget)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "The left-hand side of an assignment must be a variable, "
            "an index, a member access, a dereference or a cast expression."
        );
        Synchronize();
        return;
    }

    // Um alvo expressao nao tem nome proprio; usa-se o primeiro nome do
    // caminho do endereco para as mensagens continuarem legiveis.
    assignNode->Name = Token{
        .Type = TokenType::Identifier,
        .Text = LeftmostVariableName(*assignNode->Target),
        .Location = location
    };

    assignNode->CompoundOp = CompoundOperation(assignType);
    StampAttrs(*assignNode);

    if (!Consume(assignType, "Expected an assignment operator after the target."))
    {
        Advance();
        Synchronize();
        return;
    }

    ParseExpression(*assignNode);

    node.Children.push_back(std::move(assignNode));
}

bool Parser::IsIncrementStart() const
{
    if (!Check(TokenType::Identifier))
    {
        return false;
    }

    std::size_t i = 1;

    while (Peek(i).Type == TokenType::DoubleColon &&
           Peek(i + 1).Type == TokenType::Identifier)
    {
        i += 2;
    }

    return Peek(i).Type == TokenType::PlusPlus ||
        Peek(i).Type == TokenType::MinusMinus;
}

void Parser::ParseIncrement(Node& node)
{
    SourceLocation location = Current().Location;
    auto name = HelperScopedName();

    if (!name.has_value())
    {
        return;
    }

    Token scopedToken{
        .Type = TokenType::Identifier,
        .Text = *name,
        .Location = location
    };

    const bool increment = Check(TokenType::PlusPlus);
    Advance();

    Token one{
        .Type = TokenType::Number,
        .Text = "1",
        .Location = location
    };

    auto assignNode = std::make_unique<AssignmentNode>(scopedToken, location);
    assignNode->Target = std::make_unique<VariableCallNode>(scopedToken, location);
    assignNode->CompoundOp =
        increment ? BinaryOperation::Add : BinaryOperation::Sub;
    assignNode->Children.push_back(
        std::make_unique<LiteralNode>(one, location)
    );
    StampAttrs(*assignNode);

    node.Children.push_back(std::move(assignNode));
}

void Parser::ParseLiteral(Node& node)
{
    // Num contexto de expressao o '-' chega aqui como operador unario, mas o
    // inicializador de uma declaracao le o literal diretamente.
    const bool negative =
        Check(TokenType::Minus) && Peek(1).Type == TokenType::Number;

    if (negative)
    {
        Advance();
    }

    if (!Check(TokenType::Number) && !Check(TokenType::String) && !Check(TokenType::Char))
    {
        return;
    }

    Token value { Current() };

    if (negative)
    {
        value.Text = "-" + value.Text;
    }

    Token type {
        .Type = TokenType::Identifier,
        .Text = "",
        .Location { value.Location }
    };

    if (Check(TokenType::Number))
    {
        if (NumericLiteral::IsDecimalText(value.Text))
        {
            type.Text = "f64";
        }
        else
        {
            const bool isHex =
                value.Text.size() > 2 &&
                value.Text[0] == '0' &&
                (value.Text[1] == 'x' || value.Text[1] == 'X');

            auto big = BigInt::Parse(value.Text, isHex ? 16 : 10);

            if (!big.has_value())
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Invalid number '" + value.Text  + "'."
                );
                Advance();
                Synchronize();
                return;
            }

            if (big->FitsInt64())
            {
                const std::int64_t amount = big->ToInt64();

                if (amount >= 0)
                {
                    if (amount <= 255) type.Text = "u8";
                    else if (amount <= 65535) type.Text = "u16";
                    else if (amount <= 4294967295LL) type.Text = "u32";
                    else type.Text = "u64";
                }
                else
                {
                    if (amount >= -128) type.Text = "i8";
                    else if (amount >= -32768) type.Text = "i16";
                    else if (amount >= -2147483648LL) type.Text = "i32";
                    else type.Text = "i64";
                }
            }
            else if (big->FitsUInt64())
            {
                type.Text = "u64";
            }
            else
            {
                // Inteiro arbitrário: o tipo guarda a largura exata necessária.
                // O backend ainda só gera até 64 bits, mas a semântica preserva
                // o valor e o diagnóstico acontece na geração de código.
                std::uint32_t bits = big->BitLength();
                bits = ((bits + 7) / 8) * 8;
                type.Text = "u" + std::to_string(bits);
            }
        }
    } else if (Check(TokenType::String))
    {
        // Um literal de string e um ponteiro para bytes estaticos, terminado
        // por NUL. O bloco 'data' e emitido pelo IRBuilder.
        type.Text = "u8*";
    } else if (Check(TokenType::Char))
    {
        // Um literal de caractere (ex: 'A') e um u8.
        type.Text = "u8";
    }

    Advance();

    auto literalNode = std::make_unique<LiteralNode>(
        type,
        value,
        value.Location
    );

    node.Children.push_back(std::move(literalNode));
}

std::unique_ptr<Node> Parser::ParseCast()
{
    const Token name = Current();
    Advance();

    const CastKind kind = name.Type == TokenType::StaticCast
        ? CastKind::Static
        : CastKind::Reinterpret;

    if (!Consume(TokenType::Less, "Expected '<' after cast name."))
    {
        Synchronize();
        return nullptr;
    }

    SkipNewLines();

    const std::optional<Token> castType = ParseTypeToken("Expected a type in cast.");
    if (!castType.has_value() || castType->Text.empty())
    {
        if (castType.has_value())
        {
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                name.Location,
                "Cast without type."
            );
        }
        Synchronize();
        return nullptr;
    }

    // ParseTypeToken ja aplica renomeacoes ativas ao nome base e aos argumentos
    // genericos, incluindo atomic<T>/future<T> e sufixos.
    std::string typeText = castType->Text;

    SkipNewLines();
    if (!ConsumeTypeArgumentEnd("Expected '>' after cast type."))
    {
        Synchronize();
        return nullptr;
    }

    SkipNewLines();

    if (!Consume(TokenType::LeftParen, "Expected '(' after cast type."))
    {
        Synchronize();
        return nullptr;
    }

    ++m_ParenDepth;
    auto operand = ParseExpression(0);
    --m_ParenDepth;

    if (!Consume(TokenType::RightParen, "Expected ')' after cast operand."))
    {
        Synchronize();
        return nullptr;
    }

    if (!operand)
    {
        return nullptr;
    }

    Token typeToken
    {
        .Type = TokenType::Identifier,
        .Text = typeText,
        .Location = name.Location
    };

    return std::make_unique<CastNode>(
        kind,
        typeToken,
        std::move(operand),
        name.Location
    );
}

std::unique_ptr<Node> Parser::ParseSize()
{
    const SourceLocation location = Current().Location;
    const bool isBitsof = Current().Type == TokenType::Bitsof;
    const std::string opName = isBitsof ? "bitsof" : "bytesof";
    Advance(); // Consome 'sizeof' ou 'bitsof'.

    if (!Consume(TokenType::LeftParen, "Expected '(' after '" + opName + "'."))
    {
        Synchronize();
        return nullptr;
    }

    ++m_ParenDepth;
    SkipNewLines();

    // Tentativa de forma sizeof(Type). So comeca por identificador: assim
    // sizeof(*p), sizeof(1) e expressoes compostas caem no percurso normal.
    // O ponto so e aceite no sufixo q<bits>.<scale>; noutros casos significa
    // acesso a campo e portanto a expressao e reparsada desde o inicio.
    const std::size_t start = m_Position;
    std::string typeText;
    auto isTypeWord = [](TokenType type)
    {
        return type == TokenType::Identifier ||
               type == TokenType::Atomic ||
               type == TokenType::Future ||
               type == TokenType::UIntType ||
               type == TokenType::IntType ||
               type == TokenType::BufType ||
               type == TokenType::FloatType ||
               type == TokenType::FixedType;
    };
    bool typeShaped = isTypeWord(Current().Type);
    int angleDepth = 0;

    if (typeShaped)
    {
        typeText = Current().Text;
        Advance();

        bool fixedScale = typeText.size() > 1 &&
            (typeText.front() == 'q' || typeText.front() == 'Q') &&
            std::all_of(typeText.begin() + 1, typeText.end(), [](unsigned char c)
            {
                return std::isdigit(c) != 0;
            });
        bool justClosedGeneric = false;

        while (!IsAtEnd())
        {
            const Token& token = Current();

            if (angleDepth > 0)
            {
                if (token.Type == TokenType::Less)
                {
                    typeText += '<';
                    ++angleDepth;
                    justClosedGeneric = false;
                    Advance();
                    continue;
                }
                if (token.Type == TokenType::Greater)
                {
                    typeText += '>';
                    --angleDepth;
                    justClosedGeneric = angleDepth == 0;
                    Advance();
                    continue;
                }
                if (token.Type == TokenType::RightShift && angleDepth >= 2)
                {
                    typeText += ">>";
                    angleDepth -= 2;
                    justClosedGeneric = angleDepth == 0;
                    Advance();
                    continue;
                }
                if (isTypeWord(token.Type) || token.Type == TokenType::Mul ||
                    token.Type == TokenType::Number || token.Type == TokenType::Colon ||
                    token.Type == TokenType::DoubleColon || token.Type == TokenType::Comma ||
                    token.Type == TokenType::Dot)
                {
                    typeText += token.Text;
                    Advance();
                    continue;
                }
                break;
            }

            if (token.Type == TokenType::Less)
            {
                typeText += '<';
                ++angleDepth;
                justClosedGeneric = false;
                Advance();
                continue;
            }

            if (justClosedGeneric)
            {
                if (token.Type == TokenType::Mul)
                {
                    typeText += '*';
                    Advance();
                    continue;
                }
                break;
            }

            if (isTypeWord(token.Type) || token.Type == TokenType::Mul ||
                token.Type == TokenType::Number || token.Type == TokenType::Colon ||
                token.Type == TokenType::DoubleColon)
            {
                typeText += token.Text;
                Advance();
                continue;
            }

            if (fixedScale && Check(TokenType::Dot) &&
                Peek(1).Type == TokenType::Number)
            {
                typeText += Current().Text;
                Advance();
                typeText += Current().Text;
                Advance();
                fixedScale = false;
                continue;
            }

            break;
        }
    }

    if (typeShaped && angleDepth == 0 && Check(TokenType::RightParen))
    {
        // Um identificador isolado entre parenteses pode ser um tipo
        // (sizeof(u8), sizeof(usize)) ou uma variavel (sizeof(x)). Deixamos a
        // decisao para a semantica: cria-se sempre o no de tipo e, se
        // ResolveType falhar, a semantica tenta resolver como variavel.
        Token typeToken{
            .Type = TokenType::Identifier,
            .Text = std::move(typeText),
            .Location = location
        };
        Advance(); // Consome ')'.
        --m_ParenDepth;

        auto node = std::make_unique<SizeNode>(location);
        node->Type = std::move(typeToken);
        node->IsBitsof = isBitsof;
        return node;
    }

    // Nao era um tipo isolado: reparsa como sizeof(expr)/bitsof(expr), sem emitir
    // diagnosticos durante a tentativa especulativa acima.
    m_Position = start;
    auto operand = ParseExpression(0);

    if (!Consume(TokenType::RightParen, "Expected ')' after '" + opName + "' operand."))
    {
        --m_ParenDepth;
        Synchronize();
        return nullptr;
    }

    --m_ParenDepth;
    if (!operand)
    {
        Synchronize();
        return nullptr;
    }

    auto node = std::make_unique<SizeNode>(location, std::move(operand));
    node->IsBitsof = isBitsof;
    return node;
}

void Parser::ParseIR(Node& node)
{
    auto irTk = Consume(TokenType::Exir, "Expected 'exir'.");
    if (!irTk)
    {
        return;
    }

    // O bloco e reconhecido e guardado no IRNode, mas a emissao de Exir crua
    // ainda nao esta implementada. Reportar aqui evita que o bloco seja
    // silenciosamente ignorado pelo pipeline.
    m_Context.Diagnostics.Add(
        DiagnosticLevel::Error,
        irTk->get().Location,
        "'exir' blocks are not implemented yet; raw Exir emission is not available."
    );

    if (!Consume(TokenType::LeftBrace, "Expected { after exir"))
    {
        Synchronize();
        return;
    }

    Token code(TokenType::Identifier, {}, Current().Location);
    auto& content = m_Context.Sources[Current().Location.File].GetContent();
    size_t offset = code.Location.Offset;

    // a}
    char lastChar{};
    while (lastChar != '}')
    {
        if (offset >= content.size()) break;
        lastChar = content[offset++];
        if (lastChar == '}') break;
        code.Text += lastChar;
    }

    while (!Check(TokenType::RightBrace) && !IsAtEnd())
    {
        Advance();
    }

    if (Check(TokenType::RightBrace))
    {
        Advance(); // Consome }
    }
    else
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '}' after 'exir' block."
        );
    }

    auto irNode = std::make_unique<IRNode>(
        code,
        code.Location
    );
    StampAttrs(*irNode);

    node.Children.push_back(std::move(irNode));
}

void Parser::ParseAsm(Node& node)
{
    auto asmTk = Consume(TokenType::Asm, "Expected 'asm'.");
    if (!asmTk)
    {
        return;
    }

    // 'asm { codigo_assembly }': captura o texto Assembly entre chaves.
    if (!Consume(TokenType::LeftBrace, "Expected '{' after 'asm'"))
    {
        Synchronize();
        return;
    }

    Token code(TokenType::Identifier, {}, Current().Location);
    auto& content = m_Context.Sources[Current().Location.File].GetContent();
    size_t offset = code.Location.Offset;

    char lastChar{};
    while (lastChar != '}')
    {
        if (offset >= content.size()) break;
        lastChar = content[offset++];
        if (lastChar == '}') break;
        code.Text += lastChar;
    }

    while (!Check(TokenType::RightBrace) && !IsAtEnd())
    {
        Advance();
    }

    if (Check(TokenType::RightBrace))
    {
        Advance(); // Consome }
    }
    else
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected '}' after 'asm' block."
        );
    }

    auto asmNode = std::make_unique<IRNode>(
        code,
        code.Location
    );
    StampAttrs(*asmNode);

    node.Children.push_back(std::move(asmNode));
}

void Parser::ParseReturn(Node& node)
{
    if (!Check(TokenType::Return))
    {
        return;
    }

    auto retNode = std::make_unique<ReturnNode>(Current().Location);
    StampAttrs(*retNode);
    Advance();

    // 'return' vazio e valido em funcoes void: nao ha expressao a parsear.
    // Deteta-se quando o proximo token e terminador de bloco ou statement.
    if (!Check(TokenType::Semicolon) &&
        !Check(TokenType::RightBrace) &&
        !Check(TokenType::NewLine) &&
        !IsAtEnd())
    {
        ParseExpression(*retNode);
    }

    EndStatement();
    node.Children.push_back(std::move(retNode));
}

void Parser::EndStatement()
{
    bool terminated = false;
    while (Check(TokenType::Semicolon))
    {
        Advance();
        terminated = true;
    }

    if (!terminated && m_Context.Project.semicolons == SemicolonMode::Required)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected ';' after statement."
        );
    }
}

void Parser::ParseStatement(Node& node)
{
    SkipNewLines();

    if (IsGroupAttrStart())
    {
        ParseGroupAttr();
        SkipNewLines();
    }

    switch (Current().Type)
    {
        case TokenType::Return:
            ParseReturn(node);
            return;

        case TokenType::Trap:
        {
            const SourceLocation loc = Current().Location;
            Advance();
            node.Children.push_back(std::make_unique<TrapNode>(loc));
            EndStatement();
            return;
        }

        case TokenType::Exir:
            ParseIR(node);
            return;

        case TokenType::Asm:
            ParseAsm(node);
            return;

        case TokenType::LeftBrace:
            // Bloco solto '{ ... }': abre um escopo lexical para locais.
            {
                auto block = std::make_unique<BlockNode>(Current().Location);
                if (!ParseBlock(*block))
                {
                    // Falha na abertura/fechamento; nao adiciona nada.
                    return;
                }
                node.Children.push_back(std::move(block));
            }
            return;

        case TokenType::Local:
            ParseLocal(node);
            return;

        case TokenType::Global:
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "'global' is only allowed at section scope. Use 'local' for variables inside a function."
            );
            Advance();
            Synchronize();
            return;

        case TokenType::If:
            ParseIf(node);
            return;

        case TokenType::While:
            ParseWhile(node);
            return;

        case TokenType::For:
            ParseFor(node);
            return;

        case TokenType::Break:
        case TokenType::Continue:
        {
            const bool isBreak = Current().Type == TokenType::Break;
            const SourceLocation loc = Current().Location;
            Advance();

            // Nenhum no filho: o alvo sai da pilha de loops do lowering. O
            // EndStatement aceita o ';' opcional e queixa-se do resto.
            NodePtr target = isBreak
                ? NodePtr(std::make_unique<BreakNode>(loc))
                : NodePtr(std::make_unique<ContinueNode>(loc));
            node.Children.push_back(std::move(target));

            EndStatement();
            return;
        }

        case TokenType::Lock:
        {
            const SourceLocation loc = Current().Location;
            Advance(); // consome 'lock'

            // lock mtx { bloco }
            auto mutexExpr = ParseExpression(0);
            if (!mutexExpr)
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected mutex expression after 'lock'."
                );
                Synchronize();
                return;
            }

            SkipNewLines();
            if (!Check(TokenType::LeftBrace))
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected '{' after lock mutex."
                );
                Synchronize();
                return;
            }

            // ParseBlock consome o '{' e o '}' do corpo do lock.
            auto body = std::make_unique<BlockNode>(Current().Location);
            ++m_LockDepth;
            const bool parsedLockBody = ParseBlock(*body);
            --m_LockDepth;
            if (!parsedLockBody)
            {
                Synchronize();
                return;
            }

            auto concurrencyNode = std::make_unique<ConcurrencyNode>(ConcurrencyKind::Lock, loc);
            concurrencyNode->Children.push_back(std::move(mutexExpr));
            concurrencyNode->Children.push_back(std::move(body));
            node.Children.push_back(std::move(concurrencyNode));
            EndStatement();
            return;
        }

        case TokenType::Unlock:
        {
            const SourceLocation loc = Current().Location;
            Advance(); // consome 'unlock'

            // unlock mtx
            auto mutexExpr = ParseExpression(0);
            if (!mutexExpr)
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected mutex expression after 'unlock'."
                );
                Synchronize();
                return;
            }

            auto concurrencyNode = std::make_unique<ConcurrencyNode>(ConcurrencyKind::Unlock, loc);
            concurrencyNode->Children.push_back(std::move(mutexExpr));
            node.Children.push_back(std::move(concurrencyNode));
            EndStatement();
            return;
        }

        case TokenType::Thread:
            // 'thread f(args)' e uma expressao (future<T>) e aceita postfixos
            // como '.join()'; cai no ParseExpression normal no fim do switch.
            break;

        case TokenType::Yield:
        {
            const SourceLocation loc = Current().Location;
            Advance(); // consome 'yield'
            auto concurrencyNode = std::make_unique<ConcurrencyNode>(ConcurrencyKind::Yield, loc);
            node.Children.push_back(std::move(concurrencyNode));
            EndStatement();
            return;
        }

        case TokenType::Identifier:
            // 'from' e uma diretiva de renomeacao com escopo de bloco.
            if (Current().Text == "from")
            {
                Advance(); // consome 'from'
                ParseFromDirective(RenameScope::Block);
                EndStatement();
                return;
            }
            // Palavras-chave de concorrencia que o lexer pode devolver como
            // Identifier se a tabela de palavras-chave nao estiver carregada.
            if (Current().Text == "lock" || Current().Text == "unlock" ||
                Current().Text == "thread" || Current().Text == "yield")
            {
                // Tratamento feito pelos cases dedicados acima; se caímos aqui,
                // o lexer nao mapeou a palavra-chave. Avança como identificador
                // e deixa a expressao falhar com um erro claro.
            }
            // 'func' e 'var' foram removidos: continuam a ser diagnosticados
            // com uma mensagem clara em vez de caírem numa mensagem de expressao
            // sem contexto.
            if (Current().Text == "var" || Current().Text == "func")
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "'" + Current().Text + "' foi removido; use 'global' ou 'local'."
                );
                Advance();
                Synchronize();
                return;
            }
            break;

        default:
            break;
    }

    ParseExpression(node);
    EndStatement();
}

// Lê '( <expr> )' como cabeca de uma construcao de controlo. O incremento de
// m_ParenDepth permite saltar novas linhas dentro da condicao, como em qualquer
// parêntese de expressão.
NodePtr Parser::ParseCondition(std::string_view keyword)
{
    if (!Consume(TokenType::LeftParen, ("Expected '(' after '" + std::string(keyword) + "'.")))
    {
        return nullptr;
    }

    ++m_ParenDepth;
    auto expr = ParseExpression(0);
    --m_ParenDepth;

    if (!Consume(TokenType::RightParen, ("Expected ')' after '" + std::string(keyword) + "' condition.")))
    {
        return nullptr;
    }

    if (!expr)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            Current().Location,
            "Expected an expression after '" + std::string(keyword) + "'."
        );
    }

    return expr;
}

// Recolhe os statements entre '{' e '}' para o BlockNode. Cada statement e
// produzido por ParseStatement num holder e movido para o bloco, o que permite
// aninhamento (um if dentro do corpo de outro trata-se pela mesma via).
bool Parser::ParseBlock(BlockNode& block)
{
    SkipNewLines();

    if (!Consume(TokenType::LeftBrace, "Expected '{' to open a block."))
    {
        return false;
    }

    // Escopo lexical do bloco: locais declarados aqui sao visiveis ate o '}'
    // e podem fazer shadowing de nomes em escopos externos.
    PushLocalScope();
    PushRenameScope();

    while (!Check(TokenType::RightBrace) && !IsAtEnd())
    {
        while (true)
        {
            SkipNewLines();
            if (!Match(TokenType::Semicolon))
            {
                break;
            }
        }

        if (Check(TokenType::RightBrace) || IsAtEnd())
        {
            break;
        }

        Node holder(NodeType::Program, Current().Location);
        ParseStatement(holder);

        for (auto& child : holder.Children)
        {
            block.Statements.push_back(std::move(child));
        }
    }

    // Sai do escopo do bloco: locais deixam de ser visiveis apos o '}'.
    PopRenameScope();
    PopLocalScope();

    if (!Consume(TokenType::RightBrace, "Expected '}' to close the block."))
    {
        return false;
    }

    return true;
}

void Parser::ParseIf(Node& node)
{
    const SourceLocation loc = Current().Location;
    Advance(); // consome 'if'

    auto ifNode = std::make_unique<IfNode>(loc);
    ifNode->Condition = ParseCondition("if");

    auto thenBlock = std::make_unique<BlockNode>(Current().Location);
    if (Check(TokenType::LeftBrace))
    {
        // Corpo entre chaves: '{ ... }'
        if (!ParseBlock(*thenBlock))
        {
            node.Children.push_back(std::move(ifNode));
            return;
        }
        ifNode->Then = std::move(thenBlock);
    }
    else
    {
        // Corpo de uma linha sem chaves: ex. 'if (cond) return' ou 'if (cond) x = 1'.
        Node holder(NodeType::Program, Current().Location);
        ParseStatement(holder);
        for (auto& child : holder.Children)
        {
            thenBlock->Statements.push_back(std::move(child));
        }
        ifNode->Then = std::move(thenBlock);
    }

    SkipNewLines();

    if (Check(TokenType::Else))
    {
        Advance(); // consome 'else'
        SkipNewLines();

        auto elseBlock = std::make_unique<BlockNode>(Current().Location);

        if (Check(TokenType::If))
        {
            // "else if" encadeia: o ramo senao passa a conter um unico If.
            Node holder(NodeType::Program, Current().Location);
            ParseIf(holder);
            for (auto& child : holder.Children)
            {
                elseBlock->Statements.push_back(std::move(child));
            }
        }
        else if (Check(TokenType::LeftBrace))
        {
            ParseBlock(*elseBlock);
        }
        else
        {
            // Corpo de uma linha sem chaves: ex. 'else return 0' ou
            // 'else x = 1'. Sem isto, o 'else' de uma linha exigia chaves.
            Node holder(NodeType::Program, Current().Location);
            ParseStatement(holder);
            for (auto& child : holder.Children)
            {
                elseBlock->Statements.push_back(std::move(child));
            }
        }

        ifNode->Else = std::move(elseBlock);
    }

    node.Children.push_back(std::move(ifNode));
}

void Parser::ParseWhile(Node& node)
{
    const SourceLocation loc = Current().Location;
    Advance(); // consome 'while'

    auto whileNode = std::make_unique<WhileNode>(loc);
    whileNode->Condition = ParseCondition("while");

    auto body = std::make_unique<BlockNode>(Current().Location);
    ParseBlock(*body);
    whileNode->Body = std::move(body);

    node.Children.push_back(std::move(whileNode));
}

void Parser::ParseFor(Node& node)
{
    const SourceLocation loc = Current().Location;
    Advance(); // consome 'for'

    auto forNode = std::make_unique<ForNode>(loc);

    if (!Consume(TokenType::LeftParen, "Expected '(' after 'for'."))
    {
        node.Children.push_back(std::move(forNode));
        return;
    }

    ++m_ParenDepth;
    SkipNewLines();

    // Inicializacao (opcional): um statement de expressao (assign, ++, call).
    if (!Check(TokenType::Semicolon))
    {
        Node holder(NodeType::Program, Current().Location);
        ParseExpression(holder);
        if (!holder.Children.empty())
        {
            forNode->Init = std::move(holder.Children[0]);
        }
    }
    Match(TokenType::Semicolon);
    SkipNewLines();

    // Condicao (opcional): ausente = verdadeiro (loop infinito ate break/return).
    if (!Check(TokenType::Semicolon))
    {
        forNode->Condition = ParseExpression(0);
    }
    Match(TokenType::Semicolon);
    SkipNewLines();

    // Passo (opcional).
    if (!Check(TokenType::RightParen))
    {
        Node holder(NodeType::Program, Current().Location);
        ParseExpression(holder);
        if (!holder.Children.empty())
        {
            forNode->Step = std::move(holder.Children[0]);
        }
    }

    --m_ParenDepth;

    if (!Consume(TokenType::RightParen, "Expected ')' after 'for' clauses."))
    {
        node.Children.push_back(std::move(forNode));
        return;
    }

    auto body = std::make_unique<BlockNode>(Current().Location);
    ParseBlock(*body);
    forNode->Body = std::move(body);

    node.Children.push_back(std::move(forNode));
}

std::optional<std::string> Parser::HelperScopedName()
{
    auto first = Consume(TokenType::Identifier, "Expected identifier");

    if (!first.has_value())
    {
        Advance();
        Synchronize();
        return std::nullopt;
    }

    std::vector<std::string> parts{first->get().Text};

    while (Check(TokenType::DoubleColon))
    {
        Advance();

        auto next = Consume(TokenType::Identifier, "Expected identifier part");
        if (!next.has_value())
        {
            Advance();
            Synchronize();
            return std::nullopt;
        }

        parts.push_back(next->get().Text);
    }

    // Um nome simples pertence ao escopo ativo; um nome qualificado já traz o
    // escopo (ou o enum) na primeira parte, ex: 'Main::Color::Red'.
    // Antes do prefixo de secao, busca nos escopos lexicais de blocos/locais
    // (do mais interno para o mais externo) para suportar shadowing.
    if (parts.size() == 1 && !m_LocalScopeStack.empty())
    {
        const std::string& simple = parts.front();
        for (auto it = m_LocalScopeStack.rbegin(); it != m_LocalScopeStack.rend(); ++it)
        {
            auto found = it->find(simple);
            if (found != it->end())
            {
                return found->second;
            }
        }
    }

    std::string result = parts.size() == 1
        ? m_CurrentScope.Name.Text + "::" + parts.front()
        : parts.front();

    for (std::size_t i = 1; i < parts.size(); ++i)
    {
        result += "::";
        result += parts[i];
    }

    // Aplica renomeacoes ativas de 'from ... to ...': traduz o nome aparente
    // para o nome canonico interno, ou emite erro se o nome original for
    // referenciado dentro do escopo onde o rename esta ativo.
    const std::string writtenName = JoinNameParts(parts);
    result = ResolveRenamedReference(result, writtenName, first->get().Location);

    return result;
}

void Parser::PushLocalScope()
{
    m_LocalScopeStack.emplace_back();
}

void Parser::PopLocalScope()
{
    if (!m_LocalScopeStack.empty())
    {
        m_LocalScopeStack.pop_back();
    }
}

std::string Parser::MangleLocalName(const std::string& simpleName)
{
    const std::string& section = m_CurrentScope.Name.Text;
    std::string mangled = section + "::" + simpleName + "#" +
        std::to_string(m_LocalCounter++);
    return mangled;
}

bool Parser::LocalNameExists(const std::string& simpleName) const
{
    for (auto it = m_LocalScopeStack.rbegin(); it != m_LocalScopeStack.rend(); ++it)
    {
        if (it->contains(simpleName))
        {
            return true;
        }
    }
    return false;
}

std::optional<std::string> Parser::ResolveLocalName(
    const std::string& simpleName
) const
{
    for (auto it = m_LocalScopeStack.rbegin(); it != m_LocalScopeStack.rend(); ++it)
    {
        auto found = it->find(simpleName);
        if (found != it->end())
        {
            return found->second;
        }
    }
    return std::nullopt;
}

void Parser::OpenGlobalScope(const Token& nameTok, const AttrList& attrs) {
    std::string key = nameTok.Text;

    // Identidade exata da seccao dentro deste ficheiro: reabrir [Nome]
    // reutiliza o mesmo SectionNode e acumula declaracoes.
    if (m_Program)
    {
        auto it = m_SectionNodes.find(key);
        if (it == m_SectionNodes.end())
        {
            auto section = std::make_unique<SectionNode>(nameTok, nameTok.Location);
            section->Attrs = attrs;
            m_CurrentSection = section.get();
            m_Program->Children.push_back(std::move(section));
            m_SectionNodes.emplace(key, m_CurrentSection);
        }
        else
        {
            m_CurrentSection = it->second;
            m_CurrentSection->Attrs.Merge(attrs);
        }
    }

    if (m_Scopes.count(key)) {
        // Reabertura de escopo existente: preserva e mescla atributos
        m_CurrentScope = m_Scopes[key];
        AttrListBuilder mergedScope;
        mergedScope.Merge(m_CurrentScope.Attrs);
        mergedScope.Merge(attrs);
        m_CurrentScope.Attrs = mergedScope.Build();
        m_Scopes[key] = m_CurrentScope;
    }
    else {
        m_CurrentScope = Scope{nameTok, attrs};
        m_Scopes[key] = m_CurrentScope;
    }
}

void Parser::ParseCImport()
{
    const Token& cImportTok = Current();
    Advance(); // consome 'cimport'

    // Espera: Nome from "arquivo.h" [operadores...]
    if (IsAtEnd())
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            cImportTok.Location,
            "Esperado nome do modulo apos 'cimport'."
        );
        Synchronize();
        return;
    }

    const Token& nameTok = Current();
    if (nameTok.Type != TokenType::Identifier)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            nameTok.Location,
            "Esperado identificador (nome do modulo) apos 'cimport'."
        );
        Synchronize();
        return;
    }
    std::string moduleName = nameTok.Text;
    Advance();

    // Espera: 'from'
    if (IsAtEnd() || Current().Type != TokenType::Identifier || Current().Text != "from")
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            IsAtEnd() ? cImportTok.Location : Current().Location,
            "Esperado 'from' apos o nome do modulo em 'cimport'."
        );
        Synchronize();
        return;
    }
    Advance(); // consome 'from'

    // Espera: string com o caminho do header
    if (IsAtEnd() || Current().Type != TokenType::String)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            IsAtEnd() ? cImportTok.Location : Current().Location,
            "Esperado string com caminho do header apos 'from' em 'cimport'."
        );
        Synchronize();
        return;
    }
    const Token& pathTok = Current();
    std::string headerPath = pathTok.Text;
    // Remove aspas externas
    if (headerPath.size() >= 2 && headerPath.front() == '"' && headerPath.back() == '"')
    {
        headerPath = headerPath.substr(1, headerPath.size() - 2);
    }
    Advance();

    // Operadores opcionais: rmpx "prefixo", rmsx "sufixo", regex "...", addpx "...", addsx "..."
    std::vector<std::string> operators;
    while (!IsAtEnd())
    {
        const Token& opTok = Current();
        if (opTok.Type != TokenType::Identifier)
            break;

        std::string opName = opTok.Text;
        if (opName == "rmpx" || opName == "rmsx" || opName == "regex" ||
            opName == "addpx" || opName == "addsx")
        {
            operators.push_back(opName);
            Advance();

            // Espera string com o valor do operador
            if (!IsAtEnd() && Current().Type == TokenType::String)
            {
                std::string opValue = Current().Text;
                if (opValue.size() >= 2 && opValue.front() == '"' && opValue.back() == '"')
                {
                    opValue = opValue.substr(1, opValue.size() - 2);
                }
                operators.push_back(opValue);
                Advance();
            }
            else
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    opTok.Location,
                    "Esperado string com valor para o operador '" + opName + "' em 'cimport'."
                );
                Synchronize();
                return;
            }
        }
        else
        {
            break;  // Não é um operador conhecido, para aqui
        }
    }

    // Armazena a diretiva cimport no contexto frontend
    FrontendContext::CImportDirective directive;
    directive.ModuleName = std::move(moduleName);
    directive.HeaderPath = headerPath;
    directive.Operators = std::move(operators);
    m_Context.CImports.push_back(std::move(directive));
}

// ========================================================================
// Diretiva 'from <origem> [to <destino>] [<op> <valor>]'
// ========================================================================

bool Parser::IsFromDirectiveStart() const
{
    if (Check(TokenType::Identifier) && Current().Text == "from")
    {
        // Evita confundir um 'from' dentro de tipo (ex.: sizeof(T)) ou em
        // expressao. Reconhece apenas quando 'from' aparece sozinho no inicio
        // de um statement, depois de um ';' ou newline.
        return true;
    }
    return false;
}

std::vector<std::string> Parser::ParseRenameNameParts()
{
    std::vector<std::string> parts;

    auto name = Consume(TokenType::Identifier, "Expected identifier in 'from'.");
    if (!name.has_value())
    {
        Advance();
        Synchronize();
        return parts;
    }
    parts.push_back(name->get().Text);

    while (Check(TokenType::DoubleColon))
    {
        Advance();
        auto part = Consume(TokenType::Identifier, "Expected identifier after '::'.");
        if (!part.has_value())
        {
            Advance();
            Synchronize();
            return parts;
        }
        parts.push_back(part->get().Text);
    }

    return parts;
}

std::string Parser::JoinNameParts(const std::vector<std::string>& parts, std::size_t start)
{
    std::string result;
    for (std::size_t i = start; i < parts.size(); ++i)
    {
        if (i > start) result += "::";
        result += parts[i];
    }
    return result;
}

bool Parser::IsRenameOperatorName(const std::string& name)
{
    return name == "rmpx" || name == "rmsx" || name == "regex" ||
           name == "addpx" || name == "addsx";
}

bool Parser::ApplyRenameOperator(
    std::string& symbolName,
    const std::string& op,
    const std::string& value,
    const SourceLocation& location,
    Diagnostics& diagnostics
)
{
    if (op == "rmpx")
    {
        if (!value.empty() && symbolName.starts_with(value))
        {
            symbolName.erase(0, value.size());
        }
    }
    else if (op == "rmsx")
    {
        if (!value.empty() && symbolName.ends_with(value))
        {
            symbolName.erase(symbolName.size() - value.size());
        }
    }
    else if (op == "addpx")
    {
        symbolName = value + symbolName;
    }
    else if (op == "addsx")
    {
        symbolName = symbolName + value;
    }
    else if (op == "regex")
    {
        if (value.size() < 4 || value[0] != 's')
        {
            diagnostics.Add(
                DiagnosticCode::E0400_CodegenError,
                DiagnosticLevel::Error,
                location,
                "from: operador regex espera 's/padrao/substituicao/'."
            );
            return false;
        }
        const char delim = value[1];
        const std::size_t patternEnd = value.find(delim, 2);
        const std::size_t replEnd = patternEnd == std::string::npos
            ? std::string::npos
            : value.find(delim, patternEnd + 1);
        if (patternEnd == std::string::npos || replEnd == std::string::npos)
        {
            diagnostics.Add(
                DiagnosticCode::E0400_CodegenError,
                DiagnosticLevel::Error,
                location,
                "from: operador regex mal formado ('" + value + "')."
            );
            return false;
        }
        const std::string pattern = value.substr(2, patternEnd - 2);
        const std::string replacement = value.substr(patternEnd + 1, replEnd - patternEnd - 1);
        try
        {
            symbolName = std::regex_replace(symbolName, std::regex(pattern), replacement);
        }
        catch (const std::regex_error&)
        {
            diagnostics.Add(
                DiagnosticCode::E0400_CodegenError,
                DiagnosticLevel::Error,
                location,
                "from: expressao regular invalida em regex '" + value + "'."
            );
            return false;
        }
    }
    return true;
}

std::string Parser::ResolveOriginCanonical(const std::vector<std::string>& parts) const
{
    // Origem ja qualificada: mantem o primeiro escopo. Origem simples: pertence
    // ao escopo da secao/metodo atual.
    if (parts.size() > 1)
    {
        return JoinNameParts(parts);
    }
    if (m_CurrentScope.Name.Text.empty())
    {
        return parts.empty() ? std::string() : parts.front();
    }
    return m_CurrentScope.Name.Text + "::" + parts.front();
}

bool Parser::HasActiveRenames() const
{
    if (!m_FileRenames.empty()) return true;
    if (!m_ModuleRenames.empty()) return true;
    if (!m_BlockRenames.empty() && !m_BlockRenames.back().empty()) return true;
    return false;
}

const Parser::RenameEntry* Parser::FindRenameByVisible(const std::string& apparentName) const
{
    // Bloco mais interno primeiro.
    for (auto it = m_BlockRenames.rbegin(); it != m_BlockRenames.rend(); ++it)
    {
        for (const auto& entry : *it)
        {
            for (const auto& v : entry.VisibleNames)
            {
                if (v == apparentName) return &entry;
            }
        }
    }
    for (const auto& entry : m_ModuleRenames)
    {
        for (const auto& v : entry.VisibleNames)
        {
            if (v == apparentName) return &entry;
        }
    }
    for (const auto& entry : m_FileRenames)
    {
        for (const auto& v : entry.VisibleNames)
        {
            if (v == apparentName) return &entry;
        }
    }
    return nullptr;
}

const Parser::RenameEntry* Parser::FindRenameByHidden(const std::string& apparentName) const
{
    for (auto it = m_BlockRenames.rbegin(); it != m_BlockRenames.rend(); ++it)
    {
        for (const auto& entry : *it)
        {
            for (const auto& h : entry.HiddenNames)
            {
                if (h == apparentName) return &entry;
            }
        }
    }
    for (const auto& entry : m_ModuleRenames)
    {
        for (const auto& h : entry.HiddenNames)
        {
            if (h == apparentName) return &entry;
        }
    }
    for (const auto& entry : m_FileRenames)
    {
        for (const auto& h : entry.HiddenNames)
        {
            if (h == apparentName) return &entry;
        }
    }
    return nullptr;
}

bool Parser::IsRenameAliasVisible(const std::string& apparentName) const
{
    return FindRenameByVisible(apparentName) != nullptr;
}

bool Parser::IsRenameHidden(const std::string& apparentName) const
{
    return FindRenameByHidden(apparentName) != nullptr;
}

void Parser::PushRenameScope()
{
    m_BlockRenames.emplace_back();
}

void Parser::PopRenameScope()
{
    if (!m_BlockRenames.empty())
    {
        m_BlockRenames.pop_back();
    }
}

void Parser::AddRenameEntry(RenameScope scope, RenameEntry entry)
{
    switch (scope)
    {
        case RenameScope::File:    m_FileRenames.push_back(std::move(entry)); break;
        case RenameScope::Module:  m_ModuleRenames.push_back(std::move(entry)); break;
        case RenameScope::Block:   m_BlockRenames.back().push_back(std::move(entry)); break;
    }
}

void Parser::ParseFromDirective(RenameScope scope)
{
    // 'from' ja foi consumido pelo chamador.
    SourceLocation fromLoc = Previous().Location;

    auto parts = ParseRenameNameParts();

    std::string destination;
    std::string op;
    std::string opValue;
    bool hasTo = false;

    SkipNewLines();
    if (!IsAtEnd() && Current().Type == TokenType::Identifier && Current().Text == "to")
    {
        hasTo = true;
        Advance();
        SkipNewLines();
        auto destParts = ParseRenameNameParts();
        if (!destParts.empty())
        {
            destination = JoinNameParts(destParts);
        }
        else
        {
            // 'from X to' sem destino: erro.
            m_Context.Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected destination name after 'to' in 'from' directive."
            );
            Synchronize();
            return;
        }
    }

    SkipNewLines();
    if (!IsAtEnd() && Current().Type == TokenType::Identifier &&
        IsRenameOperatorName(Current().Text))
    {
        op = Current().Text;
        Advance();
        SkipNewLines();
        // Argumento pode ser string ou identificador (ex.: addsx oi_).
        if (!IsAtEnd())
        {
            const Token& valTok = Current();
            if (valTok.Type == TokenType::String)
            {
                opValue = valTok.Text;
                if (opValue.size() >= 2 && opValue.front() == '"' && opValue.back() == '"')
                {
                    opValue = opValue.substr(1, opValue.size() - 2);
                }
                Advance();
            }
            else if (valTok.Type == TokenType::Identifier)
            {
                opValue = valTok.Text;
                Advance();
            }
            else
            {
                m_Context.Diagnostics.Add(
                    DiagnosticLevel::Error,
                    valTok.Location,
                    "Expected string or identifier argument for operator '" + op + "'."
                );
                Synchronize();
                return;
            }
        }
    }

    SkipNewLines();
    // 'from' nao exige terminador ';' (como 'cimport'); consome um se houver.
    Match(TokenType::Semicolon);

    std::string sourceCanonical = ResolveOriginCanonical(parts);
    if (sourceCanonical.empty())
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            fromLoc,
            "Invalid origin name in 'from' directive."
        );
        return;
    }

    // Se nao ha 'to', o destino e o proprio ultimo nome da origem.
    if (!hasTo)
    {
        destination = parts.empty() ? std::string() : parts.back();
    }

    // Aplica o operador (se houver) ao destino para formar o alias visível.
    if (!op.empty() && !destination.empty())
    {
        if (!ApplyRenameOperator(destination, op, opValue, fromLoc, m_Context.Diagnostics))
        {
            return;
        }
    }

    RenameEntry entry;
    entry.Location = fromLoc;
    // Target (nome canônico interno) e sempre o nome original qualificado.
    // O destino e apenas o alias visível que o programador usa para referenciar o símbolo.
    entry.Target = sourceCanonical;
    entry.AliasDisplay = destination.empty() ? sourceCanonical : destination;
    entry.OriginalDisplay = JoinNameParts(parts);

    // Nomes visiveis (aliases): o destino escrito no 'to', ou a origem se nao houver 'to'.
    std::string visibleName = destination.empty() ? JoinNameParts(parts) : destination;
    if (!visibleName.empty())
    {
        entry.VisibleNames.push_back(visibleName);
        // Quando o destino e um nome simples e nao esta qualificado, tambem
        // registra a versao qualificada ao escopo atual para lookup.
        if (m_CurrentScope.Name.Text.empty())
        {
            entry.VisibleNames.push_back(visibleName);
        }
        else
        {
            entry.VisibleNames.push_back(m_CurrentScope.Name.Text + "::" + visibleName);
        }
    }

    // Nomes ocultos: o nome original (qualificado) e proibido dentro do escopo.
    entry.HiddenNames.push_back(sourceCanonical);
    entry.HiddenNames.push_back(JoinNameParts(parts));

    AddRenameEntry(scope, std::move(entry));
}

std::string Parser::ResolveRenamedReference(
    const std::string& apparentName,
    std::string_view writtenName,
    const SourceLocation& location
)
{
    // Nao aplica a nomes locais (com # ou que sao locals de bloco/funcao).
    if (apparentName.find('#') != std::string::npos) return apparentName;

    const RenameEntry* entry = FindRenameByVisible(apparentName);
    if (!entry)
    {
        // Se o nome e qualificado (escopo::nome), tenta tambem o nome simples
        // (apenas a ultima parte apos o ultimo '::'), para lidar com renames
        // definidos em escopo de ficheiro que se aplicam a qualquer modulo.
        auto colonPos = apparentName.rfind("::");
        if (colonPos != std::string::npos)
        {
            entry = FindRenameByVisible(apparentName.substr(colonPos + 2));
            if (!entry) return apparentName;
        }
        else
        {
            // Nao e um alias ativo: retorna inalterado.
            return apparentName;
        }
    }

    // O nome escrito corresponde ao original (hidden): erro dentro do escopo ativo.
    const RenameEntry* hidden = FindRenameByHidden(apparentName);
    if (hidden)
    {
        m_Context.Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Original name '" + std::string(writtenName) + "' is renamed to '" +
            entry->Target + "' in this scope; use the new name."
        );
        return entry->Target;
    }

    std::string target = entry->Target;
    // Se o target nao esta qualificado (sem '::'), adiciona o prefixo do escopo
    // atual (para renames definidos em escopo de ficheiro aplicados a simbolos
    // dentro de um modulo).
    if (target.find("::") == std::string::npos && !m_CurrentScope.Name.Text.empty())
    {
        target = m_CurrentScope.Name.Text + "::" + target;
    }

    return target;
}

std::string Parser::ResolveTypeReferenceName(
    const std::vector<std::string>& parts,
    const SourceLocation& location
)
{
    (void)location;
    if (parts.empty()) return std::string();

    // Nome simples: pode ser um alias ativo (renomeado).
    if (parts.size() == 1)
    {
        // So aplica rename se houver um alias ativo para este nome.
        // Tipos built-in (i32, u64, etc.) nao sao qualificados com o escopo.
        const RenameEntry* entry = FindRenameByVisible(parts.front());
        if (entry) return entry->Target;

        // Qualificado ao escopo atual apenas se ja existir um rename ativo
        // para o nome qualificado (evita quebrar tipos built-in).
        if (HasActiveRenames())
        {
            std::string qualified = m_CurrentScope.Name.Text.empty()
                ? parts.front()
                : m_CurrentScope.Name.Text + "::" + parts.front();
            entry = FindRenameByVisible(qualified);
            if (entry) return entry->Target;
        }

        return parts.front();
    }

    // Nome qualificado: 'Escopo::Nome'. Verifica se o nome completo ou a ultima
    // parte e um alias ativo.
    std::string full = JoinNameParts(parts);
    if (const RenameEntry* entry = FindRenameByVisible(full))
    {
        return entry->Target;
    }

    // 'Escopo::X' -> verifica 'X' como alias do modulo atual.
    const std::string& last = parts.back();
    if (const RenameEntry* entry = FindRenameByVisible(last))
    {
        // Substitui apenas a ultima parte pelo target do alias.
        std::string result;
        for (std::size_t i = 0; i + 1 < parts.size(); ++i)
        {
            if (i) result += "::";
            result += parts[i];
        }
        if (!result.empty()) result += "::";
        result += entry->Target;
        return result;
    }

    return full;
}

std::string Parser::TranslateTypeText(
    const std::string& text,
    const SourceLocation& location
)
{
    // Tipo composto (typeof, parenteses, alternancia): nao traduz nomes.
    if (text.find('(') != std::string::npos ||
        text.find(')') != std::string::npos ||
        text.find(" || ") != std::string::npos)
    {
        return text;
    }

    std::vector<std::string> parts;
    std::string current;
    bool inArray = false;

    for (std::size_t i = 0; i < text.size(); ++i)
    {
        char c = text[i];
        if (c == '[' || c == ']')
        {
            inArray = true;
            break;
        }
        if (c == '*')
        {
            // '*' e um sufixo de ponteiro: fecha a parte atual e continua.
            if (!current.empty())
            {
                parts.push_back(current);
                current.clear();
            }
            parts.push_back("*");
            continue;
        }
        if (c == ':' && i + 1 < text.size() && text[i + 1] == ':')
        {
            // '::' separador de escopo.
            if (!current.empty())
            {
                parts.push_back(current);
                current.clear();
            }
            ++i; // pula o segundo ':'
            continue;
        }
        if (c == ':' && !current.empty())
        {
            // ':' isolado (imprevisto): trata como separador.
            parts.push_back(current);
            current.clear();
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c)))
        {
            if (!current.empty())
            {
                parts.push_back(current);
                current.clear();
            }
            continue;
        }
        current.push_back(c);
    }
    if (!current.empty()) parts.push_back(current);

    if (parts.empty()) return text;

    // Identifica a parte do nome (antes de sufixos de ponteiro '*' ou array).
    std::vector<std::string> nameParts;
    for (const auto& p : parts)
    {
        if (p == "*" || p.empty()) continue;
        nameParts.push_back(p);
    }

    std::string translated = ResolveTypeReferenceName(nameParts, location);

    // Reconstrroi o texto: nome traduzido + sufixos (asteriscos/array).
    std::size_t starCount = 0;
    for (char c : text) if (c == '*') ++starCount;
    std::string result = translated;
    for (std::size_t i = 0; i < starCount; ++i) result += '*';

    // Sufixo de array T[N]: reaplica o mesmo [N] (sem traduzir o tamanho).
    if (inArray)
    {
        const std::size_t bracketStart = text.find_last_of('[');
        const std::size_t bracketEnd = text.find_last_of(']');
        if (bracketStart != std::string::npos && bracketEnd != std::string::npos &&
            bracketEnd > bracketStart)
        {
            result += text.substr(bracketStart, bracketEnd - bracketStart + 1);
        }
    }

    return result;
}

void Parser::CheckDeclarationNameConflict(
    const std::string& shortName,
    const SourceLocation& location
)
{
    // O nome original (hidden) e proibido dentro do escopo onde o rename esta
    // ativo.
    if (IsRenameHidden(shortName))
    {
        m_Context.Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            location,
            "Declaration '" + shortName + "' conflicts with an active rename: "
            "the original name is hidden in this scope."
        );
        return;
    }

    // Nao permite declarar um alias que ja esteja visivel como rename de outro
    // simbolo no mesmo escopo (conflito de nomes aparentes).
    if (IsRenameAliasVisible(shortName))
    {
        m_Context.Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            location,
            "Declaration '" + shortName + "' conflicts with an active rename alias."
        );
    }
}
}
