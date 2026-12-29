#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Emux::Config
{
    struct TomlValue;

    using TomlArray = std::vector<TomlValue>;
    using TomlTable = std::map<std::string, TomlValue>;

    struct TomlValue
    {
        std::variant<std::string, std::int64_t, bool, TomlArray, TomlTable> data;

        bool IsString() const { return std::holds_alternative<std::string>(data); }
        bool IsInt() const { return std::holds_alternative<std::int64_t>(data); }
        bool IsBool() const { return std::holds_alternative<bool>(data); }
        bool IsArray() const { return std::holds_alternative<TomlArray>(data); }
        bool IsTable() const { return std::holds_alternative<TomlTable>(data); }

        const std::string& AsString() const { return std::get<std::string>(data); }
        std::int64_t AsInt() const { return std::get<std::int64_t>(data); }
        bool AsBool() const { return std::get<bool>(data); }
        const TomlArray& AsArray() const { return std::get<TomlArray>(data); }
        const TomlTable& AsTable() const { return std::get<TomlTable>(data); }
        TomlTable& AsTable() { return std::get<TomlTable>(data); }
    };

    // Minimal zero-dependency TOML parser covering tables, array-of-tables,
    // dotted/quoted keys, basic/literal strings, ints, bools, arrays, and
    // inline tables.
    std::optional<TomlTable> ParseToml(std::string_view input, std::string* outError = nullptr);
}
