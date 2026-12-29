#include <Emux/Core/TomlParser.hpp>

#include <cctype>
#include <charconv>

namespace Emux::Config
{
    namespace
    {
        class Parser
        {
        public:
            explicit Parser(std::string_view input) : m_Input(input)
            {
                if (m_Input.size() >= 3 &&
                    static_cast<unsigned char>(m_Input[0]) == 0xEF &&
                    static_cast<unsigned char>(m_Input[1]) == 0xBB &&
                    static_cast<unsigned char>(m_Input[2]) == 0xBF)
                {
                    m_Pos = 3;
                }
            }

            std::optional<TomlTable> Parse(std::string* outError)
            {
                TomlTable root;
                TomlTable* current = &root;

                while (true)
                {
                    SkipWsAndCommentsAndNewlines();
                    if (AtEnd())
                    {
                        break;
                    }

                    if (Peek() == '[')
                    {
                        Advance();
                        const bool isArrayTable = Match('[');
                        SkipInlineWs();

                        std::vector<std::string> path;
                        if (!ParseKeyPath(path))
                        {
                            return Fail(outError, "Invalid table header key");
                        }

                        SkipInlineWs();
                        if (!Match(']') || (isArrayTable && !Match(']')))
                        {
                            return Fail(outError, "Unterminated table header");
                        }

                        if (!ConsumeEndOfLineOrEnd())
                        {
                            return Fail(outError, "Unexpected trailing content after table header");
                        }

                        current = NavigateTable(root, path, isArrayTable, outError);
                        if (!current)
                        {
                            return std::nullopt;
                        }
                        continue;
                    }

                    std::vector<std::string> keyPath;
                    if (!ParseKeyPath(keyPath))
                    {
                        return Fail(outError, "Invalid key");
                    }

                    SkipInlineWs();
                    if (!Match('='))
                    {
                        return Fail(outError, "Expected '=' after key");
                    }

                    SkipInlineWs();
                    auto value = ParseValue(outError);
                    if (!value)
                    {
                        return std::nullopt;
                    }

                    if (!ConsumeEndOfLineOrEnd())
                    {
                        return Fail(outError, "Unexpected trailing content after value");
                    }

                    if (!AssignPath(*current, keyPath, std::move(*value), outError))
                    {
                        return std::nullopt;
                    }
                }

                return root;
            }

        private:
            std::string_view m_Input;
            std::size_t m_Pos = 0;
            std::size_t m_Line = 1;

            bool AtEnd() const { return m_Pos >= m_Input.size(); }

            char Peek(std::size_t offset = 0) const
            {
                return (m_Pos + offset < m_Input.size()) ? m_Input[m_Pos + offset] : '\0';
            }

            char Advance()
            {
                const char c = m_Input[m_Pos++];
                if (c == '\n')
                {
                    ++m_Line;
                }
                return c;
            }

            bool Match(char expected)
            {
                if (!AtEnd() && Peek() == expected)
                {
                    Advance();
                    return true;
                }
                return false;
            }

            void SkipInlineWs()
            {
                while (!AtEnd() && (Peek() == ' ' || Peek() == '\t'))
                {
                    Advance();
                }
            }

            void SkipComment()
            {
                if (Peek() == '#')
                {
                    while (!AtEnd() && Peek() != '\n')
                    {
                        Advance();
                    }
                }
            }

            void SkipWsAndCommentsAndNewlines()
            {
                while (!AtEnd())
                {
                    const char c = Peek();
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                    {
                        Advance();
                    }
                    else if (c == '#')
                    {
                        SkipComment();
                    }
                    else
                    {
                        break;
                    }
                }
            }

            bool ConsumeEndOfLineOrEnd()
            {
                SkipInlineWs();
                SkipComment();
                if (AtEnd())
                {
                    return true;
                }
                if (Peek() == '\r')
                {
                    Advance();
                }
                if (Peek() == '\n')
                {
                    Advance();
                    return true;
                }
                return AtEnd();
            }

            std::nullopt_t Fail(std::string* outError, const char* msg)
            {
                if (outError)
                {
                    *outError = "TOML parse error at line " + std::to_string(m_Line) + ": " + msg;
                }
                return std::nullopt;
            }

            static bool IsBareKeyChar(char c)
            {
                const unsigned char uc = static_cast<unsigned char>(c);
                return std::isalnum(uc) != 0 || c == '_' || c == '-';
            }

            bool ParseKeySegment(std::string& out)
            {
                SkipInlineWs();
                if (AtEnd())
                {
                    return false;
                }

                if (Peek() == '"')
                {
                    auto s = ParseBasicString(nullptr);
                    if (!s) return false;
                    out = std::move(*s);
                    return true;
                }

                if (Peek() == '\'')
                {
                    auto s = ParseLiteralString(nullptr);
                    if (!s) return false;
                    out = std::move(*s);
                    return true;
                }

                const std::size_t start = m_Pos;
                while (!AtEnd() && IsBareKeyChar(Peek()))
                {
                    Advance();
                }
                if (m_Pos == start)
                {
                    return false;
                }
                out.assign(m_Input.substr(start, m_Pos - start));
                return true;
            }

            bool ParseKeyPath(std::vector<std::string>& out)
            {
                std::string seg;
                if (!ParseKeySegment(seg))
                {
                    return false;
                }
                out.push_back(std::move(seg));

                while (true)
                {
                    SkipInlineWs();
                    if (!Match('.'))
                    {
                        break;
                    }
                    seg.clear();
                    if (!ParseKeySegment(seg))
                    {
                        return false;
                    }
                    out.push_back(std::move(seg));
                }
                return true;
            }

            std::optional<std::string> ParseBasicString(std::string* outError)
            {
                if (!Match('"'))
                {
                    return Fail(outError, "Expected '\"'");
                }

                std::string result;
                while (!AtEnd())
                {
                    const char c = Advance();
                    if (c == '"')
                    {
                        return result;
                    }
                    if (c == '\n' || c == '\r')
                    {
                        return Fail(outError, "Unterminated string literal");
                    }
                    if (c == '\\')
                    {
                        if (AtEnd())
                        {
                            return Fail(outError, "Unterminated escape sequence");
                        }
                        const char esc = Advance();
                        switch (esc)
                        {
                            case 'b': result.push_back('\b'); break;
                            case 't': result.push_back('\t'); break;
                            case 'n': result.push_back('\n'); break;
                            case 'f': result.push_back('\f'); break;
                            case 'r': result.push_back('\r'); break;
                            case '"': result.push_back('"'); break;
                            case '\\': result.push_back('\\'); break;
                            default:
                                return Fail(outError, "Unsupported escape sequence");
                        }
                    }
                    else
                    {
                        result.push_back(c);
                    }
                }
                return Fail(outError, "Unterminated string literal");
            }

            std::optional<std::string> ParseLiteralString(std::string* outError)
            {
                if (!Match('\''))
                {
                    return Fail(outError, "Expected '\\''");
                }

                std::string result;
                while (!AtEnd())
                {
                    const char c = Advance();
                    if (c == '\'')
                    {
                        return result;
                    }
                    if (c == '\n' || c == '\r')
                    {
                        return Fail(outError, "Unterminated literal string");
                    }
                    result.push_back(c);
                }
                return Fail(outError, "Unterminated literal string");
            }

            std::optional<TomlValue> ParseArray(std::string* outError)
            {
                if (!Match('['))
                {
                    return Fail(outError, "Expected '['");
                }

                TomlArray arr;
                while (true)
                {
                    SkipWsAndCommentsAndNewlines();
                    if (AtEnd())
                    {
                        return Fail(outError, "Unterminated array");
                    }
                    if (Match(']'))
                    {
                        return TomlValue{ std::move(arr) };
                    }

                    auto elem = ParseValue(outError);
                    if (!elem)
                    {
                        return std::nullopt;
                    }
                    arr.push_back(std::move(*elem));

                    SkipWsAndCommentsAndNewlines();
                    if (Match(']'))
                    {
                        return TomlValue{ std::move(arr) };
                    }
                    if (!Match(','))
                    {
                        return Fail(outError, "Expected ',' or ']' in array");
                    }
                }
            }

            std::optional<TomlValue> ParseInlineTable(std::string* outError)
            {
                if (!Match('{'))
                {
                    return Fail(outError, "Expected '{'");
                }

                TomlTable table;
                SkipInlineWs();
                if (Match('}'))
                {
                    return TomlValue{ std::move(table) };
                }

                while (true)
                {
                    SkipInlineWs();
                    if (Match('}'))
                    {
                        return TomlValue{ std::move(table) };
                    }

                    std::vector<std::string> keyPath;
                    if (!ParseKeyPath(keyPath))
                    {
                        return Fail(outError, "Invalid key in inline table");
                    }

                    SkipInlineWs();
                    if (!Match('='))
                    {
                        return Fail(outError, "Expected '=' in inline table");
                    }

                    SkipInlineWs();
                    auto value = ParseValue(outError);
                    if (!value)
                    {
                        return std::nullopt;
                    }

                    if (!AssignPath(table, keyPath, std::move(*value), outError))
                    {
                        return std::nullopt;
                    }

                    SkipInlineWs();
                    if (Match('}'))
                    {
                        return TomlValue{ std::move(table) };
                    }
                    if (!Match(','))
                    {
                        return Fail(outError, "Expected ',' or '}' in inline table");
                    }
                }
            }

            std::optional<TomlValue> ParseValue(std::string* outError)
            {
                if (AtEnd())
                {
                    return Fail(outError, "Expected value");
                }

                const char c = Peek();
                if (c == '"')
                {
                    auto s = ParseBasicString(outError);
                    if (!s) return std::nullopt;
                    return TomlValue{ std::move(*s) };
                }
                if (c == '\'')
                {
                    auto s = ParseLiteralString(outError);
                    if (!s) return std::nullopt;
                    return TomlValue{ std::move(*s) };
                }
                if (c == '[')
                {
                    return ParseArray(outError);
                }
                if (c == '{')
                {
                    return ParseInlineTable(outError);
                }

                // Boolean literals
                if (m_Input.substr(m_Pos, 4) == "true" &&
                    (m_Pos + 4 >= m_Input.size() || !IsBareKeyChar(Peek(4))))
                {
                    m_Pos += 4;
                    return TomlValue{ true };
                }
                if (m_Input.substr(m_Pos, 5) == "false" &&
                    (m_Pos + 5 >= m_Input.size() || !IsBareKeyChar(Peek(5))))
                {
                    m_Pos += 5;
                    return TomlValue{ false };
                }

                // Decimal integer (optional sign, optional '_')
                std::string num;
                if (c == '+' || c == '-')
                {
                    num.push_back(Advance());
                }
                while (!AtEnd() && (std::isdigit(static_cast<unsigned char>(Peek())) || Peek() == '_'))
                {
                    const char ch = Advance();
                    if (ch != '_')
                    {
                        num.push_back(ch);
                    }
                }
                if (num.empty() || num == "+" || num == "-")
                {
                    return Fail(outError, "Invalid value");
                }

                std::int64_t parsed = 0;
                const char* begin = num.data();
                const char* end = num.data() + num.size();
                auto [ptr, ec] = std::from_chars(begin, end, parsed);
                if (ec != std::errc{} || ptr != end)
                {
                    return Fail(outError, "Invalid integer value");
                }
                return TomlValue{ parsed };
            }

            TomlTable* NavigateTable(
                TomlTable& root,
                const std::vector<std::string>& path,
                bool isArrayTable,
                std::string* outError
            )
            {
                TomlTable* curr = &root;
                for (std::size_t i = 0; i < path.size(); ++i)
                {
                    const std::string& key = path[i];
                    const bool isLast = (i + 1 == path.size());

                    auto it = curr->find(key);
                    if (isLast && isArrayTable)
                    {
                        if (it == curr->end())
                        {
                            it = curr->emplace(key, TomlValue{ TomlArray{} }).first;
                        }
                        if (!it->second.IsArray())
                        {
                            Fail(outError, "Table name collides with non-array value");
                            return nullptr;
                        }
                        auto& arr = std::get<TomlArray>(it->second.data);
                        arr.push_back(TomlValue{ TomlTable{} });
                        return &arr.back().AsTable();
                    }

                    if (it == curr->end())
                    {
                        it = curr->emplace(key, TomlValue{ TomlTable{} }).first;
                    }

                    if (it->second.IsArray())
                    {
                        auto& arr = std::get<TomlArray>(it->second.data);
                        if (arr.empty() || !arr.back().IsTable())
                        {
                            Fail(outError, "Invalid array-of-tables navigation");
                            return nullptr;
                        }
                        curr = &arr.back().AsTable();
                    }
                    else if (it->second.IsTable())
                    {
                        curr = &it->second.AsTable();
                    }
                    else
                    {
                        Fail(outError, "Key path collides with scalar value");
                        return nullptr;
                    }
                }
                return curr;
            }

            bool AssignPath(
                TomlTable& table,
                const std::vector<std::string>& path,
                TomlValue&& value,
                std::string* outError
            )
            {
                TomlTable* curr = &table;
                for (std::size_t i = 0; i + 1 < path.size(); ++i)
                {
                    const std::string& key = path[i];
                    auto it = curr->find(key);
                    if (it == curr->end())
                    {
                        it = curr->emplace(key, TomlValue{ TomlTable{} }).first;
                    }
                    if (!it->second.IsTable())
                    {
                        Fail(outError, "Dotted key collides with non-table value");
                        return false;
                    }
                    curr = &it->second.AsTable();
                }

                const std::string& leaf = path.back();
                if (curr->find(leaf) != curr->end())
                {
                    Fail(outError, "Duplicate key in table");
                    return false;
                }
                curr->emplace(leaf, std::move(value));
                return true;
            }
        };
    }

    std::optional<TomlTable> ParseToml(std::string_view input, std::string* outError)
    {
        Parser parser(input);
        return parser.Parse(outError);
    }
}
