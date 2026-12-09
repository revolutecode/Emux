#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Emux/Compiler/Semantic/Type.hpp>

namespace Emux
{

struct Module;
struct Node;
struct Program;
struct SemanticContext;
struct StructInfo;

// Declaracoes de topo de um Program, atravessando as seccoes. O parser guarda
// cada [Nome] num SectionNode; esta funcao mantem as fases semanticas alheias
// a essa organizacao estrutural.
std::vector<Node*> TopLevelNodes(Program& program);

// "Main::Byte" -> "Main".
std::string ScopePrefixOf(const std::string& scoped);

// Dependencias declaradas por cada modulo. Ciclos sao permitidos: os imports
// sao resolvidos em varias passagens sobre o projeto inteiro, pelo que A pode
// importar B enquanto B importa A sem forward declarations.
struct ModuleDependencyGraph
{
    std::unordered_map<std::string, std::unordered_set<std::string>> Imports;
    std::unordered_map<std::string, std::unordered_set<std::string>> Friends;
};

// "Math::Soma" -> "Math". A identidade do modulo e sempre o primeiro
// componente, mesmo para simbolos de funcao com escopo mais fundo.
std::string ModuleOfSymbol(std::string_view symbol);

// O modulo de entrada e sempre "Main", mas a grafia exata e preservada:
// [Main], [main] e [MAIN] identificam todos o mesmo papel de entrada.
bool IsEntryModuleName(std::string_view name);

// Identidade nominal e compatibilidade estrutural de structs. Partilhadas
// entre a analise semantica e o ModuleAnalyzer.
bool IsStructType(const SemanticContext& semantic, const Type& type);
const StructInfo* FindStruct(const SemanticContext& semantic, const Type& type);
bool StructsCompatible(
    const SemanticContext& semantic,
    const Type& dst,
    const Type& src
);

// Tipos embutidos por modulo: bool, usize, isize, uptr, iptr.
void RegisterBuiltinTypes(SemanticContext& semantic, std::uint32_t pointerBits);

// Um simbolo e visivel no modulo quando nao tem dono (nativo/global),
// pertence ao proprio modulo, ou o modulo dono foi importado.
bool SymbolVisibleTo(const Module& module, std::string_view symbol);

} // namespace Emux
