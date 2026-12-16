#pragma once
#include <string>
#include <cstdint>
#include <functional>

namespace Emux
{

struct SourceLocation
{
    std::string File;

    uint32_t Line = 1;

    uint32_t Column = 1;

    uint32_t Length = 0;

    size_t Offset = 0;

    bool operator==(const SourceLocation& other) const noexcept
    {
        return Line == other.Line && Column == other.Column &&
               Offset == other.Offset && Length == other.Length &&
               File == other.File;
    }
};

} // namespace Emux

namespace std
{
template <>
struct hash<Emux::SourceLocation>
{
    std::size_t operator()(const Emux::SourceLocation& loc) const noexcept
    {
        std::size_t h = std::hash<std::string>{}(loc.File);
        h ^= std::hash<uint32_t>{}(loc.Line) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<uint32_t>{}(loc.Column) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<size_t>{}(loc.Offset) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<uint32_t>{}(loc.Length) + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};
} // namespace std
