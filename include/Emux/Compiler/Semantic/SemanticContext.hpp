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
#include "Emux/Compiler/SourceLocation.hpp"
#include "Emux/Compiler/Type/Type.hpp"
#include "Emux/Compiler/Type/StructLayout.hpp"
#include "Emux/Utilities/BigInt.hpp"

namespace Emux
{

class FunctionNode;

// using Nome = Tipo, tal como escrito na fonte. A resolucao e adiada para
// permitir referencias entre modulos/ordens diferentes.
struct TypeAliasDefinition
{
    std::string Name;       // como escrito na fonte (para diagnosticos)
    std::string Target;
    std::string Scope;
    bool Unrestricted = false;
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

// Factos recolhidos pela analise semantica enquanto percorre o corpo de uma
// funcao. Sao o resultado da mesma travessia que valida a funcao, pelo que o
// AstOptimizer nao precisa de voltar a procurar chamadas, efeitos ou usos de
// variaveis que a semantica ja viu.
struct FunctionFacts
{
    // Chamadas diretas no corpo (nomes canonicos, tal como escritos).
    std::unordered_set<std::string> Callees;
    // Subconjunto de Callees que sao [[import]] nativos.
    std::unordered_set<std::string> ImportCalls;
    // Variaveis lidas e escritas (locais, parametros e globais).
    std::unordered_set<std::string> Reads;
    std::unordered_set<std::string> Writes;
    // Locais/parametros cujo endereco e tomado: o valor pode escapar e o
    // otimizador nao pode descartar stores para eles.
    std::unordered_set<std::string> AddressTaken;

    // Escritas a globais ou a memoria alcancada por ponteiro/indice/deref.
    bool WritesGlobal = false;
    bool WritesMemory = false;
    // O corpo contem IR inline ou um no que a semantica nao interpreta.
    bool HasIr = false;
    // A funcao tem parametro ou retorno struct (replacement incluido): nao e
    // candidata a inlining porque a ABI passa o carrier inteiro.
    bool HasStructSignature = false;
    // Calculados no fim da analise de corpos.
    bool IsPure = false;
    bool IsRecursive = false;

    // Tamanho do corpo, para heuristicas de inlining.
    std::size_t Statements = 0;
    std::size_t Expressions = 0;

    // Locais explicitos do corpo e bytes que ocupam na frame.
    bool HasLocals = false;
    std::uint32_t FrameBytes = 0;
};

// Tabelas compartilhadas por todos os módulos. É o resultado da análise
// semântica do programa inteiro, não de um arquivo isolado.
struct SemanticContext
{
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
    // Factos por funcao com corpo neste modulo, recolhidos pela analise dos
    // corpos (chave canonica, a mesma de Functions).
    std::unordered_map<std::string, FunctionFacts> FunctionFactsMap;
    // Nos de funcao por chave canonica ('main::foo'), para acesso direto O(1)
    // pelo otimizador de AST sem varrer m_Program.Children.
    std::unordered_map<std::string, FunctionNode*> FunctionNodes;
    // Símbolo exportado -> descrição do dono, para detetar colisões.
    std::unordered_map<std::string, std::string> ExportedSymbols;
    // using declarados (chave canonica em minusculas) e tipos ja resolvidos.
    std::unordered_map<std::string, TypeAliasDefinition> TypeAliases;
    std::unordered_map<std::string, Type> ResolvedTypes;
    // Elementos de enums, pela chave completa ('main::color::Red').
    std::unordered_map<std::string, EnumElementInfo> EnumElements;
    // Layouts de structs, pela chave canonica em minusculas ('main::teste').
    std::unordered_map<std::string, StructInfo> Structs;
};

}
