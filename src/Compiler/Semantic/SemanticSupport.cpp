#include <Emux/Compiler/Semantic/SemanticSupport.hpp>

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AST/Program.hpp>
#include <Emux/Compiler/Module.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>

#include <cctype>

namespace Emux
{

// Declaracoes de topo de um Program, atravessando as seccoes. O parser guarda
// cada [Nome] num SectionNode; esta funcao mantem as fases semanticas alheias
// a essa organizacao estrutural.
std::vector<Node*> TopLevelNodes(Program& program)
{
    std::vector<Node*> nodes;
    for (auto& child : program.Children)
    {
        if (!child) continue;
        if (child->GetType() == NodeType::Section)
        {
            for (auto& declaration : child->Children)
            {
                if (declaration) nodes.push_back(declaration.get());
            }
        }
        else
        {
            nodes.push_back(child.get());
        }
    }
    return nodes;
}

// "Main::Byte" -> "Main".
std::string ScopePrefixOf(const std::string& scoped)
{
    const auto separator = scoped.rfind("::");
    if (separator == std::string::npos)
    {
        return {};
    }

    return scoped.substr(0, separator);
}

// "Math::Soma" -> "Math". A identidade do modulo e sempre o primeiro
// componente, mesmo para simbolos de funcao com escopo mais fundo.
std::string ModuleOfSymbol(std::string_view symbol)
{
    const auto separator = symbol.find("::");
    if (separator == std::string_view::npos)
    {
        return {};
    }

    return std::string(symbol.substr(0, separator));
}

// O modulo de entrada e sempre "Main", mas a grafia exata e preservada:
// [Main], [main] e [MAIN] identificam todos o mesmo papel de entrada.
bool IsEntryModuleName(std::string_view name)
{
    if (name.size() != 4) return false;
    constexpr std::string_view expected = "main";
    for (std::size_t i = 0; i < name.size(); ++i)
    {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (std::tolower(c) != static_cast<unsigned char>(expected[i])) return false;
    }
    return true;
}

// Versoes livres de IsStructType/FindStruct/StructsCompatible: ValidateModuleCalls
// nao e membro do SemanticAnalyzer, mas precisa da mesma identidade nominal e
// compatibilidade estrutural usadas na copia. Os membros delegam nestas.
bool IsStructType(const SemanticContext& semantic, const Type& type)
{
    return type.Kind == TypeKind::Nominal &&
        !type.Name.empty() &&
        semantic.Structs.contains(type.Name);
}

const StructInfo* FindStruct(const SemanticContext& semantic, const Type& type)
{
    if (type.Kind != TypeKind::Nominal)
    {
        return nullptr;
    }

    const auto it = semantic.Structs.find(type.Name);
    return it == semantic.Structs.end() ? nullptr : &it->second;
}

bool StructsCompatible(
    const SemanticContext& semantic,
    const Type& dst,
    const Type& src
)
{
    const StructInfo* d = FindStruct(semantic, dst);
    const StructInfo* s = FindStruct(semantic, src);
    if (!d || !s || !d->LaidOut || !s->LaidOut)
    {
        return false;
    }

    if (d->Name == s->Name)
    {
        return true;
    }

    // [[unrestrict]] de qualquer um dos lados muda para equivalencia
    // estrutural: mesmos campos, nos mesmos offsets e com tipos iguais.
    if (d->Unrestricted || s->Unrestricted)
    {
        if (d->SizeBytes != s->SizeBytes || d->Fields.size() != s->Fields.size())
        {
            return false;
        }

        for (std::size_t i = 0; i < d->Fields.size(); ++i)
        {
            if (d->Fields[i].OffsetBytes != s->Fields[i].OffsetBytes ||
                d->Fields[i].Ty != s->Fields[i].Ty)
            {
                return false;
            }
        }

        return true;
    }

    // Replacement (ideia 2): 'src' e compativel com 'dst' se 'src' deriva de
    // 'dst' (ou de um ancestral de 'dst'). O prefixo de Base em Derived
    // ocupa os mesmos offsets, pelo que a copia por bloco dos primeiros
    // SizeBytes de dst e valida sobre a regiao de src (hierarquia sem vtable).
    // Percorre a cadeia de heranca de 'src' ate encontrar 'dst' ou esgotar.
    {
        const StructInfo* cur = s;
        while (!cur->BaseName.empty())
        {
            auto it = semantic.Structs.find(cur->BaseName);
            if (it == semantic.Structs.end())
            {
                break;
            }
            cur = &it->second;
            if (cur->Name == d->Name)
            {
                return true;
            }
        }
    }

    return false;
}

void RegisterBuiltinTypes(
    SemanticContext& semantic,
    std::uint32_t pointerBits
)
{
    const auto add = [&semantic](const char* name, const Type& underlying)
    {
        semantic.ResolvedTypes.emplace(name, Type::MakeNominal(name, underlying));
    };

    add("bool", Type::MakeUnsigned(1));
    add("usize", Type::MakeUnsigned(pointerBits));
    add("isize", Type::MakeSigned(pointerBits));
    add("uptr", Type::MakeUnsigned(pointerBits));
    add("iptr", Type::MakeSigned(pointerBits));
}

bool SymbolVisibleTo(const Module& module, std::string_view symbol)
{
    const std::string owner = ModuleOfSymbol(symbol);
    return owner.empty() ||
        owner == module.Name ||
        module.Semantic.ImportedModules.contains(owner);
}

} // namespace Emux
