#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Emux/Compiler/Scope.hpp"
#include "Emux/Compiler/Semantic/FunctionCallSignature.hpp"
#include "Emux/Compiler/Semantic/FunctionSignature.hpp"
#include "Emux/Compiler/Semantic/ImportInfo.hpp"
#include "Emux/Compiler/Semantic/SymbolTable.hpp"
#include "Emux/Compiler/SourceLocation.hpp"
#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Compiler/Semantic/StructLayout.hpp"
#include "Emux/Utilities/BigInt.hpp"

namespace Emux
{

// using Nome = Tipo, tal como escrito na fonte. A resolucao e adiada para
// permitir referencias entre modulos/ordens diferentes.
struct TypeAliasDefinition
{
    std::string Name;       // como escrito na fonte (para diagnosticos)
    std::string Target;
    std::string Scope;
    bool Unrestricted = false;
    bool IsConst = false;
    SourceLocation Location;
};

// Elemento de um enum. Um enum e uma constante de compilacao: o valor escalar
// dobra para um literal e string/buffer fica em .rdata, com Value nulo.
struct EnumElementInfo
{
    Type Type;
    std::optional<BigInt> Value;
    // Chave do enum dono ('main::color') ou do escopo, num enum anonimo.
    std::string Owner;
    SourceLocation Location;
};

// Orcamento de frame por funcao, em bytes. A analise semantica corre uma unica
// vez para os dois alvos, logo este limite e identico em x86 e x64: um 'local'
// que faca a soma passar disto e rejeitado em comptime.
inline constexpr std::uint32_t kMaxFrameBytes = 256 * 1024;

// Tabelas compartilhadas por todos os módulos. É o resultado da análise
// semântica do programa inteiro, não de um arquivo isolado.
struct SemanticContext
{
    // Nome exato do modulo de entrada, detetado sem distinguir maiusculas
    // ('Main', 'main', 'MAIN'). Vazio enquanto a analise do projeto nao corre.
    std::string EntryModule;

    // Identidade e dependencias do modulo dono deste contexto. No
    // projectInterface ficam vazias; sao preenchidas por modulo em
    // InitModuleSemantics.
    std::string ModuleName;
    std::unordered_set<std::string> ImportedModules;
    // Modulos que este modulo declarou como amigos ('friend Nome').
    std::unordered_set<std::string> FriendDeclarations;
    // Modulos que declararam este modulo como amigo: dao acesso aos seus local.
    std::unordered_set<std::string> FriendModules;

    // Simbolos publicos e privados do projeto inteiro. Permitem distinguir
    // "nao importado" de "privado sem amizade" quando o simbolo nao chega a
    // este modulo. As tabelas privadas sao tambem a fonte usada para conceder
    // acesso aos modulos amigos.
    std::unordered_set<std::string> PublicFunctions;
    std::unordered_set<std::string> PublicVariables;
    std::unordered_set<std::string> PublicTypes;
    std::unordered_set<std::string> PrivateTypes;
    std::unordered_map<std::string, FunctionSignature> PrivateFunctions;
    std::unordered_map<std::string, Type> PrivateVariables;
    std::unordered_map<std::string, StructInfo> PrivateStructs;
    std::unordered_map<std::string, Type> PrivateResolvedTypes;
    // Simbolos privados que precisam de ligacao externa porque algum modulo
    // amigo os pode referenciar. A visibilidade continua restrita; so o
    // simbolo no objeto deixa de ser local ao modulo.
    std::unordered_set<std::string> FriendLinkableSymbols;

    std::unordered_map<std::string, Scope> Scopes;
    std::unordered_map<std::string, Type> Variables;
    // Variaveis declaradas [[const]]: imutaveis depois da inicializacao.
    std::unordered_set<std::string> ConstVariables;
    // Blocos b declarados [[restrict]]: a conversao implicita para T* exige
    // static_cast explicito; b[i], &b e *b continuam permitidos.
    std::unordered_set<std::string> RestrictedBuffers;
    // Variaveis de nivel de seccao/modulo que sao exportadas para outros modulos.
    std::unordered_set<std::string> ExportedVariables;
    std::unordered_map<std::string, FunctionSignature> Functions;
    std::unordered_map<std::string, std::vector<FunctionCallSignature>> FunctionCalls;
    std::unordered_map<std::string, ImportInfo> Imports;
    // Símbolo exportado -> descrição do dono, para detetar colisões.
    std::unordered_map<std::string, std::string> ExportedSymbols;
    // using declarados (chave canonica em minusculas) e tipos ja resolvidos.
    std::unordered_map<std::string, TypeAliasDefinition> TypeAliases;
    std::unordered_map<std::string, Type> ResolvedTypes;
    // Elementos de enums, pela chave completa ('main::color::Red').
    std::unordered_map<std::string, EnumElementInfo> EnumElements;
    // Layouts de structs, pela chave canonica em minusculas ('main::teste').
    std::unordered_map<std::string, StructInfo> Structs;

    // Tabela de simbolos unificada do projeto inteiro.
    // Substitui as tabelas separadas (PublicFunctions, PrivateFunctions,
    // Imports, ExternalFunctions, etc.) por uma unica fonte da verdade.
    SymbolTable Symbols;

    // Getter para acesso a tabela de simbolos unificada.
    SymbolTable& GetSymbolTable() { return Symbols; }
    const SymbolTable& GetSymbolTable() const { return Symbols; }
};

}
