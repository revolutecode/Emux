#include "Emux/Compiler/Semantic/TypeContext.hpp"

#include <cctype>
#include <utility>

namespace Emux
{

void TypeContext::Record(
    std::string_view text,
    TypeExpression expression,
    std::optional<Type> resolved
)
{
    std::string key = Normalize(text);
    if (key.empty())
    {
        return;
    }

    TypeAnalysis analysis;
    analysis.Expression = std::move(expression);

    if (resolved.has_value() && resolved->IsValid())
    {
        analysis.Resolved = *resolved;
        analysis.Resolution = TypeResolution::Resolved;
    }

    m_Types.emplace(std::move(key), std::move(analysis));
}

const TypeAnalysis* TypeContext::Find(std::string_view text) const
{
    const std::string key = Normalize(text);
    if (key.empty())
    {
        return nullptr;
    }

    const auto it = m_Types.find(key);
    return it == m_Types.end() ? nullptr : &it->second;
}

std::string TypeContext::Normalize(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    {
        text.remove_suffix(1);
    }

    std::string normalized;
    normalized.reserve(text.size());

    bool pendingSpace = false;
    for (const char c : text)
    {
        if (std::isspace(static_cast<unsigned char>(c)))
        {
            pendingSpace = true;
            continue;
        }

        if (pendingSpace && !normalized.empty())
        {
            normalized.push_back(' ');
        }

        pendingSpace = false;
        normalized.push_back(c);
    }

    return normalized;
}

} // namespace Emux
