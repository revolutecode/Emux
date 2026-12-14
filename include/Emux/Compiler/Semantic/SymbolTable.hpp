#pragma once

#include "Emux/Compiler/SourceLocation.hpp"

#include <cstdint>
#include <optional>
#include <string>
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
// Exposicao via getter em SemanticContext e ModuleContext.
class SymbolTable
{
public:
    // Insere ou sobrescreve uma entrada. Devolve false se ja existir um
    // simbolo com o mesmo current_name no mesmo modulo (conflito de nomes).
    bool insert(std::string module_name, SymbolEntry entry);

    // Consulta uma entrada pelo nome atual dentro de um modulo.
    // Devolve nullopt se nao existir.
    std::optional<SymbolEntry> lookup(
        std::string_view module_name,
        std::string_view current_name) const;

    // Consulta pelo nome interno (nome real no objeto/linker).
    std::optional<SymbolEntry> lookup_by_internal(
        std::string_view internal_name) const;

    // Lista todas as entradas de um modulo.
    std::vector<SymbolEntry> list_module(std::string_view module_name) const;

    // Lista todas as entradas de todos os modulos.
    std::vector<SymbolEntry> list_all() const;

    // Remove um simbolo (usado por DCE/otimizacao).
    bool erase(std::string_view module_name, std::string_view current_name);

    // Marca um simbolo como exportado.
    void set_exported(std::string_view module_name, std::string_view current_name, bool value);

    // Verifica se existe conflito de nome (ja existe entrada com mesmo
    // current_name no mesmo modulo).
    bool has_conflict(std::string_view module_name, std::string_view current_name) const;

private:
    // Chave composta: "module_name\0current_name".
    struct ModuleKeyHash
    {
        std::size_t operator()(const std::string& key) const noexcept;
    };

    std::unordered_map<std::string, SymbolEntry, ModuleKeyHash> m_Entries;

    // Indice por nome interno para lookup rapido.
    std::unordered_map<std::string, std::string> m_InternalToKey;

    static std::string make_key(std::string_view module_name, std::string_view current_name);
};

} // namespace Emux
