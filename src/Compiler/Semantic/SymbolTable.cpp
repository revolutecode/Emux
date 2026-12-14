#include "Emux/Compiler/Semantic/SymbolTable.hpp"

#include <cstring>

namespace Emux
{

std::size_t SymbolTable::ModuleKeyHash::operator()(const std::string& key) const noexcept
{
    // Hash simples: combina os bytes da chave composta.
    std::size_t h = 14695981039346656037ull; // FNV offset basis
    for (unsigned char c : key)
    {
        h ^= c;
        h *= 1099511628211ull; // FNV prime
    }
    return h;
}

// Chave composta: "module_name\0current_name".
std::string SymbolTable::make_key(std::string_view module_name, std::string_view current_name)
{
    std::string key;
    key.reserve(module_name.size() + 1 + current_name.size());
    key.append(module_name);
    key.push_back('\0');
    key.append(current_name);
    return key;
}

bool SymbolTable::insert(std::string module_name, SymbolEntry entry)
{
    const std::string key = make_key(module_name, entry.current_name);

    // Conflito de nomes: ja existe entrada com mesmo current_name no mesmo modulo.
    if (m_Entries.contains(key))
    {
        return false;
    }

    m_Entries.emplace(key, std::move(entry));
    m_InternalToKey.emplace(m_Entries.find(key)->second.internal_name, key);
    return true;
}

std::optional<SymbolEntry> SymbolTable::lookup(
    std::string_view module_name,
    std::string_view current_name) const
{
    const std::string key = make_key(module_name, current_name);
    auto it = m_Entries.find(key);
    if (it == m_Entries.end())
    {
        return std::nullopt;
    }
    return it->second;
}

std::optional<SymbolEntry> SymbolTable::lookup_by_internal(
    std::string_view internal_name) const
{
    auto it = m_InternalToKey.find(std::string(internal_name));
    if (it == m_InternalToKey.end())
    {
        return std::nullopt;
    }
    auto entry_it = m_Entries.find(it->second);
    if (entry_it == m_Entries.end())
    {
        return std::nullopt;
    }
    return entry_it->second;
}

std::vector<SymbolEntry> SymbolTable::list_module(std::string_view module_name) const
{
    std::vector<SymbolEntry> result;
    std::string prefix(module_name);
    prefix.push_back('\0');

    for (const auto& [key, entry] : m_Entries)
    {
        if (key.compare(0, prefix.size(), prefix) == 0)
        {
            result.push_back(entry);
        }
    }
    return result;
}

std::vector<SymbolEntry> SymbolTable::list_all() const
{
    std::vector<SymbolEntry> result;
    result.reserve(m_Entries.size());
    for (const auto& [key, entry] : m_Entries)
    {
        result.push_back(entry);
    }
    return result;
}

bool SymbolTable::erase(std::string_view module_name, std::string_view current_name)
{
    const std::string key = make_key(module_name, current_name);
    auto it = m_Entries.find(key);
    if (it == m_Entries.end())
    {
        return false;
    }

    // Remove do indice de nome interno.
    m_InternalToKey.erase(it->second.internal_name);
    m_Entries.erase(it);
    return true;
}

void SymbolTable::set_exported(
    std::string_view module_name,
    std::string_view current_name,
    bool value)
{
    const std::string key = make_key(module_name, current_name);
    auto it = m_Entries.find(key);
    if (it != m_Entries.end())
    {
        it->second.is_exported = value;
    }
}

bool SymbolTable::has_conflict(
    std::string_view module_name,
    std::string_view current_name) const
{
    const std::string key = make_key(module_name, current_name);
    return m_Entries.contains(key);
}

} // namespace Emux
