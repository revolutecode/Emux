#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Emux/Compiler/Semantic/Type.hpp>
#include <Emux/Core/Abi.hpp>
#include <Emux/Compiler/AST/BinaryNode.hpp>

namespace Emux
{

struct Module;
struct Node;
struct Program;
struct SemanticContext;
struct StructInfo;
struct TypeExpression;
class AttrList;
class FunctionNode;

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

// --- Apoio a declaracoes e a inferencia de largura (i(auto)/u(auto)/...) ---
// Vivem aqui porque a analise esta dividida por dominios e varios ficheiros
// precisam das mesmas regras. Nenhuma toma decisoes de otimizacao.

// Nome sem o escopo de modulo: "Main::Abs" -> "Abs".
std::string RawFunctionName(std::string_view scoped);

// Identificadores aceites em simbolos exportados e em nomes de biblioteca.
bool IsValidSymbolName(std::string_view name);
bool IsValidLibraryName(std::string_view name);

// Verdadeiro quando a expressao/assinatura usa uma classe de largura livre
// (i(auto), u(auto), f(auto), q(auto), b(auto)).
bool ContainsAnyWidth(const TypeExpression& expr);
bool TypeTextHasAnyWidth(const std::string& text);
bool SignatureHasAnyWidth(const FunctionNode& function);

// A classe pedida aceita o tipo concreto e devolve o tipo dessa classe com a
// largura do argumento (ex.: i(auto) sobre u32 -> i32).
bool WidthClassMatches(char classChar, const Type& concrete);
Type WidthClassType(char classChar, const Type& concrete);

// Combina duas inferencias da mesma classe, promovendo para a maior largura.
bool MergeInferredWidth(Type& existing, const Type& incoming);

// Casa um padrao de tipo com o tipo de um argumento, registando as larguras
// inferidas por classe ('i', 'u', 'f', 'q', 'b').
bool InferAnyWidthPattern(
    const TypeExpression& pattern,
    const Type& concrete,
    std::unordered_map<char, Type>& widths
);

// Todas as classes usadas na assinatura ficaram com uma largura inferida.
bool AllSignatureWidthsBound(
    const FunctionNode& function,
    const std::unordered_map<char, Type>& widths
);

// Mantido como ponto unico de consulta, mas sem decaimento automatico:
// buffers e arrays mantem o proprio tipo ate o local de uso.
Type DecayBufferOrArray(const Type& type, std::uint32_t pointerBits);

// Atributos de ABI ([[stdcall]]/[[fastcall]]/[[cdecl]]) e a sua contagem.
Abi AttributeAbi(const AttrList& attrs);
int AttributeAbiCount(const AttrList& attrs);

// Texto do operador de atribuicao composta ('+=', '<<=', ...), para diagnosticos.
const char* CompoundOperatorText(BinaryOperation op);

} // namespace Emux
