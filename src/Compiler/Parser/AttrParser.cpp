#include "Emux/Compiler/Parser/AttrParser.hpp"

#include <algorithm>
#include <cctype>

namespace Emux
{

namespace
{

std::string ToLowerStr(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool IsAttrKeywordToken(TokenType type)
{
    // Alguns nomes antigos de atributos, como [[local]] e [[import]], sao
    // keywords na gramatica atual. O parser dedicado tem de os aceitar aqui
    // para produzir o diagnostico de migracao em vez de um erro generico.
    return IsKeyword(type);
}

AttrValue MakeTypedAttrValue(const std::string& raw, bool isString, bool isNumber)
{
    AttrValue val;
    val.Raw = raw;

    if (isString)
    {
        val.ValKind = AttrValue::Kind::String;
        return val;
    }

    if (isNumber)
    {
        if (raw.find('.') != std::string::npos)
        {
            val.ValKind = AttrValue::Kind::Float;
            try { val.FloatVal = std::stod(raw); } catch (...) {}
        }
        else
        {
            val.ValKind = AttrValue::Kind::Int;
            try { val.IntVal = std::stoll(raw, nullptr, 0); } catch (...) {}
        }
        return val;
    }

    const std::string lower = ToLowerStr(raw);
    if (lower == "on" || lower == "true")
    {
        val.ValKind = AttrValue::Kind::Bool;
        val.BoolVal = true;
        val.Raw = lower;
    }
    else if (lower == "off" || lower == "false")
    {
        val.ValKind = AttrValue::Kind::Bool;
        val.BoolVal = false;
        val.Raw = lower;
    }
    else if (!raw.empty())
    {
        val.ValKind = AttrValue::Kind::String;
    }
    return val;
}

} // namespace

AttrParser::AttrParser(
    const std::vector<Token>& tokens,
    std::size_t& position,
    Diagnostics& diagnostics
)
    : m_Tokens(tokens)
    , m_Position(position)
    , m_Diagnostics(diagnostics)
{
}

bool AttrParser::IsAtEnd() const
{
    return m_Position >= m_Tokens.size() || m_Tokens[m_Position].Type == TokenType::EndOfFile;
}

const Token& AttrParser::Current() const
{
    if (m_Position >= m_Tokens.size()) return m_Tokens.back();
    return m_Tokens[m_Position];
}

const Token& AttrParser::Peek(std::size_t offset) const
{
    if (m_Position + offset >= m_Tokens.size()) return m_Tokens.back();
    return m_Tokens[m_Position + offset];
}

void AttrParser::Advance()
{
    if (!IsAtEnd()) ++m_Position;
}

bool AttrParser::Check(TokenType type) const
{
    return !IsAtEnd() && Current().Type == type;
}

bool AttrParser::Match(TokenType type)
{
    if (!Check(type)) return false;
    Advance();
    return true;
}

void AttrParser::SkipNewLines()
{
    while (Check(TokenType::NewLine)) Advance();
}

bool AttrParser::Consume(TokenType type, const char* message)
{
    if (Check(type))
    {
        Advance();
        return true;
    }
    m_Diagnostics.Add(DiagnosticLevel::Error, Current().Location, message);
    return false;
}

void AttrParser::Synchronize()
{
    while (!IsAtEnd())
    {
        if (Check(TokenType::RightBracket) || Check(TokenType::NewLine) || Check(TokenType::Semicolon))
        {
            return;
        }
        Advance();
    }
}

bool AttrParser::IsGroupAttrStart() const
{
    return Check(TokenType::LeftBracket) && Peek(1).Type == TokenType::LeftBracket;
}

AttrParser::ParseResult AttrParser::ParseGroup()
{
    ParseResult result;
    if (!IsGroupAttrStart()) return result;

    Advance(); // '['
    if (!Consume(TokenType::LeftBracket, "Expected '[' in Attribute set"))
    {
        return result;
    }

    while (!IsAtEnd())
    {
        SkipNewLines();

        if (Check(TokenType::RightBracket))
        {
            Advance();

            while (Match(TokenType::Comma)) {}
            SkipNewLines();

            if (Check(TokenType::LeftBracket))
            {
                Advance();
                continue;
            }

            // Forma inline de escopo com atributos: [[a] Nome] ou [[a],[b] Nome].
            if (Check(TokenType::Identifier))
            {
                result.InlineScopeName = Current();
                Advance();
                if (!Consume(TokenType::RightBracket, "Expected ']' in Scope declaration"))
                {
                    Advance();
                    Synchronize();
                }
                return result;
            }

            if (!Consume(TokenType::RightBracket, "Expected ']' in Attribute set"))
            {
                Advance();
                Synchronize();
            }
            break;
        }

        if (Match(TokenType::Comma)) continue;

        std::optional<Token> nameTk;
        if (Check(TokenType::Identifier) || IsAttrKeywordToken(Current().Type))
        {
            nameTk = Current();
            Advance();
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                Current().Location,
                "Expected Attribute name"
            );
            break;
        }

        const std::string attrName = ToLowerStr(nameTk->Text);
        const auto it = kAttrTable.find(attrName);
        if (it == kAttrTable.end())
        {
            if (attrName == "local" || attrName == "global")
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    nameTk->Location,
                    "'[[" + attrName + "]]' is not an attribute; use the '" +
                    attrName + "' keyword before the declaration."
                );
            }
            else if (attrName == "import")
            {
                m_Diagnostics.Add(
                    DiagnosticCode::E0109_InvalidAttribute,
                    DiagnosticLevel::Error,
                    nameTk->Location,
                    "Attribute 'import' was renamed to 'dllimport'; use [[dllimport(\"...\")]] "
                    "for native symbols, or the 'import Nome' keyword for Emux modules."
                );
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Warning,
                    nameTk->Location,
                    "Unknown Attribute '" + nameTk->Text + "'"
                );
            }
        }

        std::string rawValue;
        bool isString = false;
        bool isNumber = false;
        if (Check(TokenType::LeftParen))
        {
            Advance();
            SkipNewLines();

            if (Check(TokenType::String))
            {
                rawValue = Current().Text;
                isString = true;
                Advance();
            }
            else if (Check(TokenType::Number))
            {
                rawValue = Current().Text;
                isNumber = true;
                Advance();
            }
            else if (Check(TokenType::Identifier))
            {
                rawValue = Current().Text;
                Advance();
            }
            else if (Check(TokenType::Minus) && Peek(1).Type == TokenType::Number)
            {
                Advance();
                rawValue = "-" + Current().Text;
                isNumber = true;
                Advance();
            }
            else if (!Check(TokenType::RightParen))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    Current().Location,
                    "Expected a value inside attribute '" + nameTk->Text + "'."
                );
            }

            SkipNewLines();
            Consume(TokenType::RightParen, "Expected ')' after attribute value.");
        }

        if (it != kAttrTable.end())
        {
            const AttrId id = it->second;
            if (result.Attrs.Has(id))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Warning,
                    nameTk->Location,
                    "Duplicated Attribute '" + nameTk->Text + "'"
                );
            }
            result.Attrs.Set(id, MakeTypedAttrValue(rawValue, isString, isNumber), nameTk->Location);
        }
    }

    return result;
}

} // namespace Emux
