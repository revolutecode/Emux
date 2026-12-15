#include "Emux/Compiler/Semantic/CHeaderInterpreter.hpp"

#include <Emux/Core/Logger.hpp>

#include <cctype>
#include <fstream>
#include <regex>
#include <sstream>

namespace Emux
{

namespace
{

// Remove comentários de linha (//) e de bloco (/* */).
std::string StripComments(std::string src)
{
    std::string out;
    out.reserve(src.size());
    std::size_t i = 0;
    while (i < src.size())
    {
        // Comentário de linha
        if (i + 1 < src.size() && src[i] == '/' && src[i + 1] == '/')
        {
            while (i < src.size() && src[i] != '\n')
                ++i;
            continue;
        }
        // Comentário de bloco
        if (i + 1 < src.size() && src[i] == '/' && src[i + 1] == '*')
        {
            i += 2;
            while (i + 1 < src.size() && !(src[i] == '*' && src[i + 1] == '/'))
                ++i;
            i += 2;
            continue;
        }
        out.push_back(src[i]);
        ++i;
    }
    return out;
}

// Remove diretivas do preprocessador (#include, #define, etc.) mantendo
// apenas o conteúdo relevante para declarações.
std::string StripPreprocessorDirectives(std::string src)
{
    std::string out;
    std::istringstream iss(src);
    std::string line;
    while (std::getline(iss, line))
    {
        // Trim início
        std::size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos)
        {
            out.push_back('\n');
            continue;
        }
        if (line[first] == '#')
        {
            // Substitui por espaço para manter contagem de linhas
            out.append(line.size(), ' ');
            out.push_back('\n');
            continue;
        }
        out.append(line);
        out.push_back('\n');
    }
    return out;
}

// Extrai o nome do tipo base (remove const, unsigned, signed, etc.)
std::string ExtractBaseType(std::string typeStr)
{
    // Remove const
    std::string result;
    std::istringstream iss(typeStr);
    std::string token;
    std::vector<std::string> tokens;
    while (iss >> token)
    {
        if (token != "const" && token != "volatile" && token != "restrict")
        {
            tokens.push_back(token);
        }
    }
    for (std::size_t i = 0; i < tokens.size(); ++i)
    {
        if (i > 0) result.push_back(' ');
        result.append(tokens[i]);
    }
    return result;
}

// Conta chaves, parênteses e colchetes para encontrar o fim de uma declaração.
std::size_t FindDeclarationEnd(std::string_view src, std::size_t start)
{
    int paren = 0, brace = 0, bracket = 0;
    bool inString = false;
    char stringChar = 0;
    for (std::size_t i = start; i < src.size(); ++i)
    {
        char c = src[i];
        if (inString)
        {
            if (c == stringChar)
                inString = false;
            continue;
        }
        if (c == '"' || c == '\'')
        {
            inString = true;
            stringChar = c;
            continue;
        }
        if (c == '(') ++paren;
        else if (c == ')') --paren;
        else if (c == '{') ++brace;
        else if (c == '}') --brace;
        else if (c == '[') ++bracket;
        else if (c == ']') --bracket;

        // Fim de declaração: ponto-e-vírgula fora de todos os agrupamentos
        if (c == ';' && paren == 0 && brace == 0 && bracket == 0)
        {
            return i + 1;
        }
    }
    return src.size();
}

} // namespace

CHeaderInterpreter::CHeaderInterpreter()
{
}

std::optional<CHeaderInterpretation> CHeaderInterpreter::Interpret(
    const std::filesystem::path& headerPath,
    std::string* outError)
{
    // Evita interpretação duplicada (recursão via #include)
    std::string key = headerPath.string();
    if (m_InterpretedHeaders.contains(key))
    {
        // Já interpretado, retornar vazio
        CHeaderInterpretation empty;
        empty.HeaderName = headerPath.filename().string();
        empty.HeaderPath = headerPath;
        return empty;
    }
    m_InterpretedHeaders.insert(key);

    std::ifstream file(headerPath, std::ios::in | std::ios::binary);
    if (!file)
    {
        if (outError) *outError = "Não foi possível abrir o header: " + headerPath.string();
        return std::nullopt;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string content = buffer.str();

    return InterpretString(content, headerPath.filename().string(), outError);
}

std::optional<CHeaderInterpretation> CHeaderInterpreter::InterpretString(
    std::string_view headerContent,
    std::string_view headerName,
    std::string* outError)
{
    CHeaderInterpretation result;
    result.HeaderName = std::string(headerName);

    std::string src = StripComments(std::string(headerContent));
    src = StripPreprocessorDirectives(src);

    // Extrair funções: <tipo> <nome>(<params>);
    static const std::regex funcRegex(
        R"((?:int|void|char|unsigned|short|long|float|double|size_t)\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(([^)]*)\)\s*[;{])");

    std::smatch match;
    std::string::const_iterator searchStart(src.cbegin());
    while (std::regex_search(searchStart, src.cend(), match, funcRegex))
    {
        CFunctionDecl decl;
        // match[0] = match completo, match[1] = nome da funcao, match[2] = parametros
        // O tipo de retorno esta no texto completo antes do nome; extrai-o.
        std::string fullMatch = match[0].str();
        decl.Name = match[1].str();
        std::string paramsStr = match[2].str();

        // O tipo de retorno e tudo antes do nome da funcao no match completo
        std::size_t namePos = fullMatch.find(decl.Name);
        if (namePos != std::string::npos && namePos > 0)
        {
            decl.ReturnType = fullMatch.substr(0, namePos);
            // Trim
            std::size_t rtFirst = decl.ReturnType.find_first_not_of(" \t");
            std::size_t rtLast = decl.ReturnType.find_last_not_of(" \t");
            if (rtFirst != std::string::npos)
                decl.ReturnType = decl.ReturnType.substr(rtFirst, rtLast - rtFirst + 1);
        }

        // Extrair tipos dos parâmetros
        if (!paramsStr.empty() && paramsStr != "void")
        {
            std::istringstream paramIss(paramsStr);
            std::string param;
            while (std::getline(paramIss, param, ','))
            {
                // Trim
                std::size_t first = param.find_first_not_of(" \t");
                std::size_t last = param.find_last_not_of(" \t");
                if (first == std::string::npos) continue;
                param = param.substr(first, last - first + 1);

                // Separar tipo e nome (última palavra é o nome)
                std::size_t lastSpace = param.find_last_of(" \t");
                if (lastSpace != std::string::npos)
                {
                    decl.ParameterTypes.push_back(param.substr(0, lastSpace));
                    decl.ParameterNames.push_back(param.substr(lastSpace + 1));
                }
                else
                {
                    decl.ParameterTypes.push_back(param);
                    decl.ParameterNames.push_back("");
                }
            }
        }

        result.Functions.push_back(std::move(decl));
        searchStart = match.suffix().first;
    }

    // Extrair structs: struct <nome> { ... };
    static const std::regex structRegex(
        R"(struct\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{([^}]*)\})");

    searchStart = src.cbegin();
    while (std::regex_search(searchStart, src.cend(), match, structRegex))
    {
        CStructDecl decl;
        decl.Name = match[1].str();
        std::string body = match[2].str();

        // Extrair campos: <tipo> <nome>;
        std::istringstream fieldIss(body);
        std::string field;
        while (std::getline(fieldIss, field, ';'))
        {
            // Trim
            std::size_t first = field.find_first_not_of(" \t\n");
            std::size_t last = field.find_last_not_of(" \t\n");
            if (first == std::string::npos) continue;
            field = field.substr(first, last - first + 1);

            // Separar tipo e nome
            std::size_t lastSpace = field.find_last_of(" \t");
            if (lastSpace != std::string::npos)
            {
                decl.Fields.emplace_back(field.substr(0, lastSpace), field.substr(lastSpace + 1));
            }
            else
            {
                decl.Fields.emplace_back(field, "");
            }
        }

        result.Structs.push_back(std::move(decl));
        searchStart = match.suffix().first;
    }

    // Extrair typedefs: typedef <tipo> <nome>;
    static const std::regex typedefRegex(
        R"(typedef\s+([^;]+?)\s+([A-Za-z_][A-Za-z0-9_]*)\s*;)");

    searchStart = src.cbegin();
    while (std::regex_search(searchStart, src.cend(), match, typedefRegex))
    {
        CTypedefDecl decl;
        decl.TargetType = ExtractBaseType(match[1].str());
        decl.Alias = match[2].str();
        result.Typedefs.push_back(std::move(decl));
        searchStart = match.suffix().first;
    }

    // Extrair enums: enum <nome> { ... };
    static const std::regex enumRegex(
        R"(enum\s+([A-Za-z_][A-Za-z0-9_]*)?\s*\{([^}]*)\})");

    searchStart = src.cbegin();
    while (std::regex_search(searchStart, src.cend(), match, enumRegex))
    {
        CEnumDecl decl;
        if (match[1].matched)
            decl.Name = match[1].str();

        std::string body = match[2].str();
        std::istringstream elemIss(body);
        std::string elem;
        while (std::getline(elemIss, elem, ','))
        {
            std::size_t first = elem.find_first_not_of(" \t\n");
            std::size_t last = elem.find_last_not_of(" \t\n");
            if (first == std::string::npos) continue;
            elem = elem.substr(first, last - first + 1);

            // Verificar se tem valor: NOME = valor
            std::size_t eqPos = elem.find('=');
            if (eqPos != std::string::npos)
            {
                std::string name = elem.substr(0, eqPos);
                std::string valStr = elem.substr(eqPos + 1);
                // Trim nome
                first = name.find_first_not_of(" \t");
                last = name.find_last_not_of(" \t");
                if (first != std::string::npos)
                    name = name.substr(first, last - first + 1);
                // Tentar parsear valor
                try
                {
                    decl.Elements.emplace_back(name, std::stoll(valStr));
                }
                catch (...)
                {
                    decl.Elements.emplace_back(name, std::nullopt);
                }
            }
            else
            {
                decl.Elements.emplace_back(elem, std::nullopt);
            }
        }

        result.Enums.push_back(std::move(decl));
        searchStart = match.suffix().first;
    }

    return result;
}

void CHeaderInterpreter::AddIncludePath(std::filesystem::path path)
{
    m_IncludePaths.push_back(std::move(path));
}

std::optional<std::string> CHeaderInterpreter::MapCTypeToEmux(std::string_view cType)
{
    std::string t{std::string(cType)};
    // Trim
    std::size_t first = t.find_first_not_of(" \t");
    std::size_t last = t.find_last_not_of(" \t");
    if (first == std::string::npos) return std::nullopt;
    t = t.substr(first, last - first + 1);

    // Mapeamento direto
    if (t == "void") return "void";
    if (t == "char") return "i8";
    if (t == "signed char") return "i8";
    if (t == "unsigned char") return "u8";
    if (t == "int8_t") return "i8";
    if (t == "uint8_t") return "u8";
    if (t == "short") return "i16";
    if (t == "unsigned short") return "u16";
    if (t == "int16_t") return "i16";
    if (t == "uint16_t") return "u16";
    if (t == "int") return "i32";
    if (t == "unsigned int") return "u32";
    if (t == "int32_t") return "i32";
    if (t == "uint32_t") return "u32";
    if (t == "long") return "i64";
    if (t == "unsigned long") return "u64";
    if (t == "int64_t") return "i64";
    if (t == "uint64_t") return "u64";
    if (t == "long long") return "i64";
    if (t == "unsigned long long") return "u64";
    if (t == "float") return "f32";
    if (t == "double") return "f64";
    if (t == "size_t") return "u64";

    // Ponteiro: tipo*
    if (!t.empty() && t.back() == '*')
    {
        std::string pointee = t.substr(0, t.size() - 1);
        // Trim ponteiro
        first = pointee.find_first_not_of(" \t");
        last = pointee.find_last_not_of(" \t");
        if (first != std::string::npos)
            pointee = pointee.substr(first, last - first + 1);
        auto pointeeEmux = MapCTypeToEmux(pointee);
        if (pointeeEmux)
        {
            return *pointeeEmux + "*";
        }
        return "u8*";  // ponteiro genérico
    }

    return std::nullopt;
}

} // namespace Emux
