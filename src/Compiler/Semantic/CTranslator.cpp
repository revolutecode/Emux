#include "Emux/Compiler/Semantic/CTranslator.hpp"

#include <Emux/Core/Logger.hpp>

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace Emux
{

namespace
{

// ---------------------------------------------------------------------------
// Utilitarios de texto
// ---------------------------------------------------------------------------

std::string Trim(std::string_view sv)
{
    std::size_t first = sv.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    std::size_t last = sv.find_last_not_of(" \t\r\n");
    return std::string(sv.substr(first, last - first + 1));
}

bool IsIdentifierStart(char c)
{
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool IsIdentifierPart(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

bool IsKnownTypeName(std::string_view name)
{
    static const char* const kNames[] = {
        "size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t",
        "int8_t", "uint8_t", "int16_t", "uint16_t", "int32_t", "uint32_t",
        "int64_t", "uint64_t", "wchar_t", "char16_t", "char32_t",
        "__int8", "__int16", "__int32", "__int64"
    };
    for (const char* n : kNames)
    {
        if (name == n) return true;
    }
    return false;
}

bool IsPrimitiveKeyword(std::string_view name)
{
    static const char* const kKeywords[] = {
        "void", "char", "short", "int", "long", "float", "double",
        "signed", "unsigned", "_Bool", "bool"
    };
    for (const char* k : kKeywords)
    {
        if (name == k) return true;
    }
    return false;
}

bool IsStorageOrQualifier(std::string_view name)
{
    static const char* const kWords[] = {
        "const", "volatile", "restrict", "__restrict", "__restrict__",
        "static", "extern", "register", "auto", "inline", "__inline",
        "__inline__", "_Noreturn", "_Thread_local", "thread_local",
        "__extension__", "__cdecl", "__stdcall", "__fastcall", "__thiscall",
        "__vectorcall", "typedef"
    };
    for (const char* w : kWords)
    {
        if (name == w) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Analise lexica
// ---------------------------------------------------------------------------

enum class TokenKind
{
    Identifier,
    Number,
    String,
    Char,
    Punct,
    End
};

struct Token
{
    TokenKind Kind = TokenKind::End;
    std::string Text;
    std::uint32_t Line = 1;
    std::uint32_t Column = 1;
    std::size_t Offset = 0;
};

class CLexer
{
public:
    CLexer(std::string_view src, std::vector<std::string>& includes)
        : m_Src(src), m_Includes(includes)
    {
    }

    std::vector<Token> Tokenize()
    {
        std::vector<Token> tokens;
        std::size_t i = 0;
        std::uint32_t line = 1;
        std::uint32_t column = 1;
        bool atLineStart = true;

        auto advance = [&]() -> char
        {
            char c = m_Src[i++];
            if (c == '\n')
            {
                ++line;
                column = 1;
                atLineStart = true;
            }
            else
            {
                ++column;
                if (c != ' ' && c != '\t' && c != '\r')
                {
                    atLineStart = false;
                }
            }
            return c;
        };

        while (i < m_Src.size())
        {
            char c = m_Src[i];

            if (std::isspace(static_cast<unsigned char>(c)))
            {
                advance();
                continue;
            }

            // Comentario de linha
            if (c == '/' && i + 1 < m_Src.size() && m_Src[i + 1] == '/')
            {
                while (i < m_Src.size() && m_Src[i] != '\n')
                {
                    advance();
                }
                continue;
            }

            // Comentario de bloco
            if (c == '/' && i + 1 < m_Src.size() && m_Src[i + 1] == '*')
            {
                advance();
                advance();
                while (i < m_Src.size())
                {
                    if (m_Src[i] == '*' && i + 1 < m_Src.size() && m_Src[i + 1] == '/')
                    {
                        advance();
                        advance();
                        break;
                    }
                    advance();
                }
                continue;
            }

            // Diretiva do preprocessador: ignorada, mas #include e anotado.
            if (c == '#' && atLineStart)
            {
                std::string directive;
                while (i < m_Src.size())
                {
                    char ch = m_Src[i];
                    if (ch == '\\' && i + 1 < m_Src.size() &&
                        (m_Src[i + 1] == '\n' ||
                         (m_Src[i + 1] == '\r' && i + 2 < m_Src.size() && m_Src[i + 2] == '\n')))
                    {
                        directive.push_back(advance());
                        if (i < m_Src.size() && m_Src[i] == '\r') directive.push_back(advance());
                        if (i < m_Src.size() && m_Src[i] == '\n') directive.push_back(advance());
                        continue;
                    }
                    if (ch == '\n')
                    {
                        advance();
                        break;
                    }
                    directive.push_back(advance());
                }
                RecordInclude(directive);
                continue;
            }

            // Identificador / palavra-chave
            if (IsIdentifierStart(c))
            {
                Token tok;
                tok.Kind = TokenKind::Identifier;
                tok.Line = line;
                tok.Column = column;
                tok.Offset = i;
                while (i < m_Src.size() && IsIdentifierPart(m_Src[i]))
                {
                    tok.Text.push_back(advance());
                }
                tokens.push_back(std::move(tok));
                continue;
            }

            // Numero
            if (std::isdigit(static_cast<unsigned char>(c)) ||
                (c == '.' && i + 1 < m_Src.size() && std::isdigit(static_cast<unsigned char>(m_Src[i + 1]))))
            {
                Token tok;
                tok.Kind = TokenKind::Number;
                tok.Line = line;
                tok.Column = column;
                tok.Offset = i;
                while (i < m_Src.size())
                {
                    char ch = m_Src[i];
                    if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '.' || ch == '_')
                    {
                        tok.Text.push_back(advance());
                        continue;
                    }
                    if ((ch == '+' || ch == '-') && !tok.Text.empty() &&
                        (tok.Text.back() == 'e' || tok.Text.back() == 'E' ||
                         tok.Text.back() == 'p' || tok.Text.back() == 'P'))
                    {
                        tok.Text.push_back(advance());
                        continue;
                    }
                    break;
                }
                tokens.push_back(std::move(tok));
                continue;
            }

            // Literal de string ou caractere
            if (c == '"' || c == '\'')
            {
                char quote = c;
                Token tok;
                tok.Kind = (quote == '"') ? TokenKind::String : TokenKind::Char;
                tok.Line = line;
                tok.Column = column;
                tok.Offset = i;
                tok.Text.push_back(advance());
                while (i < m_Src.size())
                {
                    char ch = advance();
                    tok.Text.push_back(ch);
                    if (ch == '\\' && i < m_Src.size())
                    {
                        tok.Text.push_back(advance());
                        continue;
                    }
                    if (ch == quote) break;
                    if (ch == '\n') break;
                }
                tokens.push_back(std::move(tok));
                continue;
            }

            // Pontuacao
            Token tok;
            tok.Kind = TokenKind::Punct;
            tok.Line = line;
            tok.Column = column;
            tok.Offset = i;
            if (c == '.' && i + 2 < m_Src.size() && m_Src[i + 1] == '.' && m_Src[i + 2] == '.')
            {
                tok.Text = "...";
                advance();
                advance();
                advance();
            }
            else
            {
                tok.Text.push_back(advance());
            }
            tokens.push_back(std::move(tok));
        }

        Token end;
        end.Kind = TokenKind::End;
        end.Line = line;
        end.Column = column;
        end.Offset = i;
        tokens.push_back(std::move(end));
        return tokens;
    }

private:
    void RecordInclude(const std::string& directive)
    {
        std::size_t pos = 0;
        while (pos < directive.size() &&
               (directive[pos] == '#' || directive[pos] == ' ' || directive[pos] == '\t'))
        {
            ++pos;
        }
        const std::string keyword = "include";
        if (directive.compare(pos, keyword.size(), keyword) != 0)
        {
            return;
        }
        pos += keyword.size();
        while (pos < directive.size() && (directive[pos] == ' ' || directive[pos] == '\t'))
        {
            ++pos;
        }
        if (pos >= directive.size()) return;
        char open = directive[pos];
        char close = 0;
        if (open == '"') close = '"';
        else if (open == '<') close = '>';
        else return;
        std::size_t end = directive.find(close, pos + 1);
        if (end == std::string::npos) return;
        m_Includes.push_back(directive.substr(pos + 1, end - pos - 1));
    }

    std::string_view m_Src;
    std::vector<std::string>& m_Includes;
};

// ---------------------------------------------------------------------------
// Analise sintatica
// ---------------------------------------------------------------------------

struct Parameter
{
    std::string Type;
    std::string Name;
};

struct Declarator
{
    std::string Name;
    SourceLocation Location;
    std::uint32_t PointerDepth = 0;
    bool HasParams = false;
    bool IsVariadic = false;
    bool IsFunctionPointer = false;
    bool IsArray = false;
    std::vector<Parameter> Params;
};

struct DeclSpecs
{
    std::string BaseType;
    bool IsTypedef = false;
    bool SawAny = false;
    std::optional<TranslatedStruct> PendingStruct;
    std::optional<TranslatedEnum> PendingEnum;
};

class CParser
{
public:
    CParser(std::vector<Token> tokens, std::string fileName, TranslationResult& result)
        : m_Tokens(std::move(tokens)), m_FileName(std::move(fileName)), m_Result(result)
    {
    }

    void Parse()
    {
        ParseDeclarations(false);
    }

private:
    const Token& Cur() const { return m_Tokens[m_Index]; }
    const Token& Peek(std::size_t n) const
    {
        std::size_t idx = m_Index + n;
        if (idx >= m_Tokens.size()) idx = m_Tokens.size() - 1;
        return m_Tokens[idx];
    }
    bool IsEnd() const { return Cur().Kind == TokenKind::End; }
    bool Is(std::string_view text) const { return Cur().Text == text; }
    bool IsIdentifier() const { return Cur().Kind == TokenKind::Identifier; }

    bool Accept(std::string_view text)
    {
        if (Is(text))
        {
            ++m_Index;
            return true;
        }
        return false;
    }

    const Token& Advance()
    {
        const Token& tok = Cur();
        if (!IsEnd()) ++m_Index;
        return tok;
    }

    SourceLocation MakeLocation(const Token& tok) const
    {
        SourceLocation loc;
        loc.File = m_FileName;
        loc.Line = tok.Line;
        loc.Column = tok.Column;
        loc.Offset = tok.Offset;
        loc.Length = static_cast<std::uint32_t>(tok.Text.size());
        return loc;
    }

    void SkipBalanced(std::string_view open, std::string_view close)
    {
        if (!Accept(open)) return;
        int depth = 1;
        while (!IsEnd() && depth > 0)
        {
            if (Is(open))
            {
                ++depth;
                ++m_Index;
            }
            else if (Is(close))
            {
                --depth;
                ++m_Index;
            }
            else
            {
                ++m_Index;
            }
        }
    }

    void SkipAttribute()
    {
        Advance();
        if (Is("("))
        {
            SkipBalanced("(", ")");
        }
    }

    bool IsAttributeStart() const
    {
        return Is("__attribute__") || Is("__attribute") ||
               Is("__declspec") || Is("_Alignas");
    }

    bool IsDeclaratorQualifier() const
    {
        return Is("const") || Is("volatile") || Is("restrict") ||
               Is("__restrict") || Is("__restrict__") ||
               Is("__cdecl") || Is("__stdcall") || Is("__fastcall") ||
               Is("__thiscall") || Is("__vectorcall");
    }

    void SkipDeclaratorQualifiers()
    {
        while (!IsEnd())
        {
            if (IsAttributeStart())
            {
                SkipAttribute();
                continue;
            }
            if (IsDeclaratorQualifier())
            {
                Advance();
                continue;
            }
            break;
        }
    }

    std::string JoinWords(const std::vector<std::string>& words) const
    {
        std::string out;
        for (std::size_t i = 0; i < words.size(); ++i)
        {
            if (i > 0) out.push_back(' ');
            out += words[i];
        }
        return out;
    }

    DeclSpecs ParseSpecifiers()
    {
        DeclSpecs spec;
        std::vector<std::string> words;
        bool hasType = false;
        bool baseOverride = false;

        while (!IsEnd())
        {
            if (IsAttributeStart())
            {
                SkipAttribute();
                spec.SawAny = true;
                continue;
            }

            if (Is("typedef"))
            {
                spec.IsTypedef = true;
                spec.SawAny = true;
                Advance();
                continue;
            }

            if (IsStorageOrQualifier(Cur().Text))
            {
                spec.SawAny = true;
                Advance();
                continue;
            }

            if (Is("struct") || Is("union") || Is("enum"))
            {
                std::string kw = Cur().Text;
                Token kwTok = Cur();
                Advance();
                std::string tag;
                if (IsIdentifier() && !IsAttributeStart() &&
                    !IsStorageOrQualifier(Cur().Text))
                {
                    tag = Cur().Text;
                    Advance();
                }

                if (Is("{"))
                {
                    if (kw == "enum")
                    {
                        TranslatedEnum e = ParseEnumBody(tag, MakeLocation(kwTok));
                        spec.PendingEnum = std::move(e);
                    }
                    else
                    {
                        TranslatedStruct s = ParseStructBody(tag, MakeLocation(kwTok));
                        spec.PendingStruct = std::move(s);
                    }
                }

                spec.BaseType = kw + (tag.empty() ? "" : " " + tag);
                baseOverride = true;
                hasType = true;
                spec.SawAny = true;
                continue;
            }

            if (IsIdentifier())
            {
                const std::string& text = Cur().Text;
                if (IsPrimitiveKeyword(text))
                {
                    words.push_back(text);
                    Advance();
                    hasType = true;
                    spec.SawAny = true;
                    continue;
                }
                if (!hasType && IsKnownTypeName(text))
                {
                    words.push_back(text);
                    Advance();
                    hasType = true;
                    spec.SawAny = true;
                    continue;
                }
                if (!hasType)
                {
                    // Nome de typedef desconhecido: tratado como tipo base.
                    words.push_back(text);
                    Advance();
                    hasType = true;
                    spec.SawAny = true;
                    continue;
                }
                // Identificador apos o tipo: inicio do declarador.
                break;
            }

            break;
        }

        if (!baseOverride)
        {
            spec.BaseType = JoinWords(words);
        }
        return spec;
    }

    TranslatedStruct ParseStructBody(
        const std::string& tag,
        const SourceLocation& location)
    {
        TranslatedStruct resultStruct;
        resultStruct.Name = tag;
        resultStruct.Location = location;
        auto& fields = resultStruct.Fields;
        if (!Accept("{"))
        {
            return resultStruct;
        }

        while (!IsEnd() && !Is("}"))
        {
            if (Accept(";"))
            {
                continue;
            }
            std::size_t before = m_Index;
            DeclSpecs fieldSpec = ParseSpecifiers();
            if (m_Index == before)
            {
                Advance();
                continue;
            }
            if (Accept(";"))
            {
                continue;
            }
            if (Is("}"))
            {
                break;
            }

            while (!IsEnd() && !Is("}"))
            {
                std::size_t declBefore = m_Index;
                Declarator fieldDecl = ParseDeclarator();
                if (m_Index == declBefore)
                {
                    break;
                }
                if (!fieldDecl.Name.empty())
                {
                    std::string fieldType = CombineType(fieldSpec, fieldDecl, false);
                    if (fieldDecl.IsArray && !fieldType.empty() && fieldType.back() != '*')
                    {
                        fieldType.push_back('*');
                    }
                    fields.emplace_back(fieldDecl.Name, fieldType);
                }
                if (Accept(":"))
                {
                    int depth = 0;
                    while (!IsEnd())
                    {
                        if (Is("(") || Is("[") || Is("{")) ++depth;
                        else if (Is(")") || Is("]") || Is("}")) --depth;
                        if (depth <= 0 && (Is(",") || Is(";") || Is("}")))
                        {
                            break;
                        }
                        Advance();
                    }
                }
                if (Accept(","))
                {
                    continue;
                }
                break;
            }

            if (Accept(";"))
            {
                continue;
            }
            if (Is("}"))
            {
                break;
            }
            if (m_Index == before)
            {
                Advance();
            }
        }
        Accept("}");
        return resultStruct;
    }

    TranslatedEnum ParseEnumBody(const std::string& name, const SourceLocation& location)
    {
        TranslatedEnum result;
        result.Name = name;
        result.Location = location;
        if (!Accept("{"))
        {
            return result;
        }

        while (!IsEnd() && !Is("}"))
        {
            if (Accept(","))
            {
                continue;
            }
            if (!IsIdentifier())
            {
                Advance();
                continue;
            }
            std::string elemName = Cur().Text;
            Advance();
            std::optional<std::int64_t> value;
            if (Accept("="))
            {
                std::vector<std::string> exprTokens;
                int depth = 0;
                while (!IsEnd())
                {
                    if (Is("(") || Is("[") || Is("{")) ++depth;
                    else if (Is(")") || Is("]") || Is("}")) --depth;
                    if (depth <= 0 && (Is(",") || Is("}")))
                    {
                        break;
                    }
                    exprTokens.push_back(Cur().Text);
                    Advance();
                }
                if (exprTokens.size() == 1)
                {
                    char* endPtr = nullptr;
                    long long parsed = std::strtoll(exprTokens[0].c_str(), &endPtr, 0);
                    if (endPtr && *endPtr == '\0')
                    {
                        value = static_cast<std::int64_t>(parsed);
                    }
                }
            }
            result.Elements.emplace_back(elemName, value);
            if (Accept(","))
            {
                continue;
            }
        }
        Accept("}");
        return result;
    }

    std::string CombineType(const DeclSpecs& spec, const Declarator& decl, bool paramArray) const
    {
        std::string type = spec.BaseType;
        if (type.empty())
        {
            type = "int";
        }
        for (std::uint32_t i = 0; i < decl.PointerDepth; ++i)
        {
            type.push_back('*');
        }
        if (paramArray && decl.IsArray && (type.empty() || type.back() != '*'))
        {
            type.push_back('*');
        }
        return type;
    }

    std::vector<Parameter> ParseParameters(bool* outVariadic = nullptr)
    {
        if (outVariadic) *outVariadic = false;
        std::vector<Parameter> params;
        if (!Accept("("))
        {
            return params;
        }
        if (Accept(")")) return params;

        while (!IsEnd() && !Is(")"))
        {
            if (Is("..."))
            {
                if (outVariadic) *outVariadic = true;
                Advance();
                Accept(",");
                continue;
            }
            if (Is("void") && Peek(1).Text == ")")
            {
                Advance();
                break;
            }

            std::size_t before = m_Index;
            DeclSpecs paramSpec = ParseSpecifiers();
            Declarator paramDecl = ParseDeclarator();
            if (m_Index == before)
            {
                Advance();
                if (Accept(",")) continue;
                continue;
            }

            if (!(paramSpec.BaseType == "void" && paramDecl.Name.empty()))
            {
                Parameter param;
                param.Type = CombineType(paramSpec, paramDecl, true);
                param.Name = paramDecl.Name;
                params.push_back(std::move(param));
            }

            if (Accept(","))
            {
                continue;
            }
            break;
        }
        Accept(")");
        return params;
    }

    Declarator ParseDeclaratorSuffix(Declarator decl)
    {
        while (!IsEnd())
        {
            if (Is("("))
            {
                decl.HasParams = true;
                bool isVar = false;
                decl.Params = ParseParameters(&isVar);
                decl.IsVariadic = isVar;
                continue;
            }
            if (Is("["))
            {
                decl.IsArray = true;
                SkipBalanced("[", "]");
                continue;
            }
            break;
        }
        return decl;
    }

    Declarator ParseDeclarator()
    {
        Declarator decl;

        while (!IsEnd())
        {
            if (Accept("*"))
            {
                ++decl.PointerDepth;
                SkipDeclaratorQualifiers();
                continue;
            }
            if (IsAttributeStart())
            {
                SkipAttribute();
                continue;
            }
            if (IsDeclaratorQualifier())
            {
                Advance();
                continue;
            }
            break;
        }

        if (Is("(") && (Peek(1).Text == "*" || Peek(1).Text == "(" || Peek(1).Text == "&"))
        {
            Advance(); // '('
            Declarator inner = ParseDeclarator();
            Accept(")");
            inner.PointerDepth += decl.PointerDepth;
            decl = std::move(inner);
            decl = ParseDeclaratorSuffix(std::move(decl));
            decl.IsFunctionPointer = true;
            return decl;
        }

        if (IsIdentifier())
        {
            decl.Name = Cur().Text;
            decl.Location = MakeLocation(Cur());
            Advance();
        }

        return ParseDeclaratorSuffix(std::move(decl));
    }

    void SkipInitializer()
    {
        int depth = 0;
        while (!IsEnd())
        {
            if (Is("(") || Is("[") || Is("{"))
            {
                ++depth;
                Advance();
                continue;
            }
            if (Is(")") || Is("]") || Is("}"))
            {
                if (depth == 0) break;
                --depth;
                Advance();
                continue;
            }
            if (depth == 0 && (Is(",") || Is(";")))
            {
                break;
            }
            Advance();
        }
    }

    void PushPending(DeclSpecs& spec, bool& pushed)
    {
        if (pushed) return;
        if (spec.PendingStruct)
        {
            if (!spec.PendingStruct->Name.empty())
            {
                m_Result.Structs.push_back(std::move(*spec.PendingStruct));
            }
            spec.PendingStruct.reset();
            pushed = true;
        }
        if (spec.PendingEnum)
        {
            if (!spec.PendingEnum->Name.empty())
            {
                m_Result.Enums.push_back(std::move(*spec.PendingEnum));
            }
            spec.PendingEnum.reset();
            pushed = true;
        }
    }

    void ParseDeclaration()
    {
        std::size_t declStart = m_Index;
        DeclSpecs spec = ParseSpecifiers();
        if (m_Index == declStart)
        {
            if (Is("{"))
            {
                SkipBalanced("{", "}");
            }
            else
            {
                Advance();
                int depth = 0;
                while (!IsEnd())
                {
                    if (Is("(") || Is("[") || Is("{"))
                    {
                        ++depth;
                    }
                    else if (Is(")") || Is("]") || Is("}"))
                    {
                        if (depth == 0) break;
                        --depth;
                    }
                    else if (depth == 0 && Is(";"))
                    {
                        Advance();
                        break;
                    }
                    Advance();
                }
            }
            return;
        }

        bool pendingPushed = false;
        if (Accept(";"))
        {
            PushPending(spec, pendingPushed);
            return;
        }

        while (!IsEnd())
        {
            std::size_t beforeDecl = m_Index;
            Declarator decl = ParseDeclarator();
            if (m_Index == beforeDecl)
            {
                if (Is("{"))
                {
                    SkipBalanced("{", "}");
                }
                else if (!IsEnd() && !Is(";"))
                {
                    Advance();
                }
                if (Accept(";")) break;
                continue;
            }

            bool isFunction = decl.HasParams && !decl.IsFunctionPointer && !decl.IsArray;

            if (spec.IsTypedef && !decl.Name.empty())
            {
                std::string targetType;
                if (spec.PendingStruct)
                {
                    if (spec.PendingStruct->Name.empty())
                    {
                        spec.PendingStruct->Name = decl.Name;
                    }
                    targetType = "struct " + spec.PendingStruct->Name;
                }
                else if (spec.PendingEnum)
                {
                    if (spec.PendingEnum->Name.empty())
                    {
                        spec.PendingEnum->Name = decl.Name;
                    }
                    targetType = "enum " + spec.PendingEnum->Name;
                }
                else
                {
                    targetType = CombineType(spec, decl, false);
                }
                TranslatedTypedef td;
                td.Alias = decl.Name;
                td.TargetType = targetType;
                td.Location = decl.Location;
                m_Result.Typedefs.push_back(std::move(td));
                PushPending(spec, pendingPushed);
            }
            else if (isFunction && !decl.Name.empty())
            {
                PushPending(spec, pendingPushed);
                TranslatedFunction fn;
                fn.Name = decl.Name;
                fn.ReturnType = CombineType(spec, decl, false);
                fn.IsVariadic = decl.IsVariadic;
                fn.Location = decl.Location;
                for (const auto& p : decl.Params)
                {
                    fn.ParameterTypes.push_back(p.Type);
                    fn.ParameterNames.push_back(p.Name);
                }
                m_Result.Functions.push_back(std::move(fn));

                if (Is("{"))
                {
                    SkipBalanced("{", "}");
                    if (!pendingPushed) PushPending(spec, pendingPushed);
                    return;
                }
            }
            else
            {
                PushPending(spec, pendingPushed);
            }

            if (Accept("="))
            {
                SkipInitializer();
            }

            if (Accept(","))
            {
                continue;
            }
            if (Accept(";"))
            {
                break;
            }
            if (Is("{"))
            {
                SkipBalanced("{", "}");
                Accept(";");
                break;
            }
            if (!pendingPushed)
            {
                PushPending(spec, pendingPushed);
            }
            break;
        }

        if (!pendingPushed)
        {
            PushPending(spec, pendingPushed);
        }
    }

    void ParseDeclarations(bool stopAtBrace)
    {
        while (!IsEnd())
        {
            if (Is("}"))
            {
                if (stopAtBrace) return;
                Advance();
                continue;
            }
            if (Is(";"))
            {
                Advance();
                continue;
            }
            if (Is("extern") && Peek(1).Kind == TokenKind::String)
            {
                Advance(); // extern
                Advance(); // "C"
                if (Is("{"))
                {
                    Advance(); // {
                    ParseDeclarations(true);
                    Accept("}");
                }
                continue;
            }

            std::size_t before = m_Index;
            ParseDeclaration();
            if (m_Index == before)
            {
                Advance();
            }
        }
    }

    std::vector<Token> m_Tokens;
    std::string m_FileName;
    TranslationResult& m_Result;
    std::size_t m_Index = 0;
};

// ---------------------------------------------------------------------------
// Mapeamento de tipos C -> Emux
// ---------------------------------------------------------------------------

std::optional<std::string> MapPrimitiveBase(const std::string& base)
{
    if (base == "void") return "%VOID%";
    if (base == "_Bool" || base == "bool") return "u1";
    if (base == "float") return "f32";
    if (base == "double") return "f64";
    if (base == "size_t") return "u64";
    if (base == "ssize_t" || base == "ptrdiff_t") return "i64";
    if (base == "intptr_t") return "i64";
    if (base == "uintptr_t") return "u64";
    if (base == "int8_t" || base == "__int8") return "i8";
    if (base == "uint8_t") return "u8";
    if (base == "int16_t" || base == "__int16") return "i16";
    if (base == "uint16_t") return "u16";
    if (base == "int32_t" || base == "__int32") return "i32";
    if (base == "uint32_t") return "u32";
    if (base == "int64_t" || base == "__int64") return "i64";
    if (base == "uint64_t") return "u64";
    if (base == "va_list" || base == "__builtin_va_list" || base == "__gnuc_va_list") return "u8*";
    // Aliases Win32 opacos/comuns (evita fallback silencioso para u64 com aviso).
    if (base == "PVOID" || base == "LPVOID" || base == "LPCVOID" ||
        base == "HANDLE" || base == "HWND" || base == "HDC" ||
        base == "HINSTANCE" || base == "HMODULE" || base == "HBITMAP" ||
        base == "HBRUSH" || base == "HFONT" || base == "HPEN" ||
        base == "HICON" || base == "HCURSOR" || base == "HRGN" ||
        base == "HMENU" || base == "PCONTEXT" || base == "LPCONTEXT")
    {
        return "u8*";
    }
    if (base == "LARGE_INTEGER") return "i64";
    if (base == "ULARGE_INTEGER") return "u64";

    std::istringstream iss(base);
    std::string word;
    bool isUnsigned = false;
    bool sawChar = false;
    bool sawShort = false;
    bool sawLong = false;
    bool sawFloat = false;
    bool sawDouble = false;
    bool sawInt = false;
    bool sawVoid = false;
    bool sawOther = false;

    while (iss >> word)
    {
        if (word == "unsigned") isUnsigned = true;
        else if (word == "signed") { /* default */ }
        else if (word == "char") sawChar = true;
        else if (word == "short") sawShort = true;
        else if (word == "long") sawLong = true;
        else if (word == "float") sawFloat = true;
        else if (word == "double") sawDouble = true;
        else if (word == "int") sawInt = true;
        else if (word == "void") sawVoid = true;
        else sawOther = true;
    }

    if (sawOther) return std::nullopt;
    if (sawVoid)
    {
        return "%VOID%";
    }
    if (sawFloat) return "f32";
    if (sawDouble) return "f64";
    if (sawChar) return isUnsigned ? "u8" : "i8";
    if (sawShort) return isUnsigned ? "u16" : "i16";
    if (sawLong) return isUnsigned ? "u64" : "i64";
    if (sawInt || isUnsigned)
    {
        return isUnsigned ? "u32" : "i32";
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// CTranslator
// ---------------------------------------------------------------------------

} // namespace

CTranslator::CTranslator()
{
}

std::string CTranslator::LanguageName() const
{
    return "C";
}

std::vector<std::string> CTranslator::FileExtensions() const
{
    return { ".c", ".h" };
}

std::optional<TranslationResult> CTranslator::Translate(
    const std::filesystem::path& sourcePath,
    std::string* outError)
{
    std::ifstream file(sourcePath, std::ios::in | std::ios::binary);
    if (!file)
    {
        if (outError) *outError = "Nao foi possivel abrir o arquivo: " + sourcePath.string();
        return std::nullopt;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();

    auto result = TranslateString(buffer.str(), sourcePath.filename().string(), outError);
    if (result)
    {
        result->SourcePath = sourcePath;
    }
    return result;
}

std::optional<TranslationResult> CTranslator::TranslateString(
    std::string_view sourceContent,
    std::string_view sourceName,
    std::string* outError)
{
    (void)outError;

    TranslationResult result;
    result.SourceName = std::string(sourceName);

    std::vector<std::string> includes;
    CLexer lexer(sourceContent, includes);
    std::vector<Token> tokens = lexer.Tokenize();
    result.Includes = std::move(includes);

    CParser parser(std::move(tokens), result.SourceName, result);
    parser.Parse();
    return result;
}

std::optional<std::string> CTranslator::MapTypeToEmux(std::string_view sourceType) const
{
    std::string t = Trim(sourceType);
    if (t.empty()) return std::nullopt;

    int pointers = 0;
    while (!t.empty() && t.back() == '*')
    {
        ++pointers;
        t.pop_back();
        t = Trim(t);
    }

    // Remove qualificadores que possam restar no tipo base.
    std::istringstream iss(t);
    std::string word;
    std::vector<std::string> words;
    while (iss >> word)
    {
        if (word == "const" || word == "volatile" || word == "restrict" ||
            word == "__restrict" || word == "__restrict__")
        {
            continue;
        }
        words.push_back(word);
    }
    if (words.empty())
    {
        return std::nullopt;
    }

    std::string base;
    for (std::size_t i = 0; i < words.size(); ++i)
    {
        if (i > 0) base.push_back(' ');
        base += words[i];
    }

    auto mapped = MapPrimitiveBase(base);
    if (!mapped)
    {
        if (pointers > 0)
        {
            return std::string("u8") + std::string(static_cast<std::size_t>(pointers), '*');
        }
        return std::nullopt;
    }

    if (*mapped == "%VOID%")
    {
        if (pointers > 0)
        {
            return std::string("u8") + std::string(static_cast<std::size_t>(pointers), '*');
        }
        return std::string("void");
    }

    return *mapped + std::string(static_cast<std::size_t>(pointers), '*');
}

bool CTranslator::IsAvailable() const
{
    return true;
}

} // namespace Emux
