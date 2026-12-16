#include <Emux/Compiler/Semantic/SemanticSupport.hpp>

#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AST/Program.hpp>
#include <Emux/Compiler/Module.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Compiler/Semantic/TypeExpression.hpp>
#include <Emux/Compiler/Semantic/TypeExpressionParser.hpp>

#include <algorithm>
#include <cctype>
#include <functional>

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

std::string RawFunctionName(std::string_view scoped)
{
    const auto separator = scoped.rfind("::");
    if (separator == std::string_view::npos)
    {
        return std::string(scoped);
    }

    return std::string(scoped.substr(separator + 2));
}

bool IsValidSymbolName(std::string_view name)
{
    if (name.empty() ||
        !(std::isalpha(static_cast<unsigned char>(name.front())) || name.front() == '_'))
    {
        return false;
    }

    for (char c : name)
    {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
        {
            return false;
        }
    }

    return true;
}

Abi AttributeAbi(const AttrList& attrs)
{
    // '[[abi(...)]]' consolida atributos de ABI contraditórios num único.
    // Aceita número (0=cdecl, 1=stdcall, 2=fastcall, 3=sysv) ou string.
    if (attrs.Has(AttrId::Abi))
    {
        const AttrValue& abiVal = attrs.TypedValue(AttrId::Abi);
        if (abiVal.ValKind == AttrValue::Kind::Int)
        {
            switch (abiVal.IntVal)
            {
                case 0: return Abi::Cdecl;
                case 1: return Abi::Stdcall;
                case 2: return Abi::Fastcall;
                case 3: return Abi::Stdcall; // sysv tratado como stdcall no x64
                default: return Abi::Cdecl;
            }
        }
        if (abiVal.ValKind == AttrValue::Kind::String)
        {
            if (const auto parsed = AbiFromString(abiVal.Raw); parsed.has_value())
                return *parsed;
        }
        if (abiVal.ValKind == AttrValue::Kind::None)
            return Abi::Cdecl;
    }

    if (attrs.Has(AttrId::Stdcall)) return Abi::Stdcall;
    if (attrs.Has(AttrId::Fastcall)) return Abi::Fastcall;
    return Abi::Cdecl;
}

int AttributeAbiCount(const AttrList& attrs)
{
    int count = 0;
    count += attrs.Has(AttrId::Stdcall) ? 1 : 0;
    count += attrs.Has(AttrId::Cdecl) ? 1 : 0;
    count += attrs.Has(AttrId::Fastcall) ? 1 : 0;
    count += attrs.Has(AttrId::Abi) ? 1 : 0;
    return count;
}

bool IsValidLibraryName(std::string_view name)
{
    if (name.empty())
    {
        return true;
    }

    for (char c : name)
    {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-' && c != '.')
        {
            return false;
        }
    }

    return true;
}

// Verdadeiro quando a expressao de tipo contem uma classe de largura livre
// (i(auto), u(auto), f(auto), q(auto), b(auto)), na forma AnyWidth.
bool ContainsAnyWidth(const TypeExpression& expr)
{
    if (expr.Kind == TypeExpressionKind::AnyWidth)
    {
        return true;
    }
    if (expr.Left && ContainsAnyWidth(*expr.Left)) return true;
    if (expr.Right && ContainsAnyWidth(*expr.Right)) return true;
    return false;
}

bool TypeTextHasAnyWidth(const std::string& text)
{
    return ContainsAnyWidth(TypeExpressionParser::Parse(text));
}

// Uma funcao cuja assinatura usa classes de largura livre e um template
// implicito: nao tem assinatura unica, e cada chamada infere as larguras.
bool SignatureHasAnyWidth(const FunctionNode& function)
{
    if (TypeTextHasAnyWidth(function.ReturnType.Text)) return true;

    for (const FunctionParameter& parameter : function.Parameters)
    {
        if (TypeTextHasAnyWidth(parameter.Type.Text)) return true;
    }

    return false;
}

// A classe i/u aceita qualquer inteiro (a inferencia escolhe a classe pedida
// e a largura do argumento); f so aceita float, q ponto fixo e b blocos.
bool WidthClassMatches(char classChar, const Type& concrete)
{
    const Type repr = concrete.Representation();

    switch (std::tolower(static_cast<unsigned char>(classChar)))
    {
        case 'i':
        case 'u': return repr.IsInteger();
        case 'f': return repr.IsFloat();
        case 'q': return repr.IsFixed();
        case 'b': return repr.IsBuffer();
        default: return false;
    }
}

Type WidthClassType(char classChar, const Type& concrete)
{
    const Type repr = concrete.Representation();

    switch (std::tolower(static_cast<unsigned char>(classChar)))
    {
        case 'i':
            return repr.IsSigned() ? concrete : Type::MakeSigned(repr.Bits);
        case 'u':
            return repr.IsUnsigned() ? concrete : Type::MakeUnsigned(repr.Bits);
        case 'f':
            return repr.IsFloat() ? concrete : Type::MakeFloat(repr.Bits);
        case 'q':
            return repr.IsFixed() ? concrete : Type::MakeFixed(repr.Bits, repr.Scale);
        case 'b':
            return concrete;
        default:
            return Type::MakeInvalid();
    }
}

// Combina duas inferencias da mesma classe (ex.: dois parametros i(auto)).
// Numeros crescem para a maior largura; blocos so combinam se forem iguais.
bool MergeInferredWidth(Type& existing, const Type& incoming)
{
    if (existing == incoming)
    {
        return true;
    }

    const Type left = existing.Representation();
    const Type right = incoming.Representation();

    if (left.IsInteger() && right.IsInteger())
    {
        if (left.IsSigned() != right.IsSigned()) return false;

        existing = left.IsSigned()
            ? Type::MakeSigned(std::max(left.Bits, right.Bits))
            : Type::MakeUnsigned(std::max(left.Bits, right.Bits));
        return true;
    }

    if (left.IsFloat() && right.IsFloat())
    {
        existing = Type::MakeFloat(std::max(left.Bits, right.Bits));
        return true;
    }

    if (left.IsFixed() && right.IsFixed())
    {
        if (left.Scale != right.Scale) return false;

        existing = Type::MakeFixed(std::max(left.Bits, right.Bits), left.Scale);
        return true;
    }

    if (left.IsBuffer() && right.IsBuffer())
    {
        return left.GetByteSize() == right.GetByteSize();
    }

    return false;
}

// Casa um padrao de tipo com o tipo concreto de um argumento, registando as
// larguras inferidas por classe. So os nos estruturais sao percorridos; os
// restantes componentes sao validados depois pela semantica normal.
bool InferAnyWidthPattern(
    const TypeExpression& pattern,
    const Type& concrete,
    std::unordered_map<char, Type>& widths
)
{
    switch (pattern.Kind)
    {
        case TypeExpressionKind::AnyWidth:
        {
            if (pattern.Text.empty()) return false;

            const char classChar = static_cast<char>(
                std::tolower(static_cast<unsigned char>(pattern.Text[0])));

            if (!WidthClassMatches(classChar, concrete)) return false;

            const Type inferred = WidthClassType(classChar, concrete);
            if (!inferred.IsValid()) return false;

            auto [it, inserted] = widths.emplace(classChar, inferred);
            return inserted || MergeInferredWidth(it->second, inferred);
        }

        case TypeExpressionKind::Alternate:
        {
            if (!pattern.Left || !pattern.Right) return false;

            auto leftWidths = widths;
            if (InferAnyWidthPattern(*pattern.Left, concrete, leftWidths))
            {
                widths = std::move(leftWidths);
                return true;
            }

            auto rightWidths = widths;
            if (InferAnyWidthPattern(*pattern.Right, concrete, rightWidths))
            {
                widths = std::move(rightWidths);
                return true;
            }

            return false;
        }

        case TypeExpressionKind::Pointer:
        {
            const Type repr = concrete.Representation();
            if (!repr.IsPointer() || !repr.SubType) return false;
            if (!pattern.Left) return false;

            return InferAnyWidthPattern(*pattern.Left, *repr.SubType, widths);
        }

        case TypeExpressionKind::Array:
        {
            const Type repr = concrete.Representation();
            if (!repr.IsArray() || !repr.SubType) return false;
            if (pattern.ArrayCount > 0 && repr.ElementCount != pattern.ArrayCount)
            {
                return false;
            }
            if (!pattern.Left) return false;

            return InferAnyWidthPattern(*pattern.Left, *repr.SubType, widths);
        }

        default:
            return true;
    }
}

// Todas as classes de largura usadas na assinatura precisam de uma inferencia:
// o retorno i(auto) so tem significado se algum parametro fixar a largura.
bool AllSignatureWidthsBound(const FunctionNode& function,
                             const std::unordered_map<char, Type>& widths)
{
    std::function<bool(const TypeExpression&)> bound =
        [&](const TypeExpression& expr) -> bool
    {
        if (expr.Kind == TypeExpressionKind::AnyWidth)
        {
            if (expr.Text.empty()) return false;
            const char classChar = static_cast<char>(
                std::tolower(static_cast<unsigned char>(expr.Text[0])));
            return widths.contains(classChar);
        }

        if (expr.Left && !bound(*expr.Left)) return false;
        if (expr.Right && !bound(*expr.Right)) return false;
        return true;
    };

    if (!bound(TypeExpressionParser::Parse(function.ReturnType.Text))) return false;

    for (const FunctionParameter& parameter : function.Parameters)
    {
        if (!bound(TypeExpressionParser::Parse(parameter.Type.Text))) return false;
    }

    return true;
}






// Um bloco b e uma regiao estatica dona; usado como valor decai para o
// endereco do primeiro byte, tal como um array em C++.
Type DecayBufferOrArray(const Type& type, std::uint32_t pointerBits)
{
    if (type.IsBuffer() || type.IsArray())
    {
        return Type::MakePointer(Type::MakeUnsigned(8), pointerBits);
    }
    return type;
}



// Texto do operador de atribuicao composta ('+=', '<<=', ...), para diagnosticos.
const char* CompoundOperatorText(BinaryOperation op)
{
    switch (op)
    {
        case BinaryOperation::Add:    return "+=";
        case BinaryOperation::Sub:    return "-=";
        case BinaryOperation::Mul:    return "*=";
        case BinaryOperation::Div:    return "/=";
        case BinaryOperation::Mod:    return "%=";
        case BinaryOperation::And:    return "&=";
        case BinaryOperation::Or:     return "|=";
        case BinaryOperation::Xor:    return "^=";
        case BinaryOperation::Lshift: return "<<=";
        case BinaryOperation::Rshift: return ">>=";
        default:                      return "?=";
    }
}
} // namespace Emux
