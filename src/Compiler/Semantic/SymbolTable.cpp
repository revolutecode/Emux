#include "Emux/Compiler/Semantic/SymbolTable.hpp"
#include "Emux/Compiler/Semantic/FunctionSignature.hpp"
#include "Emux/Core/Logger.hpp"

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

// ---------------------------------------------------------------------------
// ThreadLocalCache
// ---------------------------------------------------------------------------

std::optional<SymbolEntry> SymbolTable::ThreadLocalCache::lookup_cached(
    std::string_view module_name,
    std::string_view current_name)
{
    const std::string key = SymbolTable::make_key(module_name, current_name);

    auto it = m_Cache.find(key);
    if (it != m_Cache.end())
    {
        return it->second;
    }
    return std::nullopt;
}

void SymbolTable::ThreadLocalCache::store_cached(
    std::string_view module_name,
    std::string_view current_name,
    const SymbolEntry& entry)
{
    const std::string key = SymbolTable::make_key(module_name, current_name);
    m_Cache.emplace(key, entry);
}

void SymbolTable::ThreadLocalCache::invalidate(
    std::string_view module_name,
    std::string_view current_name)
{
    const std::string key = SymbolTable::make_key(module_name, current_name);
    m_Cache.erase(key);
}

void SymbolTable::ThreadLocalCache::clear()
{
    m_Cache.clear();
}

// Instancia thread-local do cache. Cada thread tem o seu proprio cache,
// evitando contention no shared_mutex para leituras repetidas.
thread_local SymbolTable::ThreadLocalCache tls_cache;

// ---------------------------------------------------------------------------
// SymbolTable
// ---------------------------------------------------------------------------

SymbolTable::SymbolTable()
    : m_Mutex(std::make_unique<std::shared_mutex>())
{
}

SymbolTable::~SymbolTable() = default;

bool SymbolTable::insert(std::string module_name, SymbolEntry entry)
{
    std::unique_lock lock(*m_Mutex);

    const std::string key = make_key(module_name, entry.current_name);

    // Conflito de nomes: ja existe entrada com mesmo current_name no mesmo modulo.
    if (m_Entries.contains(key))
    {
        return false;
    }

    m_Entries.emplace(key, std::move(entry));
    m_InternalToKey.emplace(m_Entries.find(key)->second.internal_name, key);

    // Invalida o cache TLS desta thread para forcar releitura na proxima consulta.
    tls_cache.invalidate(module_name, entry.current_name);
    return true;
}

std::optional<SymbolEntry> SymbolTable::lookup(
    std::string_view module_name,
    std::string_view current_name) const
{
    // Tentar cache TLS primeiro (sem bloqueio).
    if (auto cached = tls_cache.lookup_cached(module_name, current_name))
    {
        return cached;
    }

    // Falha no cache: bloqueio compartilhado para leitura na tabela.
    std::shared_lock lock(*m_Mutex);
    const std::string key = make_key(module_name, current_name);
    auto it = m_Entries.find(key);
    if (it == m_Entries.end())
    {
        return std::nullopt;
    }

    // Armazena no cache TLS para proximas consultas desta thread.
    tls_cache.store_cached(module_name, current_name, it->second);
    return it->second;
}

std::optional<SymbolEntry> SymbolTable::lookup_any_module(
    std::string_view current_name) const
{
    std::shared_lock lock(*m_Mutex);

    // Tenta corresponder o nome completo primeiro.
    for (const auto& [key, entry] : m_Entries)
    {
        auto nullPos = key.find('\0');
        if (nullPos != std::string::npos &&
            key.compare(nullPos + 1, std::string::npos, current_name) == 0)
        {
            return entry;
        }
    }

    // Se o nome tem '::', tenta apenas a parte apos o ultimo '::'.
    auto lastColon = current_name.rfind("::");
    if (lastColon != std::string_view::npos)
    {
        auto shortName = current_name.substr(lastColon + 2);
        for (const auto& [key, entry] : m_Entries)
        {
            auto nullPos = key.find('\0');
            if (nullPos != std::string::npos &&
                key.compare(nullPos + 1, std::string::npos, shortName) == 0)
            {
                return entry;
            }
        }
    }

    return std::nullopt;
}

std::optional<SymbolEntry> SymbolTable::lookup_by_internal(
    std::string_view internal_name) const
{
    std::shared_lock lock(*m_Mutex);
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
    std::shared_lock lock(*m_Mutex);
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
    std::shared_lock lock(*m_Mutex);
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
    std::unique_lock lock(*m_Mutex);
    const std::string key = make_key(module_name, current_name);
    auto it = m_Entries.find(key);
    if (it == m_Entries.end())
    {
        return false;
    }

    // Remove do indice de nome interno.
    m_InternalToKey.erase(it->second.internal_name);
    m_Entries.erase(it);

    // Invalida o cache TLS desta thread.
    tls_cache.invalidate(module_name, current_name);
    return true;
}

void SymbolTable::set_exported(
    std::string_view module_name,
    std::string_view current_name,
    bool value)
{
    std::unique_lock lock(*m_Mutex);
    const std::string key = make_key(module_name, current_name);
    auto it = m_Entries.find(key);
    if (it != m_Entries.end())
    {
        it->second.is_exported = value;
    }

    tls_cache.invalidate(module_name, current_name);
}

bool SymbolTable::has_conflict(
    std::string_view module_name,
    std::string_view current_name) const
{
    std::shared_lock lock(*m_Mutex);
    const std::string key = make_key(module_name, current_name);
    return m_Entries.contains(key);
}

void SymbolTable::dump_keys() const
{
    std::shared_lock lock(*m_Mutex);
    for (const auto& [key, entry] : m_Entries)
    {
        Logger::Info("SymbolTable key: '" + key + "' -> current_name='" + entry.current_name + "', internal_name='" + entry.internal_name + "'");
    }
}

// ---------------------------------------------------------------------------
// Serialização de FunctionSignature para SymbolEntry.data
// ---------------------------------------------------------------------------

namespace
{

std::uint8_t TypeToByte(const Type& t)
{
    if (t.IsVoid()) return 0;
    if (t.IsSigned() && t.Bits == 8) return 1;
    if (!t.IsSigned() && t.Bits == 8) return 2;
    if (t.IsSigned() && t.Bits == 16) return 3;
    if (!t.IsSigned() && t.Bits == 16) return 4;
    if (t.IsSigned() && t.Bits == 32) return 5;
    if (!t.IsSigned() && t.Bits == 32) return 6;
    if (t.IsSigned() && t.Bits == 64) return 7;
    if (!t.IsSigned() && t.Bits == 64) return 8;
    if (t.IsFloat() && t.Bits == 32) return 9;
    if (t.IsFloat() && t.Bits == 64) return 10;
    return 0; // void como fallback
}

Type ByteToType(std::uint8_t b)
{
    switch (b)
    {
        case 0: return Type::MakeVoid();
        case 1: return Type::MakeSigned(8);
        case 2: return Type::MakeUnsigned(8);
        case 3: return Type::MakeSigned(16);
        case 4: return Type::MakeUnsigned(16);
        case 5: return Type::MakeSigned(32);
        case 6: return Type::MakeUnsigned(32);
        case 7: return Type::MakeSigned(64);
        case 8: return Type::MakeUnsigned(64);
        case 9: return Type::MakeFloat(32);
        case 10: return Type::MakeFloat(64);
        default: return Type::MakeVoid();
    }
}

} // namespace

std::vector<std::uint8_t> SerializeSignature(const FunctionSignature& sig)
{
    std::vector<std::uint8_t> data;
    data.push_back(static_cast<std::uint8_t>(sig.ParameterTypes.size()));
    for (const auto& p : sig.ParameterTypes)
    {
        data.push_back(TypeToByte(p));
    }
    data.push_back(TypeToByte(sig.ReturnType));
    return data;
}

std::optional<FunctionSignature> DeserializeSignature(const std::vector<std::uint8_t>& data)
{
    if (data.empty()) return std::nullopt;

    std::size_t nParams = data[0];
    if (data.size() < nParams + 1) return std::nullopt;

    FunctionSignature sig;
    sig.ParameterTypes.reserve(nParams);
    for (std::size_t i = 0; i < nParams; ++i)
    {
        sig.ParameterTypes.push_back(ByteToType(data[1 + i]));
    }
    sig.ReturnType = ByteToType(data[1 + nParams]);
    sig.CallingConvention = Abi::Cdecl;
    sig.IsExported = true;

    return sig;
}

} // namespace Emux

