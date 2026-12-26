#include "Emux/Compiler/Semantic/TypeExpressionParser.hpp"

#include <cctype>
#include <charconv>
#include <cstdint>
#include <string>

namespace Emux
{

namespace
{

constexpr std::size_t npos = std::string_view::npos;

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    {
        text.remove_suffix(1);
    }
    return text;
}

bool IsIdentifierChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

bool EqualsIgnoreCase(std::string_view left, std::string_view right)
{
    if (left.size() != right.size())
    {
        return false;
    }

    for (std::size_t i = 0; i < left.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(left[i])) !=
            std::tolower(static_cast<unsigned char>(right[i])))
        {
            return false;
        }
    }
    return true;
}

// Avanca um literal entre aspas, respeitando escapes. Deixa o indice depois
// da aspa de fecho (ou no fim, se nao fechar).
void SkipQuoted(std::string_view text, std::size_t& index)
{
    const char quote = text[index++];
    while (index < text.size())
    {
        if (text[index] == '\\' && index + 1 < text.size())
        {
            index += 2;
            continue;
        }
        if (text[index] == quote)
        {
            ++index;
            return;
        }
        ++index;
    }
}

// Procura o primeiro token ao nivel zero de parenteses/colchetes/chaves,
// ignorando literais entre aspas. `match` recebe o indice e devolve o numero
// de caracteres consumidos (0 quando nao corresponde).
template <typename Match>
std::size_t FindTopLevel(std::string_view text, Match match)
{
    int depth = 0;
    for (std::size_t i = 0; i < text.size();)
    {
        const char c = text[i];
        if (c == '"' || c == '\'')
        {
            SkipQuoted(text, i);
            continue;
        }
        if (c == '(' || c == '[' || c == '{')
        {
            ++depth;
            ++i;
            continue;
        }
        if (c == ')' || c == ']' || c == '}')
        {
            if (depth > 0) --depth;
            ++i;
            continue;
        }

        if (depth == 0)
        {
            if (const std::size_t length = match(i); length != 0)
            {
                return i;
            }
        }
        ++i;
    }

    return npos;
}

std::size_t FindTopLevelOperator(std::string_view text, std::string_view op)
{
    return FindTopLevel(text, [&](std::size_t i) -> std::size_t
    {
        return text.substr(i, op.size()) == op ? op.size() : 0;
    });
}

std::size_t FindTopLevelWord(std::string_view text, std::string_view word)
{
    return FindTopLevel(text, [&](std::size_t i) -> std::size_t
    {
        if (text.substr(i, word.size()) != word)
        {
            return 0;
        }
        if (i > 0 && IsIdentifierChar(text[i - 1]))
        {
            return 0;
        }
        const std::size_t after = i + word.size();
        if (after < text.size() && IsIdentifierChar(text[after]))
        {
            return 0;
        }
        return word.size();
    });
}

std::size_t FindTopLevelChar(std::string_view text, char wanted)
{
    return FindTopLevel(text, [&](std::size_t i) -> std::size_t
    {
        return text[i] == wanted ? 1 : 0;
    });
}

// Primeira comparacao ao nivel zero. Usada para o constrangimento implicito
// `T > 32`, que produz T quando verdadeiro e fica desconhecido quando falso.
std::size_t FindTopLevelComparison(std::string_view text)
{
    for (const std::string_view op : { ">=", "<=", "==", "!=", ">", "<" })
    {
        if (const std::size_t position = FindTopLevelOperator(text, op); position != npos)
        {
            return position;
        }
    }

    return npos;
}

// ':' que fecha o '?' da posicao `question`, contando ternarios aninhados e
// sem confundir com '::' de nomes qualificados.
std::size_t FindTernaryColon(std::string_view text, std::size_t question)
{
    int depth = 0;
    int nested = 1;

    for (std::size_t i = question + 1; i < text.size();)
    {
        const char c = text[i];
        if (c == '"' || c == '\'')
        {
            SkipQuoted(text, i);
            continue;
        }
        if (c == '(' || c == '[' || c == '{')
        {
            ++depth;
            ++i;
            continue;
        }
        if (c == ')' || c == ']' || c == '}')
        {
            if (depth > 0) --depth;
            ++i;
            continue;
        }

        if (depth == 0)
        {
            if (c == '?')
            {
                ++nested;
            }
            else if (c == ':')
            {
                const bool partOfScope = (i + 1 < text.size() && text[i + 1] == ':') ||
                    (i > 0 && text[i - 1] == ':');
                if (!partOfScope)
                {
                    if (--nested == 0)
                    {
                        return i;
                    }
                }
            }
        }
        ++i;
    }

    return npos;
}

bool IsAnyWidthClass(char letter)
{
    switch (letter)
    {
        case 'u': case 'U':
        case 'i': case 'I':
        case 'f': case 'F':
        case 'q': case 'Q':
        case 'b': case 'B':
            return true;
        default:
            return false;
    }
}

// i(auto), u(auto), f(auto), q(auto), b(auto): a letra define a classe e
// "auto" a largura livre. Cada ocorrencia recebe um AnyWidth; o
// SemanticAnalyzer atribui um SourceLocation como ID unico no ponto de uso.
bool TryParseAnyWidth(std::string_view text, TypeExpression& out)
{
    if (text.size() < 7 || !IsAnyWidthClass(text[0]) || text[1] != '(' ||
        text.back() != ')')
    {
        return false;
    }

    const std::string_view inner = Trim(text.substr(2, text.size() - 3));
    if (!EqualsIgnoreCase(inner, "auto"))
    {
        return false;
    }

    out = TypeExpression::MakeAnyWidth(std::string(1, text[0]));
    return true;
}

bool ParseCount(std::string_view text, std::uint32_t& out)
{
    std::uint64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        value == 0 || value > UINT32_MAX)
    {
        return false;
    }

    out = static_cast<std::uint32_t>(value);
    return true;
}

// Propaga (auto) recursivamente pela expressao de tipo:
//   (i || u)(auto) -> i(auto) || u(auto)
//   (cond ? i : u)(auto) -> cond ? i(auto) : u(auto)
//   (i || u)[2](auto) -> (i(auto) || u(auto))[2]
TypeExpression ApplyAutoWidth(TypeExpression expr)
{
    if (expr.Kind == TypeExpressionKind::Name &&
        expr.Text.size() == 1 &&
        IsAnyWidthClass(expr.Text[0]))
    {
        return TypeExpression::MakeAnyWidth(expr.Text);
    }
    if (expr.Kind == TypeExpressionKind::Alternate && expr.Left && expr.Right)
    {
        return TypeExpression::MakeAlternate(
            ApplyAutoWidth(*expr.Left),
            ApplyAutoWidth(*expr.Right));
    }
    if (expr.Kind == TypeExpressionKind::Conditional && expr.Left && expr.Right)
    {
        return TypeExpression::MakeConditional(
            expr.Text,
            ApplyAutoWidth(*expr.Left),
            ApplyAutoWidth(*expr.Right));
    }
    if (expr.Kind == TypeExpressionKind::Where && expr.Left)
    {
        return TypeExpression::MakeWhere(ApplyAutoWidth(*expr.Left), expr.Text);
    }
    if (expr.Kind == TypeExpressionKind::Pointer && expr.Left)
    {
        return TypeExpression::MakePointer(ApplyAutoWidth(*expr.Left));
    }
    if (expr.Kind == TypeExpressionKind::Array && expr.Left)
    {
        return TypeExpression::MakeArray(
            ApplyAutoWidth(*expr.Left), expr.Text, expr.ArrayCount, expr.ArrayKind);
    }
    return expr;
}

// Encontra o '[' que fecha o ']' na ultima posicao, contando profundidade de
// colchetes e ignorando literais entre aspas.
std::size_t FindMatchingOpenBracket(std::string_view text)
{
    int depth = 0;
    for (std::size_t i = text.size(); i > 0; --i)
    {
        const char c = text[i - 1];
        if (c == ']')
        {
            ++depth;
        }
        else if (c == '[')
        {
            --depth;
            if (depth == 0)
            {
                return i - 1;
            }
        }
    }
    return npos;
}

} // namespace

TypeExpression TypeExpressionParser::Parse(std::string_view text)
{
    text = Trim(text);
    while (text.size() >= 2 && text.front() == '(' && text.back() == ')')
    {
        int depth = 0;
        bool wrapsAll = true;
        for (std::size_t i = 0; i + 1 < text.size(); ++i)
        {
            const char c = text[i];
            if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}')
            {
                --depth;
                if (depth == 0)
                {
                    wrapsAll = false;
                    break;
                }
            }
        }
        if (!wrapsAll) break;
        text = Trim(text.substr(1, text.size() - 2));
    }
    if (text.empty())
    {
        return TypeExpression::MakeName({});
    }

    // where tem a precedencia mais baixa: aplica-se ao tipo a esquerda.
    if (const std::size_t where = FindTopLevelWord(text, "where"); where != npos)
    {
        return TypeExpression::MakeWhere(
            Parse(text.substr(0, where)),
            std::string(Trim(text.substr(where + 5))));
    }

    // A || B: decisao em tempo de compilacao, associativa a esquerda.
    if (const std::size_t alternate = FindTopLevelOperator(text, "||"); alternate != npos)
    {
        return TypeExpression::MakeAlternate(
            Parse(text.substr(0, alternate)),
            Parse(text.substr(alternate + 2)));
    }

    // cond ? A : B
    if (const std::size_t question = FindTopLevelChar(text, '?'); question != npos)
    {
        const std::size_t colon = FindTernaryColon(text, question);
        if (colon != npos)
        {
            return TypeExpression::MakeConditional(
                std::string(Trim(text.substr(0, question))),
                Parse(text.substr(question + 1, colon - question - 1)),
                Parse(text.substr(colon + 1)));
        }
    }

    // Ponteiro de funcao: ^(param1, param2, ...) retorno
    // Tem precedencia menor que os sufixos '*' e '[...]', por isso:
    //   ^(i32, i32) i32[2]   -> ponteiro de funcao que retorna i32[2]
    //   (^(i32, i32) i32)[2] -> array de 2 ponteiros de funcao
    if (text.front() == '^')
    {
        std::string_view rest = Trim(text.substr(1));
        if (!rest.empty() && rest.front() == '(')
        {
            std::vector<TypeExpression> params;
            int depth = 0;
            std::size_t argStart = 1;
            std::size_t closeParen = npos;

            for (std::size_t i = 1; i < rest.size(); ++i)
            {
                const char c = rest[i];
                if (c == '(' || c == '[' || c == '{')
                {
                    ++depth;
                }
                else if (c == ')' || c == ']' || c == '}')
                {
                    if (c == ')' && depth == 0)
                    {
                        closeParen = i;
                        break;
                    }
                    if (depth > 0) --depth;
                }
                else if (c == ',' && depth == 0)
                {
                    const std::string_view argText = Trim(rest.substr(argStart, i - argStart));
                    if (!argText.empty())
                    {
                        params.push_back(Parse(argText));
                    }
                    argStart = i + 1;
                }
            }

            if (closeParen != npos)
            {
                const std::string_view lastArg = Trim(rest.substr(argStart, closeParen - argStart));
                if (!lastArg.empty())
                {
                    params.push_back(Parse(lastArg));
                }
                const std::string_view retText = Trim(rest.substr(closeParen + 1));
                if (!retText.empty())
                {
                    return TypeExpression::MakeFunctionPointer(
                        std::move(params), Parse(retText));
                }
            }
        }
    }

    // Sufixos de ponteiro/array antes do tipo generico para aceitar
    // atomic<T>*, future<atomic<T>>[N], (i32 || u32)[...], auto[...], etc.
    // <expr>*
    if (text.back() == '*')
    {
        return TypeExpression::MakePointer(Parse(text.substr(0, text.size() - 1)));
    }

    // <expr>[N], <expr>[expr], <expr>[auto] ou <expr>[...]
    if (text.back() == ']')
    {
        const std::size_t bracket = FindMatchingOpenBracket(text);
        if (bracket != npos && bracket > 0)
        {
            const std::string_view sizeText = Trim(
                text.substr(bracket + 1, text.size() - bracket - 2));
            TypeExpression element = Parse(text.substr(0, bracket));
            if (sizeText == "...")
            {
                return TypeExpression::MakeArray(
                    std::move(element), "...", 0, ArraySizeKind::Variadic);
            }
            if (EqualsIgnoreCase(sizeText, "auto"))
            {
                return TypeExpression::MakeArray(
                    std::move(element), "auto", 0, ArraySizeKind::Auto);
            }
            std::uint32_t count = 0;
            if (!sizeText.empty() && ParseCount(sizeText, count))
            {
                return TypeExpression::MakeArray(
                    std::move(element), {}, count, ArraySizeKind::Fixed);
            }
            return TypeExpression::MakeArray(
                std::move(element), std::string(sizeText), 0, ArraySizeKind::Expr);
        }
    }

    // Tipo generico: Nome<Arg1, Arg2, ...>  (ex: atomic<i32>, future<T>)
    if (text.size() > 2)
    {
        const std::size_t lt = text.find('<');
        if (lt != npos && text.back() == '>')
        {
            int angleDepth = 0;
            int parenDepth = 0;
            bool topLevel = true;
            for (std::size_t i = lt; i < text.size(); ++i)
            {
                const char c = text[i];
                if (c == '(' || c == '[' || c == '{') ++parenDepth;
                else if (c == ')' || c == ']' || c == '}') { if (parenDepth > 0) --parenDepth; }
                else if (parenDepth == 0 && c == '<') ++angleDepth;
                else if (parenDepth == 0 && c == '>')
                {
                    --angleDepth;
                    if (angleDepth == 0 && i + 1 < text.size())
                    {
                        topLevel = false;
                        break;
                    }
                }
            }
            if (topLevel && angleDepth == 0 && parenDepth == 0)
            {
                std::string baseName = std::string(Trim(text.substr(0, lt)));
                std::string argsText = "<" + std::string(Trim(text.substr(lt + 1, text.size() - lt - 2))) + ">";
                return TypeExpression::MakeGeneric(TypeExpression::MakeName(std::move(baseName)), std::move(argsText));
            }
        }
    }

    // Constrangimento implicito: `T > 32`. O ternario acima tem prioridade,
    // porque o '?' aparece antes da comparacao na mesma expressao.
    if (FindTopLevelComparison(text) != npos)
    {
        return TypeExpression::MakeConstraint(std::string(text));
    }

    // typeof(expr)
    if (text.size() > 8 && text.substr(0, 6) == "typeof" && text.back() == ')')
    {
        std::size_t open = 6;
        while (open < text.size() && std::isspace(static_cast<unsigned char>(text[open])))
        {
            ++open;
        }
        if (open < text.size() && text[open] == '(')
        {
            return TypeExpression::MakeTypeof(
                std::string(Trim(text.substr(open + 1, text.size() - open - 2))));
        }
    }

    // auto puro: qualquer tipo (inferencia / pack heterogeneo auto[...]).
    if (EqualsIgnoreCase(text, "auto"))
    {
        return TypeExpression::MakeAny();
    }

    // u(auto), i(auto), ...
    TypeExpression anyWidth;
    if (TryParseAnyWidth(text, anyWidth))
    {
        return anyWidth;
    }

    // (i || u)(auto): distribui (auto) pelas alternativas da esquerda.
    if (text.size() > 6 && text.back() == ')')
    {
        int depth = 0;
        std::size_t matchOpen = npos;
        for (std::size_t i = text.size(); i > 0; --i)
        {
            const char c = text[i - 1];
            if (c == ')') ++depth;
            else if (c == '(')
            {
                --depth;
                if (depth == 0)
                {
                    matchOpen = i - 1;
                    break;
                }
            }
        }
        if (matchOpen != npos && matchOpen > 0)
        {
            const std::string_view suffix = Trim(
                text.substr(matchOpen + 1, text.size() - matchOpen - 2));
            if (EqualsIgnoreCase(suffix, "auto"))
            {
                return ApplyAutoWidth(Parse(text.substr(0, matchOpen)));
            }
        }
    }

    return TypeExpression::MakeName(std::string(text));
}

} // namespace Emux
