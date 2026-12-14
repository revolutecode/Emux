#pragma once

#include "Emux/Compiler/SourceLocation.hpp"
#include "Emux/Compiler/Semantic/FunctionSignature.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

// Tipo de simbolo na tabela unificada.
enum class SymbolKind : std::uint8_t
{
    Function,
    Variable,
    Struct,
    Enum,
    TypeAlias,
    Method,        // Metodo Go-style associado a um tipo
    Import,        // Simbolo importado de outro modulo ou de C
    Extern,        // Simbolo externo (declarado, nao definido neste projeto)
    Global,        // Global de modulo
};

// Entrada unificada da tabela de simbolos. Substitui as tabelas separadas
// (PublicFunctions, PrivateFunctions, Imports, ExternalFunctions, etc.)
// por uma única fonte da verdade.
struct SymbolEntry
{
    // Nome como visto no escopo atual (apos from…to…op).
    std::string current_name;

    // Nome real no objeto/linker (nome interno, sem renomeacao de escopo).
    std::string internal_name;

    // Localizacao da declaracao original (para diagnosticos).
    SourceLocation location;

    // Tipo do simbolo (funcao, variavel, struct, etc.).
    SymbolKind kind = SymbolKind::Function;

    // Dados opcionais do simbolo (assinatura de funcao, layout de struct,
    // tipo de variavel, etc.), interpretados conforme o 'kind'.
    std::optional<std::vector<std::uint8_t>> data;

    // Se verdadeiro, o simbolo eh visivel fora do modulo (exportado).
    bool is_exported = false;

    // Se verdadeiro, o simbolo pode ser referenciado por modulos amigos.
    bool is_friend_linkable = false;
};

// Tabela de simbolos unificada do projeto inteiro.
// Thread-safe: leituras concurrentes sao permitidas via shared_mutex;
// escritas exigem exclusao. Para leituras muito frequentes em caminhos
// críticos, cada thread pode manter um cache thread_local de símbolos
// ja resolvidos (veja SymbolTable::ThreadLocalCache).
class SymbolTable
{
public:
    SymbolTable();
    ~SymbolTable();
    SymbolTable(const SymbolTable&) = delete;
    SymbolTable& operator=(const SymbolTable&) = delete;
    SymbolTable(SymbolTable&&) = default;
    SymbolTable& operator=(SymbolTable&&) = default;

    // Cache thread-local para leituras frequentes de simbolos ja resolvidos.
    // Evita bloqueio no shared_mutex no caminho quente do SemanticAnalyzer.
    class ThreadLocalCache
    {
    public:
        // Consulta com cache: procura no cache TLS primeiro.
        // Se nao encontrar, devolve nullopt (o chamador deve consultar a tabela
        // diretamente e depois armazenar no cache via store_cached).
        std::optional<SymbolEntry> lookup_cached(
            std::string_view module_name,
            std::string_view current_name);

        // Armazena uma entrada no cache TLS.
        void store_cached(
            std::string_view module_name,
            std::string_view current_name,
            const SymbolEntry& entry);

        // Invalida a entrada do cache (chamado apos escrita na tabela).
        void invalidate(std::string_view module_name, std::string_view current_name);

        // Limpa todo o cache desta thread.
        void clear();

    private:
        // Chave: "module_name\0current_name"
        std::unordered_map<std::string, SymbolEntry> m_Cache;
    };

    // Insere ou sobrescreve uma entrada. Devolve false se ja existir um
    // simbolo com o mesmo current_name no mesmo modulo (conflito de nomes).
    // Adquire bloqueio exclusivo.
    bool insert(std::string module_name, SymbolEntry entry);

    // Consulta uma entrada pelo nome atual dentro de um modulo.
    // Devolve nullopt se nao existir. Adquire bloqueio compartilhado.
    std::optional<SymbolEntry> lookup(
        std::string_view module_name,
        std::string_view current_name) const;

    // Consulta uma entrada pelo nome atual em qualquer modulo.
    // Devolve a primeira encontrada. Adquire bloqueio compartilhado.
    std::optional<SymbolEntry> lookup_any_module(
        std::string_view current_name) const;

    // Consulta pelo nome interno (nome real no objeto/linker).
    // Adquire bloqueio compartilhado.
    std::optional<SymbolEntry> lookup_by_internal(
        std::string_view internal_name) const;

    // Lista todas as entradas de um modulo.
    // Adquire bloqueio compartilhado.
    std::vector<SymbolEntry> list_module(std::string_view module_name) const;

    // Lista todas as entradas de todos os modulos.
    // Adquire bloqueio compartilhado.
    std::vector<SymbolEntry> list_all() const;

    // Remove um simbolo (usado por DCE/otimizacao).
    // Adquire bloqueio exclusivo.
    bool erase(std::string_view module_name, std::string_view current_name);

    // Marca um simbolo como exportado.
    // Adquire bloqueio exclusivo.
    void set_exported(std::string_view module_name, std::string_view current_name, bool value);

    // Verifica se existe conflito de nome (ja existe entrada com mesmo
    // current_name no mesmo modulo).
    // Adquire bloqueio compartilhado.
    bool has_conflict(std::string_view module_name, std::string_view current_name) const;

    // Debug: lista todas as chaves na tabela.
    void dump_keys() const;

private:
    // Chave composta: "module_name\0current_name".
    struct ModuleKeyHash
    {
        std::size_t operator()(const std::string& key) const noexcept;
    };

    // Usa unique_ptr porque shared_mutex nao e copiavel nem movel; isto torna
    // SymbolTable movel (necessario para vector<Module> e SemanticContext).
    mutable std::unique_ptr<std::shared_mutex> m_Mutex;
    std::unordered_map<std::string, SymbolEntry, ModuleKeyHash> m_Entries;

    // Indice por nome interno para lookup rapido.
    std::unordered_map<std::string, std::string> m_InternalToKey;

    static std::string make_key(std::string_view module_name, std::string_view current_name);
};

// Funções auxiliares para serialização de FunctionSignature em SymbolEntry.data.
// Formato:
//   Byte 0: número de parâmetros (n)
//   Bytes 1..n: tipo de cada parâmetro (1 byte cada)
//   Byte n+1: tipo de retorno
// Tipos: 0=void, 1=i8, 2=u8, 3=i16, 4=u16, 5=i32, 6=u32, 7=i64, 8=u64, 9=f32, 10=f64
std::vector<std::uint8_t> SerializeSignature(const FunctionSignature& sig);
std::optional<FunctionSignature> DeserializeSignature(const std::vector<std::uint8_t>& data);

} // namespace Emux
