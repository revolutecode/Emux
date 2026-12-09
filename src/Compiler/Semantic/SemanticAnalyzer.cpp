#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>
#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/AST/ASTClone.hpp>
#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/CastNode.hpp>
#include <Emux/Compiler/AST/ControlFlowNodes.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/MemberAccessNode.hpp>
#include <Emux/Compiler/AST/ReturnNode.hpp>
#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/AST/SizeofNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/UsingNode.hpp>
#include <Emux/Compiler/Semantic/TypeParser.hpp>
#include <Emux/Utilities/BigInt.hpp>
#include <Emux/Utilities/NumericLiteral.hpp>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cctype>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Emux
{

namespace
{

// Alinhamento natural de um campo pela largura em bits (sem [[packed]]):
// <=8 -> 1, 9..16 -> 2, 17..32 -> 4, 33..64 -> 8. Acima de 64 usa 8.
std::uint32_t NaturalFieldAlign(std::uint32_t bits)
{
    if (bits <= 8) return 1;
    if (bits <= 16) return 2;
    if (bits <= 32) return 4;
    return 8;
}

std::uint32_t RoundUpTo(std::uint32_t value, std::uint32_t align)
{
    if (align <= 1) return value;
    return ((value + align - 1) / align) * align;
}

// Le o N de [[align(N)]]: decimal, potencia de dois, 1..4096. Devolve 0 quando
// invalido (o chamador diagnostica).
std::uint32_t ParseAlignValue(std::string_view text)
{
    if (text.empty()) return 0;
    std::uint32_t value = 0;
    for (char c : text)
    {
        if (c < '0' || c > '9') return 0;
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
        if (value > 4096) return 0;
    }
    if (value == 0) return 0;
    if ((value & (value - 1)) != 0) return 0;
    return value;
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

// Dependencias declaradas por cada modulo. Ciclos sao permitidos: os imports
// sao resolvidos em varias passagens sobre o projeto inteiro, pelo que A pode
// importar B enquanto B importa A sem forward declarations.
struct ModuleDependencyGraph
{
    std::unordered_map<std::string, std::unordered_set<std::string>> Imports;
    std::unordered_map<std::string, std::unordered_set<std::string>> Friends;
};

// Valida o grafo de modulos a partir das seccoes presentes nos ASTs: imports e
// amigos tem de existir. Corre tanto no pipeline normal (modulos ja agregados)
// como no runner de diagnostico (um modulo por ficheiro), por isso le as
// seccoes diretamente da AST.
void ValidateModuleGraph(
    const std::vector<Module>& modules,
    ModuleDependencyGraph& graph,
    Diagnostics& diagnostics
)
{
    struct Info
    {
        std::vector<Token> Imports;
        std::vector<Token> Friends;
    };

    std::map<std::string, Info> info;
    for (const Module& module : modules)
    {
        if (!module.Frontend.AST) continue;
        for (const auto& child : module.Frontend.AST->Children)
        {
            if (!child || child->GetType() != NodeType::Section) continue;
            const SectionNode& section = static_cast<const SectionNode&>(*child);
            Info& entry = info[section.Name.Text];
            entry.Imports.insert(
                entry.Imports.end(),
                section.Imports.begin(),
                section.Imports.end());
            entry.Friends.insert(
                entry.Friends.end(),
                section.Friends.begin(),
                section.Friends.end());
        }
    }

    if (info.empty()) return;

    for (const auto& [name, entry] : info)
    {
        for (const Token& import : entry.Imports)
        {
            // Importar o mesmo modulo duas vezes e valido: a aresta e unica.
            if (!graph.Imports[name].insert(import.Text).second) continue;

            if (!info.contains(import.Text))
            {
                diagnostics.Add(
                    DiagnosticCode::E0406_DependencyNotFound,
                    DiagnosticLevel::Error,
                    import.Location,
                    "Module '" + name + "' imports unknown module '" + import.Text + "'."
                );
            }
        }

        for (const Token& friendName : entry.Friends)
        {
            if (!graph.Friends[name].insert(friendName.Text).second) continue;
            if (!info.contains(friendName.Text))
            {
                diagnostics.Add(
                    DiagnosticCode::E0406_DependencyNotFound,
                    DiagnosticLevel::Error,
                    friendName.Location,
                    "Module '" + name + "' declares unknown friend module '" +
                    friendName.Text + "'."
                );
            }
        }
    }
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

// Um literal inteiro cabe na representacao do tipo alvo?
bool FitsLiteral(const Type& type, std::int64_t value)
{
    const Type repr = type.Representation();

    if (!repr.IsInteger())
    {
        return false;
    }

    const std::uint32_t bits = repr.Bits;

    if (value >= 0)
    {
        if (bits >= 63)
        {
            return true;
        }

        return static_cast<std::uint64_t>(value) < (std::uint64_t(1) << bits);
    }

    if (!repr.IsSigned())
    {
        return false;
    }

    if (bits >= 64)
    {
        return true;
    }

    return value >= -(std::int64_t(1) << (bits - 1));
}

std::optional<std::int64_t> LiteralValueOf(const Node& node)
{
    if (node.GetType() != NodeType::Literal)
    {
        return std::nullopt;
    }

    const auto& literal = static_cast<const LiteralNode&>(node);

    if (literal.Value.Type != TokenType::Number)
    {
        return std::nullopt;
    }

    const bool isHex =
        literal.Value.Text.size() > 2 &&
        literal.Value.Text[0] == '0' &&
        (literal.Value.Text[1] == 'x' || literal.Value.Text[1] == 'X');

    auto big = BigInt::Parse(literal.Value.Text, isHex ? 16 : 10);

    if (!big.has_value() || !big->FitsInt64())
    {
        return std::nullopt;
    }

    return big->ToInt64();
}

std::optional<BigInt> ParseNumberLiteral(const Token& value)
{
    const bool isHex =
        value.Text.size() > 2 &&
        value.Text[0] == '0' &&
        (value.Text[1] == 'x' || value.Text[1] == 'X');

    return BigInt::Parse(value.Text, isHex ? 16 : 10);
}

std::optional<BigInt> LiteralBigValueOf(const Node& node)
{
    if (node.GetType() != NodeType::Literal)
    {
        return std::nullopt;
    }

    const auto& literal = static_cast<const LiteralNode&>(node);

    if (literal.Value.Type != TokenType::Number)
    {
        return std::nullopt;
    }

    return ParseNumberLiteral(literal.Value);
}

bool IsDecimalLiteralNode(const Node& node)
{
    if (node.GetType() != NodeType::Literal)
    {
        return false;
    }

    const auto& literal = static_cast<const LiteralNode&>(node);

    return literal.Value.Type == TokenType::Number &&
        NumericLiteral::IsDecimalText(literal.Value.Text);
}

// Um literal decimal adquire o tipo do contexto (fixed/float). O texto
// mantem-se inalterado; o lowering canoniza-o mais tarde.
bool ResolveDecimalLiteral(Node& node, const Type& target)
{
    if (!IsDecimalLiteralNode(node))
    {
        return false;
    }

    const Type repr = target.Representation();

    if (!repr.IsFixed() && !repr.IsFloat())
    {
        return false;
    }

    node.EvaluatedType = target;
    return true;
}

// Tipo mínimo que representa exatamente o valor. Valores que não cabem em
// 64 bits ganham uN/iN com a bit-length exata (arredondada a bytes); o
// armazenamento em runtime usa representação multi-limb.
Type MinimalTypeForValue(const BigInt& value)
{
    if (value.FitsInt64())
    {
        const std::int64_t amount = value.ToInt64();

        if (amount >= 0)
        {
            if (amount <= 255) return Type::MakeUnsigned(8);
            if (amount <= 65535) return Type::MakeUnsigned(16);
            if (amount <= 4294967295LL) return Type::MakeUnsigned(32);
            return Type::MakeUnsigned(64);
        }

        if (amount >= -128) return Type::MakeSigned(8);
        if (amount >= -32768) return Type::MakeSigned(16);
        if (amount >= -2147483648LL) return Type::MakeSigned(32);
        return Type::MakeSigned(64);
    }

    if (value.FitsUInt64())
    {
        return Type::MakeUnsigned(64);
    }

    std::uint32_t bits = value.BitLength();
    if (value.IsNegative())
    {
        ++bits; // bit de sinal
    }

    bits = ((bits + 7) / 8) * 8;
    return value.IsNegative() ? Type::MakeSigned(bits) : Type::MakeUnsigned(bits);
}

bool IsWideInteger(const Type& type)
{
    return type.IsInteger() && type.Bits > 64;
}

// Orcamento de frame por funcao, em bytes: kMaxFrameBytes, definido em
// SemanticContext.hpp para diagnosticar em comptime frames demasiado grandes.

// Float e ponto fixo so tem codegen em x86_64; em x86 qualquer uso em runtime
// recebe um diagnostico explicito em vez de cair num caminho errado.
bool RequiresX64Runtime(const Type& type)
{
    const Type repr = type.Representation();

    if (IsWideInteger(repr) || repr.IsFloat() || repr.IsFixed())
    {
        return true;
    }

    if (repr.IsPointer() && repr.SubType)
    {
        return RequiresX64Runtime(*repr.SubType);
    }

    return false;
}

// Um literal inteiro cabe num ponto fixo q<bits>.<scale>? A parte inteira
// tem bits - scale bits com sinal.
bool FitsFixedLiteral(const Type& type, const BigInt& value)
{
    if (value.IsZero()) return true;
    if (type.Scale >= type.Bits) return false;
    return value.FitsBits(type.Bits - type.Scale, true);
}

// Um literal inteiro e representado exatamente por um float fN, sem
// arredondamento e sem estourar para infinito?
bool FitsFloatLiteral(const Type& type, const BigInt& value)
{
    if (value.IsZero()) return true;

    const std::uint64_t maxExponent =
        (std::uint64_t(1) << type.FloatExponentBits()) - 1 - type.FloatBias();

    BigInt magnitude = value.IsNegative() ? -value : value;

    if (std::uint64_t(magnitude.BitLength() - 1) > maxExponent)
    {
        return false;
    }

    // Zeros a direita nao gastam significando: 2^40 cabe num f32.
    while (true)
    {
        auto halved = magnitude.DivMod(BigInt(2));
        if (!halved.has_value() || !halved->second.IsZero())
        {
            break;
        }
        magnitude = halved->first;
    }

    return magnitude.BitLength() <= type.FloatSignificandBits();
}

bool FitsLiteral(const Type& type, const BigInt& value)
{
    const Type repr = type.Representation();

    if (repr.IsInteger())
    {
        return value.FitsBits(repr.Bits, repr.IsSigned());
    }

    if (repr.IsFixed())
    {
        return FitsFixedLiteral(repr, value);
    }

    if (repr.IsFloat())
    {
        return FitsFloatLiteral(repr, value);
    }

    return false;
}

// Conversoes implicitas que reinterpretam o valor (sinal na mesma largura ou
// categoria inteiro/ponteiro) sao erros. Estreitamentos continuam a ser avisos.
bool IsReinterpretationConversion(const Type& to, const Type& from)
{
    if (to.IsInteger() && from.IsInteger())
    {
        return to.Bits == from.Bits && to.IsSigned() != from.IsSigned();
    }

    if ((to.IsPointer() && from.IsInteger()) ||
        (to.IsInteger() && from.IsPointer()))
    {
        return true;
    }

    return false;
}

// Mudanca de sinal com a mesma largura: o valor e reinterpretado (u32 max ->
// i32 -1). Os chamadores tratam isto como erro, exceto quando a constante cabe
// no alvo.
bool IsSignednessMismatch(const Type& to, const Type& from)
{
    return to.IsInteger() && from.IsInteger() &&
           to.Bits == from.Bits && to.IsSigned() != from.IsSigned();
}

// Aplica a semântica de largura fixa do tipo: o resultado é sempre tomado
// módulo 2^bits, como em runtime, inclusive nos tipos multi-limb.
BigInt WrapValue(const BigInt& value, const Type& type)
{
    if (!type.IsValid() || !type.IsInteger() ||
        type.Bits == 0)
    {
        return value;
    }

    return value.WrappedTo(type.Bits, type.IsSigned());
}

std::optional<BigInt> ApplyBinaryConst(
    BinaryOperation operation,
    const BigInt& leftValue,
    const BigInt& rightValue,
    const Type& type
)
{
    if (!type.IsValid() || !type.IsInteger())
    {
        return std::nullopt;
    }

    const BigInt left = WrapValue(leftValue, type);
    const BigInt right = WrapValue(rightValue, type);

    switch (operation)
    {
        case BinaryOperation::Add:
            return WrapValue(left + right, type);
        case BinaryOperation::Sub:
            return WrapValue(left - right, type);
        case BinaryOperation::Mul:
            return WrapValue(left * right, type);
        case BinaryOperation::Div:
        {
            auto divided = left.DivMod(right);
            if (!divided.has_value())
            {
                return std::nullopt;
            }
            return WrapValue(divided->first, type);
        }
        case BinaryOperation::Mod:
        {
            // O resto segue o sinal do dividendo, como em C.
            auto divided = left.DivMod(right);
            if (!divided.has_value())
            {
                return std::nullopt;
            }
            return WrapValue(divided->second, type);
        }
        case BinaryOperation::Xor:
            return WrapValue(left ^ right, type);
        case BinaryOperation::And:
            return WrapValue(left & right, type);
        case BinaryOperation::Or:
            return WrapValue(left | right, type);
        case BinaryOperation::Lshift:
        case BinaryOperation::Rshift:
        {
            constexpr std::uint64_t maxShift = 1ull << 20;

            if (!right.FitsUInt64())
            {
                return std::nullopt;
            }

            const std::uint64_t count = right.ToUInt64();
            if (count > maxShift)
            {
                return std::nullopt;
            }

            BigInt shifted = operation == BinaryOperation::Lshift
                ? left.Shl(static_cast<std::uint32_t>(count))
                : (type.IsSigned()
                    ? left.ShrArithmetic(static_cast<std::uint32_t>(count))
                    : left.Shr(static_cast<std::uint32_t>(count)));

            return WrapValue(shifted, type);
        }
        // Comparacoes e logicos nao sao dobrados aqui: EvaluateConstExpr trata
        // os operadores relacionais separadamente e && / || ficam para o
        // percurso normal da AST.
        case BinaryOperation::Eq:
        case BinaryOperation::Ne:
        case BinaryOperation::Lt:
        case BinaryOperation::Gt:
        case BinaryOperation::Le:
        case BinaryOperation::Ge:
        case BinaryOperation::LogicalAnd:
        case BinaryOperation::LogicalOr:
            return std::nullopt;
    }

    return std::nullopt;
}

std::optional<BigInt> ApplyUnaryConst(
    UnaryOperation operation,
    const BigInt& value,
    const Type& type
)
{
    switch (operation)
    {
        case UnaryOperation::Neg:
            return WrapValue(-value, type);
        case UnaryOperation::Not:
            return WrapValue(~value, type);
        case UnaryOperation::LogicalNot:
            return BigInt::FromUInt64(value.IsZero() ? 1 : 0);
        default:
            return std::nullopt;
    }
}

std::optional<BigInt> EvaluateConstExpr(const Node& node)
{
    if (node.FoldedValue.has_value())
    {
        return node.FoldedValue;
    }

    if (node.GetType() == NodeType::Literal)
    {
        return LiteralBigValueOf(node);
    }

    if (node.GetType() == NodeType::Binary)
    {
        const auto& binary = static_cast<const BinaryNode&>(node);

        if (binary.Children.size() < 2 || !binary.Children[0] || !binary.Children[1])
        {
            return std::nullopt;
        }

        const auto left = EvaluateConstExpr(*binary.Children[0]);
        const auto right = EvaluateConstExpr(*binary.Children[1]);

        if (!left || !right)
        {
            return std::nullopt;
        }

        return ApplyBinaryConst(
            binary.Operation,
            *left,
            *right,
            binary.EvaluatedType
        );
    }

    if (node.GetType() == NodeType::Unary)
    {
        const auto& unary = static_cast<const UnaryNode&>(node);

        if (unary.Children.empty() || !unary.Children[0])
        {
            return std::nullopt;
        }

        const auto value = EvaluateConstExpr(*unary.Children[0]);
        if (!value)
        {
            return std::nullopt;
        }

        return ApplyUnaryConst(unary.Operation, *value, unary.EvaluatedType);
    }

    return std::nullopt;
}

// Um inteiro constante zero e o unico valor que converte implicitamente para
// ponteiro (ponteiro nulo); qualquer outro inteiro exige cast explicito.
bool IsNullPointerConstant(const Node& node)
{
    const auto value = EvaluateConstExpr(node);
    return value.has_value() && value->IsZero();
}

// Dobra a expressão e, se o tipo ainda for >64 bits mas o valor couber num
// tipo menor, estreita o tipo. Nunca alarga: o tipo de uma expressão com
// operandos largos é o tipo comum das suas partes.
void FoldConstant(Node& node)
{
    if (!node.EvaluatedType.IsInteger())
    {
        return;
    }

    const auto value = EvaluateConstExpr(node);
    if (!value.has_value())
    {
        return;
    }

    node.FoldedValue = *value;

    if (node.EvaluatedType.Bits > 64)
    {
        const Type minimal = MinimalTypeForValue(*value);
        if (minimal.Bits < node.EvaluatedType.Bits)
        {
            node.EvaluatedType = minimal;
        }
    }
}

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

SemanticAnalyzer::SemanticAnalyzer(
    Program& program,
    SemanticContext& semantic,
    Diagnostics& diagnostics,
    std::uint32_t pointerBits,
    TypeContext* types
):
    m_Program(program),
    m_Semantic(semantic),
    m_Diagnostics(diagnostics),
    m_PointerBits(pointerBits),
    m_Types(types)
{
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

void SemanticAnalyzer::RegisterTypeAliases()
{
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Using)
        {
            continue;
        }

        UsingNode& alias = static_cast<UsingNode&>(*child);
        const std::string key = alias.Name.Text;

        const auto separator = key.rfind("::");
        const std::string simple = separator == std::string::npos
            ? key
            : key.substr(separator + 2);

        if (simple == "bool" || simple == "usize" || simple == "isize" ||
            simple == "uptr" || simple == "iptr")
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                alias.Name.Location,
                "Type alias '" + alias.Name.Text + "' cannot redefine a built-in type."
            );
            continue;
        }

        if (m_Semantic.TypeAliases.contains(key) || m_Semantic.ResolvedTypes.contains(key))
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0202_RedeclaredSymbol,
                DiagnosticLevel::Error,
                alias.Name.Location,
                "Type alias '" + alias.Name.Text + "' already defined."
            );
            continue;
        }

        if (alias.Attrs.Has(AttrId::Restrict) && alias.Attrs.Has(AttrId::Unrestrict))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Warning,
                alias.Name.Location,
                "'" + alias.Name.Text + "' has both [[restrict]] and [[unrestrict]]; [[restrict]] wins."
            );
        }

        TypeAliasDefinition definition;
        definition.Name = alias.Name.Text;
        definition.Target = alias.Type.Text;
        definition.Scope = ScopePrefixOf(alias.Name.Text);
        definition.Unrestricted =
            alias.Attrs.Has(AttrId::Unrestrict) && !alias.Attrs.Has(AttrId::Restrict);
        definition.Location = alias.Name.Location;

        m_Semantic.TypeAliases.emplace(key, std::move(definition));
    }
}

std::optional<Type> SemanticAnalyzer::ResolveAlias(
    const std::string& key,
    int depth
)
{
    if (auto it = m_Semantic.ResolvedTypes.find(key); it != m_Semantic.ResolvedTypes.end())
    {
        return it->second.IsValid() ? std::optional<Type>(it->second) : std::nullopt;
    }

    auto definition = m_Semantic.TypeAliases.find(key);
    if (definition == m_Semantic.TypeAliases.end())
    {
        return std::nullopt;
    }

    if (depth > 64 || !m_ResolvingAliases.insert(key).second)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            definition->second.Location,
            "Circular type alias '" + key + "'."
        );
        m_Semantic.ResolvedTypes.emplace(key, Type::MakeInvalid());
        return std::nullopt;
    }

    auto underlying = ResolveType(definition->second.Target, definition->second.Scope);
    m_ResolvingAliases.erase(key);

    if (!underlying.has_value() || !underlying->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            definition->second.Location,
            "Unknown or invalid type '" + definition->second.Target +
            "' in using '" + key + "'."
        );
        m_Semantic.ResolvedTypes.emplace(key, Type::MakeInvalid());
        return std::nullopt;
    }

    // O nome vive na propria identidade: o using e um tipo distinto mesmo
    // que a representacao seja igual a de outro.
    Type resolved = definition->second.Unrestricted
        ? *underlying
        : Type::MakeNominal(definition->second.Name, *underlying);

    m_Semantic.ResolvedTypes.emplace(key, resolved);
    return resolved;
}

std::optional<Type> SemanticAnalyzer::ResolveNamedType(
    std::string_view name,
    const std::string& scope
)
{
    const std::string base = std::string(name);

    if (!scope.empty())
    {
        const std::string scoped = scope + "::" + base;
        if (m_Semantic.ResolvedTypes.contains(scoped) || m_Semantic.TypeAliases.contains(scoped))
        {
            return ResolveAlias(scoped, 0);
        }
    }

    if (m_Semantic.ResolvedTypes.contains(base) || m_Semantic.TypeAliases.contains(base))
    {
        return ResolveAlias(base, 0);
    }

    // Fora do escopo: aceita um using de nome simples unico.
    std::optional<std::string> unique;
    for (const auto& [key, definition] : m_Semantic.TypeAliases)
    {
        (void)definition;

        const auto separator = key.rfind("::");
        const std::string simple = separator == std::string::npos
            ? key
            : key.substr(separator + 2);

        if (simple != base)
        {
            continue;
        }

        if (unique.has_value())
        {
            return std::nullopt; // ambiguo entre escopos
        }

        unique = key;
    }

    if (unique.has_value())
    {
        return ResolveAlias(*unique, 0);
    }

    return std::nullopt;
}

std::optional<Type> SemanticAnalyzer::ResolveType(
    std::string_view text,
    const std::string& scope
)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    {
        text.remove_prefix(1);
    }

    // TypeAnalyzer(1): se o tipo e obvio e independente de contexto, o
    // TypeContext ja tem a resposta (incluindo ponteiros/arrays literais).
    if (m_Types)
    {
        if (const TypeAnalysis* analysis = m_Types->Find(text);
            analysis && analysis->IsResolved())
        {
            return analysis->Resolved;
        }
    }

    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    {
        text.remove_suffix(1);
    }

    std::size_t stars = 0;
    while (!text.empty() && text.back() == '*')
    {
        text.remove_suffix(1);
        ++stars;
    }

    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    {
        text.remove_suffix(1);
    }

    if (text.empty())
    {
        return std::nullopt;
    }

    // Parametro de tipo de template (ex: 'T' em 'Foo<T>(T x) T'). O sufixo de
    // ponteiros ja foi removido acima e volta a ser aplicado no fim, por isso
    // 'T*' funciona do mesmo modo que 'i32*'.
    std::optional<Type> base;
    if (!m_TemplateTypeParams.empty())
    {
        auto it = m_TemplateTypeParams.find(std::string(text));
        if (it != m_TemplateTypeParams.end())
        {
            base = it->second;
        }
    }

    if (!base.has_value())
    {
        base = TypeParser::Parse(text, m_PointerBits);
    }

    if (!base.has_value() || !base->IsValid())
    {
        // Sufixo de array sobre tipo nominal (ex.: Row[2]): separa o [N] e
        // resolve o tipo base como usando/struct nominal.
        std::uint32_t arrayCount = 0;
        std::string_view baseText = text;
        if (text.ends_with(']'))
        {
            const std::size_t bracket = text.find_last_of('[');
            if (bracket != std::string_view::npos && bracket > 0)
            {
                std::string_view countText = text.substr(
                    bracket + 1, text.size() - bracket - 2
                );
                if (!countText.empty())
                {
                    std::uint64_t count = 0;
                    auto countResult = std::from_chars(
                        countText.data(),
                        countText.data() + countText.size(),
                        count
                    );
                    if (countResult.ec == std::errc{} &&
                        countResult.ptr == countText.data() + countText.size() &&
                        count > 0 && count <= 1000000)
                    {
                        arrayCount = static_cast<std::uint32_t>(count);
                        baseText = text.substr(0, bracket);
                    }
                }
            }
        }

        if (arrayCount > 0)
        {
            auto named = ResolveType(std::string(baseText), scope);
            if (named.has_value() && named->IsValid())
            {
                base = Type::MakeArray(*named, arrayCount);
            }
        }

        if (!base.has_value() || !base->IsValid())
        {
            base = ResolveNamedType(text, scope);
        }
    }

    // Tipo de template ainda nao resolvido (ex.: 'T' em 'Foo<T>(T x) T').
    // Cria um Nominal apontando para invalido que sera substituido pelo tipo
    // concreto em tempo de compilacao quando a funcao generica for instanciada.
    // So aplica a identificadores puros (apenas letras e underscores, sem
    // dígitos) para nao mascarar erros de tipos primitivos ou usings escritos
    // errado (ex.: 'u4294967296' nao e um template param, e um tipo invalido).
    if (!base.has_value() || !base->IsValid())
    {
        bool simpleIdent = !text.empty() &&
            (std::isalpha(static_cast<unsigned char>(text.front())) ||
             text.front() == '_');
        if (simpleIdent)
        {
            for (char c : text)
            {
                // So letras e underscores: dígitos significam que parece um
                // tipo numerico (ex.: u4294967296) e nao um template param.
                if (!std::isalpha(static_cast<unsigned char>(c)) && c != '_')
                {
                    simpleIdent = false;
                    break;
                }
            }
        }
        if (simpleIdent)
        {
            base = Type::MakeTemplateParam(text);
        }
    }

    if (!base.has_value() || !base->IsValid())
    {
        return std::nullopt;
    }

    for (std::size_t i = 0; i < stars; ++i)
    {
        base = Type::MakePointer(*base, m_PointerBits);
    }

    return base;
}

void SemanticAnalyzer::RegisterEnums()
{
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Enum)
        {
            continue;
        }

        AnalyzeEnum(*static_cast<EnumNode*>(child));
    }
}

void SemanticAnalyzer::RegisterStructs()
{
    m_StructNodes.clear();

    // Primeira passagem: regista o nome de cada struct (tipo placeholder) para
    // que um campo de struct aninhada resolva independentemente da ordem.
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Struct)
        {
            continue;
        }

        StructNode& node = static_cast<StructNode&>(*child);
        const std::string key = node.Name.Text;

        if (m_Semantic.Structs.contains(key) ||
            m_Semantic.TypeAliases.contains(key) ||
            m_Semantic.ResolvedTypes.contains(key))
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0202_RedeclaredSymbol,
                DiagnosticLevel::Error,
                node.Name.Location,
                "Type '" + node.Name.Text + "' already defined."
            );
            continue;
        }

        StructInfo info;
        info.Name = key;
        info.Packed = node.Attrs.Has(AttrId::Packed);
        info.IsExported = node.IsExported;
        info.Unrestricted =
            node.Attrs.Has(AttrId::Unrestrict) && !node.Attrs.Has(AttrId::Restrict);
        // Replacement (ideia 2): regista o nome da base se houver ':'
        if (node.BaseName.has_value())
        {
            info.BaseName = node.BaseName->Text;
        }

        m_Semantic.Structs.emplace(key, std::move(info));
        m_Semantic.ResolvedTypes.emplace(key, Type::MakeNominal(key, Type::MakeBuffer(0)));
        m_StructNodes.emplace(key, &node);
    }

    // Segunda passagem: calcula os layouts (recursivo para structs aninhadas).
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Struct)
        {
            continue;
        }

        ComputeStructLayout(static_cast<StructNode&>(*child));
    }
}

void SemanticAnalyzer::ComputeStructLayout(
    StructNode& node
)
{
    const std::string key = node.Name.Text;
    auto infoIt = m_Semantic.Structs.find(key);
    if (infoIt == m_Semantic.Structs.end())
    {
        return; // nome duplicado, ja diagnosticado
    }

    StructInfo& info = infoIt->second;
    if (info.LaidOut)
    {
        return;
    }

    if (!m_ComputingStructs.insert(key).second)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Circular struct layout: '" + node.Name.Text + "' contains itself by value."
        );
        return;
    }

    const std::string scope = ScopePrefixOf(node.Name.Text);
    const bool packed = info.Packed;

    std::uint32_t alignOverride = 0;
    if (node.Attrs.Has(AttrId::Align))
    {
        alignOverride = ParseAlignValue(node.Attrs.Value(AttrId::Align));
        if (alignOverride == 0)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "[[align(N)]] on struct '" + node.Name.Text +
                "' requires a power-of-two byte count between 1 and 4096."
            );
        }
    }

    std::uint32_t offset = 0;
    std::uint32_t maxFieldAlign = 1;
    bool failed = false;
    std::vector<StructField> fields;

    // Replacement (ideia 2): se a struct tem base, garante o layout da base
    // e prefixa todos os seus campos com os mesmos offsets (hierarquia sem
    // vtable, Zero Runtime Bloat). A base deve estar no mesmo modulo ou ser
    // exportada; ciclos sao detetados pelo m_ComputingStructs ja activo.
    if (!info.BaseName.empty())
    {
        // Resolve o nome da base: pode ser simples ('base') ou qualificado
        // ('modulo::base'). Primeiro tenta com o escopo atual como prefixo
        // (scope nao inclui '::'); se falhar, usa o nome literal (pode ja
        // estar qualificado na fonte como 'Modulo::Base').
        std::string baseKey = scope.empty()
            ? info.BaseName
            : scope + "::" + info.BaseName;
        if (!m_Semantic.Structs.contains(baseKey))
        {
            baseKey = info.BaseName; // ja qualificado na fonte
        }

        auto baseNodeIt = m_StructNodes.find(baseKey);
        if (baseNodeIt == m_StructNodes.end())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Base struct '" + info.BaseName + "' not found for '" +
                node.Name.Text + "'."
            );
            m_ComputingStructs.erase(key);
            m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
            node.EvaluatedType = Type::MakeInvalid();
            return;
        }

        // Garante que o layout da base esta calculado (detecta ciclos).
        ComputeStructLayout(*baseNodeIt->second);

        const auto baseInfoIt = m_Semantic.Structs.find(baseKey);
        if (baseInfoIt == m_Semantic.Structs.end() ||
            !baseInfoIt->second.LaidOut)
        {
            // Ciclo ou base invalida: ja diagnosticado acima
            m_ComputingStructs.erase(key);
            m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
            node.EvaluatedType = Type::MakeInvalid();
            return;
        }

        // Actualiza o BaseName canonico (pode ter sido resolvido por escopo)
        info.BaseName = baseKey;

        const StructInfo& base = baseInfoIt->second;
        // Prefixa todos os campos da base com os seus offsets originais.
        for (const StructField& bf : base.Fields)
        {
            fields.push_back(bf);
        }
        offset = base.SizeBytes;
        maxFieldAlign = std::max(maxFieldAlign, base.Align);
    }

    for (auto& field : node.Fields)
    {
        auto resolved = ResolveType(field.Type.Text, scope);
        if (!resolved.has_value() || !resolved->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                field.Type.Location,
                "Unknown or invalid type '" + field.Type.Text +
                "' in field '" + field.Name.Text + "' of struct '" + node.Name.Text + "'."
            );
            failed = true;
            continue;
        }

        Type fieldType = *resolved;

        if (fieldType.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                field.Type.Location,
                "Field '" + field.Name.Text + "' cannot have void type."
            );
            failed = true;
            continue;
        }

        // Campo de struct aninhada: garante o layout e atualiza o tipo, que
        // ainda era o placeholder de tamanho zero da primeira passagem.
        if (IsStructType(fieldType))
        {
            const std::string nestedKey = fieldType.Name;
            if (auto nestedNode = m_StructNodes.find(nestedKey); nestedNode != m_StructNodes.end())
            {
                ComputeStructLayout(*nestedNode->second);
            }
            if (auto updated = m_Semantic.ResolvedTypes.find(nestedKey);
                updated != m_Semantic.ResolvedTypes.end() && updated->second.IsValid())
            {
                fieldType = updated->second;
            }
        }

        std::uint32_t fieldAlign;
        if (field.Attrs.Has(AttrId::Align))
        {
            fieldAlign = ParseAlignValue(field.Attrs.Value(AttrId::Align));
            if (fieldAlign == 0)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    field.Name.Location,
                    "[[align(N)]] on field '" + field.Name.Text +
                    "' requires a power-of-two byte count between 1 and 4096."
                );
                fieldAlign = packed ? 1 : NaturalFieldAlign(fieldType.IsArray() ? fieldType.SubType->Bits : fieldType.Bits);
            }
        }
        else if (const StructInfo* nested = FindStruct(fieldType))
        {
            fieldAlign = packed ? 1 : nested->Align;
        }
        else if (fieldType.IsArray())
        {
            // Array T[N]: alinha pelo elemento, nao pelo tamanho total.
            fieldAlign = packed ? 1 : NaturalFieldAlign(fieldType.SubType->Bits);
        }
        else
        {
            fieldAlign = packed ? 1 : NaturalFieldAlign(fieldType.Bits);
        }

        maxFieldAlign = std::max(maxFieldAlign, fieldAlign);
        offset = RoundUpTo(offset, fieldAlign);

        StructField resolvedField;
        resolvedField.Name = field.Name.Text;
        resolvedField.Ty = fieldType;
        resolvedField.OffsetBytes = offset;
        fields.push_back(std::move(resolvedField));

        offset += fieldType.GetByteSize();
    }

    m_ComputingStructs.erase(key);

    if (failed)
    {
        m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    if (fields.empty())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Struct '" + node.Name.Text + "' must have at least one field."
        );
        m_Semantic.ResolvedTypes[key] = Type::MakeInvalid();
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    // Sem [[packed]] o alinhamento da struct e o maior dos membros, com o piso
    // da palavra nativa (8 em x64, 4 em x86); [[align(N)]] força esse valor.
    const std::uint32_t nativeWord = m_PointerBits / 8;
    const std::uint32_t structAlign = alignOverride != 0
        ? alignOverride
        : (packed ? 1 : std::max(maxFieldAlign, nativeWord));

    info.Fields = std::move(fields);
    info.Align = structAlign;
    info.SizeBytes = RoundUpTo(offset, structAlign);
    info.LaidOut = true;

    node.EvaluatedType = Type::MakeNominal(key, Type::MakeBuffer(info.SizeBytes * 8));
    m_Semantic.ResolvedTypes[key] = node.EvaluatedType;
}

bool SemanticAnalyzer::IsStructType(
    const Type& type
) const
{
    return Emux::IsStructType(m_Semantic, type);
}

const StructInfo* SemanticAnalyzer::FindStruct(
    const Type& type
) const
{
    return Emux::FindStruct(m_Semantic, type);
}

bool SemanticAnalyzer::StructsCompatible(
    const Type& dst,
    const Type& src
) const
{
    return Emux::StructsCompatible(m_Semantic, dst, src);
}

Type SemanticAnalyzer::AnalyzeMember(
    MemberAccessNode& node
)
{
    if (node.Children.empty() || !node.Children[0])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    Type baseType = AnalyzeExpression(*node.Children[0]);
    if (baseType.IsPointer() && baseType.Pointee())
    {
        baseType = *baseType.Pointee();
    }
    const StructInfo* info = FindStruct(baseType);

    if (!info || !info->LaidOut)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Cannot access field '" + node.FieldName.Text + "' on '" +
            baseType.DisplayName() + "'; expected a struct."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    const StructField* field = nullptr;
    for (const auto& candidate : info->Fields)
    {
        if (candidate.Name == node.FieldName.Text)
        {
            field = &candidate;
            break;
        }
    }

    if (!field)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.FieldName.Location,
            "Struct '" + info->Name + "' has no field '" + node.FieldName.Text + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    node.FieldOffsetBytes = field->OffsetBytes;
    node.EvaluatedType = field->Ty;
    return node.EvaluatedType;
}

bool SemanticAnalyzer::AnalyzeAggregate(
    AggregateNode& node,
    const Type& structType
)
{
    const StructInfo* info = FindStruct(structType);
    if (!info || !info->LaidOut)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Aggregate initializer requires a struct type; got '" +
            structType.DisplayName() + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return false;
    }

    node.EvaluatedType = structType;

    if (node.Children.size() != info->Fields.size())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Aggregate has " + std::to_string(node.Children.size()) +
            " element(s) but struct '" + info->Name + "' has " +
            std::to_string(info->Fields.size()) + " field(s)."
        );
        return false;
    }

    bool ok = true;
    node.FieldOffsets.clear();
    node.FieldTypes.clear();

    for (std::size_t i = 0; i < info->Fields.size(); ++i)
    {
        const StructField& field = info->Fields[i];
        Node& element = *node.Children[i];

        node.FieldOffsets.push_back(field.OffsetBytes);
        node.FieldTypes.push_back(field.Ty);

        // Campo struct: aceita um agregado aninhado ou a copia de uma struct
        // compativel (nominal, ou estrutural com [[unrestrict]]).
        if (IsStructType(field.Ty))
        {
            if (element.GetType() == NodeType::Aggregate)
            {
                ok = AnalyzeAggregate(static_cast<AggregateNode&>(element), field.Ty) && ok;
                continue;
            }

            if (element.GetType() == NodeType::VariableCall)
            {
                auto& var = static_cast<VariableCallNode&>(element);
                        const auto found = m_Semantic.Variables.find(var.Name.Text);

                if (found != m_Semantic.Variables.end() && IsStructType(found->second))
                {
                    var.EvaluatedType = found->second;

                    if (!StructsCompatible(field.Ty, found->second))
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            element.GetLocation(),
                            "Cannot initialize field '" + field.Name + "' from '" +
                            var.Name.Text + "'; distinct struct types need [[unrestrict]] "
                            "for structural equivalence."
                        );
                        ok = false;
                    }
                    else if (found->second.GetByteSize() > field.Ty.GetByteSize())
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            element.GetLocation(),
                            "Struct '" + var.Name.Text + "' of " +
                            std::to_string(found->second.GetByteSize()) +
                            " bytes does not fit in field '" + field.Name + "' of " +
                            std::to_string(field.Ty.GetByteSize()) + " bytes."
                        );
                        ok = false;
                    }
                    continue;
                }
            }

            AnalyzeExpression(element);
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.GetLocation(),
                "Field '" + field.Name + "' is a struct; expected '{ .. }' or a "
                "compatible struct variable."
            );
            ok = false;
            continue;
        }

        // Campo escalar: mesma verificacao de encaixe dos locais (intervalo de
        // constantes, sinal e reinterpretacao), com o tipo do campo como alvo.
        Type exprType = AnalyzeExpression(element);

        if (field.Ty.IsValid() && IsDecimalLiteralNode(element) &&
            ResolveDecimalLiteral(element, field.Ty))
        {
            exprType = field.Ty;
        }

        if (!exprType.IsValid() || exprType.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.GetLocation(),
                "Cannot initialize field '" + field.Name + "' with this expression."
            );
            ok = false;
            continue;
        }

        bool compatible = field.Ty.CanAssignFrom(exprType);

        if (!compatible && field.Ty.IsPointer() && exprType.IsInteger() &&
            IsNullPointerConstant(element))
        {
            compatible = true;
        }

        bool outOfRange = false;
        bool constantFits = false;
        if (field.Ty.IsNumeric())
        {
            if (const auto value = EvaluateConstExpr(element); value.has_value())
            {
                constantFits = FitsLiteral(field.Ty, *value);

                if (!constantFits)
                {
                    compatible = false;
                    outOfRange = true;
                }
            }
        }

        if (!compatible)
        {
            if (outOfRange)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    element.GetLocation(),
                    "Constant value does not fit in type '" + field.Ty.DisplayName() +
                    "' for field '" + field.Name + "'."
                );
                ok = false;
            }
            else
            {
                const DiagnosticLevel level =
                    IsReinterpretationConversion(field.Ty, exprType)
                        ? DiagnosticLevel::Error
                        : DiagnosticLevel::Warning;

                m_Diagnostics.Add(
                    level,
                    element.GetLocation(),
                    "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                    field.Ty.DisplayName() + "' in aggregate field '" + field.Name + "'."
                );

                if (level == DiagnosticLevel::Error)
                {
                    ok = false;
                }
            }
        }
        else if (IsSignednessMismatch(field.Ty, exprType) && !constantFits)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.GetLocation(),
                "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                field.Ty.DisplayName() + "' reinterprets the value; use an explicit cast."
            );
            ok = false;
        }
    }

    return ok;
}

std::optional<std::string> SemanticAnalyzer::ResolveEnumElement(
    const std::string& name
) const
{
    if (m_Semantic.EnumElements.contains(name))
    {
        return name;
    }

    // Dentro do proprio enum o parser qualifica com o escopo ('main::A'), mas o
    // elemento vive em 'main::mixed::A'. Tenta-se primeiro o enum em analise.
    if (!m_CurrentEnumKey.empty())
    {
        const auto separator = name.rfind("::");
        const std::string key = m_CurrentEnumKey + "::" +
            (separator == std::string::npos ? name : name.substr(separator + 2));

        if (m_Semantic.EnumElements.contains(key))
        {
            return key;
        }
    }

    // 'Color::Red' chega do parser como 'color::Red', sem o escopo do enum.
    // Aceita-se quando o sufixo identifica um unico elemento.
    const std::string suffix = "::" + name;
    std::optional<std::string> unique;

    for (const auto& [key, info] : m_Semantic.EnumElements)
    {
        (void)info;

        if (key.size() <= suffix.size() ||
            key.compare(key.size() - suffix.size(), suffix.size(), suffix) != 0)
        {
            continue;
        }

        if (unique.has_value())
        {
            return std::nullopt; // ambiguo entre escopos
        }

        unique = key;
    }

    return unique;
}

void SemanticAnalyzer::AnalyzeEnum(
    EnumNode& node
)
{
    // Nomeado: 'escopo::nome'. Anonimo: a chave e apenas o escopo, e os
    // elementos ficam diretamente nele.
    const std::string enumKey = node.Name.Text;
    const std::string scope = node.IsAnonymous ? enumKey : ScopePrefixOf(enumKey);

    const auto underlying = ResolveType(node.ElementType.Text, scope);

    if (!underlying.has_value() || !underlying->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.ElementType.Location,
            "Unknown or invalid type '" + node.ElementType.Text + "' in enum."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    Type elementType = *underlying;

    if (!node.IsAnonymous)
    {
        if (m_Semantic.TypeAliases.contains(enumKey) ||
            m_Semantic.ResolvedTypes.contains(enumKey))
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0202_RedeclaredSymbol,
                DiagnosticLevel::Error,
                node.Name.Location,
                "Type '" + node.Name.Text + "' already defined."
            );
            return;
        }

        // O enum e um using restrito sobre o tipo dos elementos: [[unrestrict]]
        // remove-lhe a identidade, exatamente como num using.
        TypeAliasDefinition definition;
        definition.Name = node.Name.Text;
        definition.Target = node.ElementType.Text;
        definition.Scope = scope;
        definition.Unrestricted =
            node.Attrs.Has(AttrId::Unrestrict) && !node.Attrs.Has(AttrId::Restrict);
        definition.Location = node.Name.Location;

        m_Semantic.TypeAliases.emplace(enumKey, std::move(definition));

        if (const auto nominal = ResolveAlias(enumKey, 0); nominal.has_value())
        {
            elementType = *nominal;
        }
    }

    node.EvaluatedType = elementType;

    if (m_PointerBits == 32 && RequiresX64Runtime(elementType))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.ElementType.Location,
            "Enum de tipo '" + elementType.DisplayName() +
            "' exige x86_64; inteiros largos, float e ponto fixo nao tem runtime em x86."
        );
    }

    // Somar e exato em inteiros e ponto fixo, cujo valor e um inteiro
    // escalado. Float, ponteiro e buffer exigem valor explicito em cada
    // elemento.
    const bool incrementable = elementType.IsInteger() || elementType.IsFixed();

    std::optional<BigInt> step;
    if (incrementable)
    {
        step = BigInt(1);
    }

    if (node.Attrs.Has(AttrId::Step))
    {
        const std::string text(node.Attrs.Value(AttrId::Step));

        if (text == "off")
        {
            step.reset();
        }
        else if (!incrementable)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Enum of type '" + elementType.DisplayName() +
                "' has no auto-increment; remove [[step]] and give every element a value."
            );
        }
        else if (const auto parsed = BigInt::Parse(text, 10); parsed.has_value())
        {
            step = *parsed;
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "[[step]] expects an integer or 'off', got '" + text + "'."
            );
        }
    }

    std::optional<BigInt> next =
        step.has_value() ? std::optional<BigInt>(BigInt(0)) : std::nullopt;

    m_CurrentEnumKey = enumKey;

    for (EnumElement& element : node.Elements)
    {
        element.Key = enumKey + "::" + element.Name.Text;
        element.EvaluatedType = elementType;

        if (m_Semantic.Variables.contains(element.Key) ||
            m_Semantic.EnumElements.contains(element.Key))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.Name.Location,
                "Enum element '" + element.Name.Text + "' is already defined."
            );
            continue;
        }

        std::optional<BigInt> value;

        if (element.Value)
        {
            if (elementType.IsBuffer())
            {
                if (element.Value->GetType() != NodeType::Literal ||
                    static_cast<const LiteralNode&>(*element.Value).Value.Type != TokenType::String)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "Enum element '" + element.Name.Text +
                        "' of buffer type must be a string literal."
                    );
                    continue;
                }

                const auto& literal = static_cast<const LiteralNode&>(*element.Value);
                const std::size_t required = literal.Value.Text.size() + 1;
                const std::uint32_t capacity = elementType.GetByteSize();

                if (required > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "String literal of " + std::to_string(required) +
                        " bytes does not fit in enum element '" + element.Name.Text +
                        "' of " + std::to_string(capacity) + " bytes."
                    );
                    continue;
                }
            }
            else if (!elementType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    element.Name.Location,
                    "Enum of type '" + elementType.DisplayName() +
                    "' is not supported; use an integer, float, fixed-point or buffer type."
                );
                continue;
            }
            else
            {
                (void)AnalyzeExpression(*element.Value);
                FoldConstant(*element.Value);

                value = EvaluateConstExpr(*element.Value);

                if (!value.has_value())
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "Enum element '" + element.Name.Text +
                        "' must be a compile-time constant."
                    );
                    continue;
                }

                if (!FitsLiteral(elementType, *value))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "Value of enum element '" + element.Name.Text +
                        "' is not exactly representable in '" +
                        elementType.DisplayName() + "'."
                    );
                    continue;
                }
            }
        }
        else if (next.has_value() && step.has_value())
        {
            value = *next;

            if (!FitsLiteral(elementType, *value))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    element.Name.Location,
                    "Auto-incremented value of enum element '" + element.Name.Text +
                    "' is not exactly representable in '" + elementType.DisplayName() + "'."
                );
                continue;
            }
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.Name.Location,
                "Enum element '" + element.Name.Text +
                "' needs an explicit value: the auto-increment is off."
            );
            continue;
        }

        if (value.has_value() && step.has_value())
        {
            next = *value + *step;
        }

        element.FoldedValue = value;

        m_Semantic.Variables.emplace(element.Key, elementType);
        m_Semantic.ConstVariables.insert(element.Key);
        m_Semantic.EnumElements.emplace(element.Key, EnumElementInfo{
            elementType,
            value,
            enumKey,
            element.Name.Location
        });
    }

    m_CurrentEnumKey.clear();
}

void SemanticAnalyzer::RegisterDeclarations()
{
    // Variáveis globais primeiro: funções podem usá-las em qualquer ordem.
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Declaration) continue;
        AnalyzeDeclaration(*static_cast<DeclarationNode*>(child));
    }

    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Function) continue;
        DeclareFunction(*static_cast<FunctionNode*>(child));
    }
}

void SemanticAnalyzer::AnalyzeBodies()
{
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Function) continue;
        auto* fn = static_cast<FunctionNode*>(child);
        if (fn->IsTemplate() || fn->IsTemplateInstance) continue;
        AnalyzeFunctionBody(*fn);
    }
}

void SemanticAnalyzer::AnalyzeDeclaration(
    DeclarationNode& variable
)
{
    const bool isLocal = variable.Storage == StorageClass::Local;
    std::string name = variable.Name.Text;

    if(m_Semantic.Variables.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            variable.Name.Location,
            std::string(isLocal ? "Local variable '" : "Variable '") + name +
            "' already defined."
        );
        return;
    }

    auto type = ResolveType(variable.Type.Text, ScopePrefixOf(name));

    if(!type.has_value() || !type->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Type.Location,
            "Unknown or invalid type '" + variable.Type.Text + "'."
        );
        variable.EvaluatedType = Type::MakeInvalid();
        m_Semantic.Variables.emplace(name, variable.EvaluatedType);

        if (isLocal)
        {
            m_BodyLocals.push_back(name);
        }

        return;
    }

    variable.EvaluatedType = *type;
    m_Semantic.Variables.emplace(name, *type);

    if (isLocal)
    {
        m_BodyLocals.push_back(name);
    }
    else
    {
        if (variable.IsExported)
        {
            m_Semantic.ExportedVariables.insert(name);
        }
    }

    if (m_PointerBits == 32 && RequiresX64Runtime(*type))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Type.Location,
            "Variavel '" + name + "' de tipo '" + type->DisplayName() +
            "' exige x86_64; inteiros largos, float e ponto fixo nao tem runtime em x86."
        );
    }

    // Um 'local' vive na frame da funcao. Acumula-se o tamanho de todos os
    // locais do corpo e rejeita-se em comptime quem exceda o orcamento, com o
    // mesmo limite em x86 e x64, em vez de rebentar a pilha em execucao.
    if (isLocal)
    {
        const std::uint64_t localBytes = type->GetByteSize();
        m_CurrentFrameBytes += localBytes;

        if (m_CurrentFrameBytes > kMaxFrameBytes)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Type.Location,
                "Frame da funcao '" + m_CurrentFunctionName + "' excede o limite de " +
                std::to_string(kMaxFrameBytes) + " bytes (local '" + name + "' soma " +
                std::to_string(m_CurrentFrameBytes) + " bytes). Reduza o tamanho dos locais."
            );
        }
    }

    if (variable.Attrs.Has(AttrId::Const))
    {
        m_Semantic.ConstVariables.insert(name);
    }

    // O inicializador e valido com ou sem [[const]]: com [[const]] vive em
    // .rdata, sem ele e uma variavel mutavel inicializada em .data.
    ValidateInitializer(variable, *type, isLocal);

    if (variable.Attrs.Has(AttrId::Restrict))
    {
        if (type->IsBuffer())
        {
            m_Semantic.RestrictedBuffers.insert(name);
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                "[[restrict]] is only supported on buffer variables."
            );
        }
    }

    // [[frame]] e a garantia de um slot estavel na stack. Uma global nao tem
    // slot nenhum, por isso o atributo so faz sentido num 'local'.
    if (variable.Attrs.Has(AttrId::Frame) && !isLocal)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Name.Location,
            "[[frame]] guarantees a stable stack slot; it only applies to a 'local' declared inside a function."
        );
    }

    // [[noframe]] pertence a funcao, nao a uma declaracao.
    if (variable.Attrs.Has(AttrId::NoFrame))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Name.Location,
            std::string("[[noframe]] is a function attribute; it cannot be applied to a '") +
            (isLocal ? "local'." : "var'.")
        );
    }

    if (variable.Attrs.Has(AttrId::Export))
    {
        if (isLocal)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                "Cannot export '" + name + "': a local lives on the stack frame."
            );
        }
        else
        {
            std::string symbol = variable.Attrs.Value(AttrId::Export).empty()
                ? RawFunctionName(name)
                : std::string(variable.Attrs.Value(AttrId::Export));

            if (!IsValidSymbolName(symbol))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    variable.Name.Location,
                    "Invalid export symbol '" + symbol + "' for variable '" + name + "'."
                );
            }
            else
            {
                RegisterExportSymbol(symbol, "variable '" + name + "'", variable.Name.Location);
            }
        }
    }
}

void SemanticAnalyzer::ValidateInitializer(
    DeclarationNode& variable,
    const Type& type,
    bool isLocal
)
{
    const std::string& name = variable.Name.Text;
    const bool isConst = variable.Attrs.Has(AttrId::Const);

    // As globais vivem em .rdata/.data/.bss e os locais num slot; as
    // mensagens dizem qual dos dois falhou, e a lista de tipos aceites tambem
    // muda porque um bloco b nao cabe numa frame.
    const std::string noun = isConst
        ? (isLocal ? "Const local '" : "Const variable '")
        : (isLocal ? "Local '" : "Variable '");
    const std::string lowerNoun = isConst
        ? (isLocal ? "const local '" : "const variable '")
        : (isLocal ? "local '" : "variable '");
    const std::string scalarList = isLocal
        ? "integer, float or fixed-point type"
        : "integer, float, fixed-point or buffer type";

    Node* init = variable.Children.empty() || !variable.Children[0]
        ? nullptr
        : variable.Children[0].get();

    // Sem inicializador a declaracao continua valida: o bloco/escalar fica a
    // zero (imutavel em .rdata, mutavel em .bss).
    if (!init)
    {
        if (isConst && !type.IsBuffer() && !type.IsNumeric())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                "Const declarations of type '" + type.DisplayName() +
                "' are not supported; use an " + scalarList + "."
            );
        }
        return;
    }

    // Struct: nasce zero, por copia de outra struct compativel
    // (nominal/estrutural), ou por um literal agregado anonimo {..} (locais).
    if (IsStructType(type))
    {
        if (init->GetType() == NodeType::Aggregate)
        {
            if (!isLocal)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Global struct '" + name +
                    "' cannot take an aggregate initializer; declare it without an "
                    "initializer (zeroed) and assign the fields at runtime."
                );
            }
            else
            {
                AnalyzeAggregate(static_cast<AggregateNode&>(*init), type);
            }
            return;
        }

        if (init->GetType() == NodeType::VariableCall)
        {
            auto& source = static_cast<VariableCallNode&>(*init);
            const auto found = m_Semantic.Variables.find(source.Name.Text);

            if (found != m_Semantic.Variables.end() && IsStructType(found->second))
            {
                source.EvaluatedType = found->second;

                if (!StructsCompatible(type, found->second))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Cannot initialize struct '" + name + "' from '" + source.Name.Text +
                        "'; distinct struct types need [[unrestrict]] for structural equivalence."
                    );
                }
                else if (!isLocal)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Global struct '" + name +
                        "' cannot be initialized by copy; declare it without an initializer (zeroed)."
                    );
                }
                else if (found->second.GetByteSize() > type.GetByteSize())
                {
                    // Replacement (ideia 2): se 'src' deriva de 'dst',
                    // a copia e um slice dos primeiros dst.SizeBytes da
                    // regiao de src -- nao e erro de tamanho.
                    const StructInfo* dstInfo = FindStruct(type);
                    const StructInfo* srcInfo = FindStruct(found->second);
                    bool isReplacement = false;
                    if (dstInfo && srcInfo)
                    {
                        const StructInfo* cur = srcInfo;
                        while (!cur->BaseName.empty())
                        {
                            auto it = m_Semantic.Structs.find(cur->BaseName);
                            if (it == m_Semantic.Structs.end()) break;
                            cur = &it->second;
                            if (cur->Name == dstInfo->Name)
                            {
                                isReplacement = true;
                                break;
                            }
                        }
                    }
                    if (!isReplacement)
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            init->GetLocation(),
                            "Struct '" + source.Name.Text + "' of " +
                            std::to_string(found->second.GetByteSize()) +
                            " bytes does not fit in local '" + name + "' of " +
                            std::to_string(type.GetByteSize()) + " bytes."
                        );
                    }
                }
                return;
            }
        }

        // Qualquer expressao cujo tipo e uma struct compativel (ex.: uma
        // chamada de funcao que retorna a struct por valor).
        const Type initType = AnalyzeExpression(*init);
        if (IsStructType(initType))
        {
            if (!StructsCompatible(type, initType))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Cannot initialize struct '" + name + "' from a value of type '" +
                    initType.DisplayName() +
                    "'; distinct struct types need [[unrestrict]] for structural equivalence."
                );
            }
            else if (!isLocal)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Global struct '" + name +
                    "' cannot be initialized by copy; declare it without an initializer (zeroed)."
                );
            }
            else if (initType.GetByteSize() > type.GetByteSize())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Struct value of " + std::to_string(initType.GetByteSize()) +
                    " bytes does not fit in local '" + name + "' of " +
                    std::to_string(type.GetByteSize()) + " bytes."
                );
            }
            return;
        }

        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            "Struct '" + name +
            "' must be left zeroed or initialized from a compatible struct."
        );
        return;
    }

    if (type.IsBuffer())
    {
        const std::uint32_t capacity = type.GetByteSize();

        if (init->GetType() == NodeType::Literal &&
            static_cast<const LiteralNode&>(*init).Value.Type == TokenType::String)
        {
            const auto& literal = static_cast<const LiteralNode&>(*init);
            const std::size_t required = literal.Value.Text.size() + 1;

            if (required > capacity)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "String literal of " + std::to_string(required) +
                    " bytes does not fit in buffer '" + name + "' of " +
                    std::to_string(capacity) + " bytes."
                );
            }
            return;
        }

        // Um 'local' e escrito em tempo de execucao, por isso pode herdar o
        // conteudo de outra regiao (bloco ou struct); um 'var' precisa de bytes
        // estaticos. A conversao struct->buffer expoe o layout em bytes: copia
        // os bytes da struct para um buffer de tamanho igual ou superior.
        if (isLocal)
        {
            if (init->GetType() == NodeType::VariableCall)
            {
                auto& source = static_cast<VariableCallNode&>(*init);
                const auto found = m_Semantic.Variables.find(source.Name.Text);

                if (found != m_Semantic.Variables.end() && found->second.IsBuffer())
                {
                    // O tipo do bloco fonte tambem interessa ao IR: sem ele a
                    // referencia nao decai para endereco e a copia leria um valor.
                    source.EvaluatedType = found->second;

                    const std::uint32_t size = found->second.GetByteSize();

                    if (size > capacity)
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            init->GetLocation(),
                            "Buffer '" + source.Name.Text + "' of " +
                            std::to_string(size) + " bytes does not fit in local '" +
                            name + "' of " + std::to_string(capacity) + " bytes."
                        );
                    }
                    return;
                }
            }

            // Qualquer expressao cujo tipo e uma regiao (struct ou bloco): um
            // membro struct (`o.inner`), uma view, ou uma chamada que retorna a
            // struct por valor. O gate e o mesmo: a origem tem de caber no alvo.
            const Type initType = AnalyzeExpression(*init);
            if (initType.IsBuffer())
            {
                if (initType.GetByteSize() > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Region of " + std::to_string(initType.GetByteSize()) +
                        " bytes does not fit in local '" + name + "' of " +
                        std::to_string(capacity) + " bytes."
                    );
                }
                return;
            }
        }

        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            isLocal
                ? std::string("Local '") + name +
                  "' must be initialized with a string literal or another buffer."
                : std::string(isConst ? "Const buffer '" : "Buffer '") + name +
                  "' must be initialized with a string literal."
        );
        return;
    }

    // Um 'local' e um slot escrito a execucao: aceita qualquer expressao cujo
    // tipo caiba no declarado. Um 'var' precisa de bytes estaticos e continua
    // a exigir literal.
    if (isLocal && init->GetType() != NodeType::Literal)
    {
        const Type exprType = AnalyzeExpression(*init);

        if (exprType.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                init->GetLocation(),
                "Cannot initialize local '" + name + "' with a void expression."
            );
        }
        else if (type.IsValid() && exprType.IsValid())
        {
            bool compatible = type.CanAssignFrom(exprType);

            // Replacement (ideia 2): ponteiro Base* aceita Derived*
            if (!compatible && type.IsPointer() && exprType.IsPointer() &&
                type.Pointee() && exprType.Pointee() &&
                IsStructType(*type.Pointee()) && IsStructType(*exprType.Pointee()) &&
                StructsCompatible(*type.Pointee(), *exprType.Pointee()))
            {
                compatible = true;
            }

            // Ponteiro nulo: 0 e o unico inteiro que converte para ponteiro
            // sem cast explicito.
            if (!compatible && type.IsPointer() && exprType.IsInteger() &&
                IsNullPointerConstant(*init))
            {
                compatible = true;
            }

            // Constantes sem no literal direto (ex: '-1') passam pela mesma
            // verificacao de intervalo dos literais, para nao entrarem num
            // unsigned apenas por alargamento do tipo minimo.
            bool outOfRange = false;
            bool constantFits = false;
            if (type.IsNumeric())
            {
                if (const auto value = EvaluateConstExpr(*init); value.has_value())
                {
                    constantFits = FitsLiteral(type, *value);

                    if (!constantFits)
                    {
                        compatible = false;
                        outOfRange = true;
                    }
                }
            }

            if (!compatible)
            {
                if (outOfRange)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Constant value does not fit in type '" + type.DisplayName() +
                        "' in declaration of local '" + name + "'."
                    );
                }
                else
                {
                    const DiagnosticLevel level =
                        IsReinterpretationConversion(type, exprType)
                            ? DiagnosticLevel::Error
                            : DiagnosticLevel::Warning;

                    m_Diagnostics.Add(
                        level,
                        init->GetLocation(),
                        "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                        type.DisplayName() + "' in declaration of local '" + name + "'."
                    );
                }
            }
            else if (IsSignednessMismatch(type, exprType) && !constantFits)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                    type.DisplayName() + "' reinterprets the value; use an explicit cast."
                );
            }
        }
        return;
    }

    if (!type.IsNumeric())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Name.Location,
            noun + name + "' of type '" + type.DisplayName() +
            "' cannot take an initializer; only " + scalarList + "s do."
        );
        return;
    }

    if (init->GetType() != NodeType::Literal ||
        static_cast<const LiteralNode&>(*init).Value.Type != TokenType::Number)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            noun + name + "' of type '" + type.DisplayName() +
            "' must be initialized with a numeric literal."
        );
        return;
    }

    LiteralNode& literal = static_cast<LiteralNode&>(*init);

    if (IsDecimalLiteralNode(*init))
    {
        auto decimal = NumericLiteral::ParseDecimal(literal.Value.Text);

        if (!decimal.has_value())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                init->GetLocation(),
                "Invalid decimal literal '" + literal.Value.Text + "'."
            );
            return;
        }

        const auto& [numerator, denominator] = *decimal;
        BigInt storage;

        if (type.IsFixed())
        {
            storage = NumericLiteral::FixedStorageValue(
                numerator, denominator, type
            );
        }
        else if (type.IsFloat())
        {
            storage = NumericLiteral::FloatStorageBits(
                numerator, denominator, type
            );
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                init->GetLocation(),
                "Decimal literal cannot initialize " + lowerNoun + name +
                "' of type '" + type.DisplayName() + "'."
            );
            return;
        }

        literal.EvaluatedType = type;
        literal.FoldedValue = storage;
        return;
    }

    const auto value = LiteralBigValueOf(*init);

    if (!value.has_value() || !FitsLiteral(type, *value))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            "Initializer is not exactly representable in " + lowerNoun + name +
            "' of type '" + type.DisplayName() + "'."
        );
    }
}

void SemanticAnalyzer::RegisterExportSymbol(
    const std::string& symbol,
    const std::string& owner,
    const SourceLocation& location
)
{
    auto [it, inserted] = m_Semantic.ExportedSymbols.emplace(symbol, owner);
    if (!inserted)
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0403_DuplicateExport,
            DiagnosticLevel::Error,
            location,
            "Export symbol '" + symbol + "' is already defined by " + it->second + "."
        );
    }
}

Type SemanticAnalyzer::AnalyzeVariableCall(
    VariableCallNode& variable
)
{
    std::string name = variable.Name.Text;

    if (!m_Semantic.Variables.contains(name))
    {
        const auto element = ResolveEnumElement(name);

        if (!element.has_value())
        {
            DiagnosticCode code = DiagnosticCode::E0201_UndefinedSymbol;
            std::string message = "Variable '" + name + "' not defined.";

            if (m_Semantic.PrivateVariables.contains(name))
            {
                code = DiagnosticCode::E0221_PrivateSymbolAccess;
                message = "Variable '" + name + "' is local to module '" +
                    ModuleOfSymbol(name) + "' and is not accessible here.";
            }
            else if (m_Semantic.PublicVariables.contains(name))
            {
                code = DiagnosticCode::E0231_ModuleNotImported;
                message = "Variable '" + name + "' belongs to module '" +
                    ModuleOfSymbol(name) + "', which is not imported.";
            }

            m_Diagnostics.Add(code, variable.Name.Location, message);
            variable.EvaluatedType = Type::MakeInvalid();
            return variable.EvaluatedType;
        }

        // Reescreve para a chave completa, para que o IR use o mesmo simbolo
        // que a declaracao do elemento.
        name = *element;
        variable.Name.Text = name;
    }

    if (const auto element = m_Semantic.EnumElements.find(name);
        element != m_Semantic.EnumElements.end() && element->second.Value.has_value())
    {
        // Um elemento de enum e uma constante: dobra para que o IR emita um
        // literal em vez de ler memoria.
        variable.FoldedValue = element->second.Value;
    }

    auto it = m_Semantic.Variables.find(name);

    if (it != m_Semantic.Variables.end())
    {
    }

    // O tipo do buffer mantem-se na expressao: o decaimento para T* acontece
    // no local de uso, onde o tamanho da regiao e o tipo alvo sao conhecidos.
    variable.EvaluatedType = it->second;
    return variable.EvaluatedType;
}

void SemanticAnalyzer::DeclareFunction(
    FunctionNode& function
)
{
    std::string name = function.Name.Text;
    if(m_Semantic.Functions.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            function.Name.Location,
            "Function '" + name + "' already defined."
        );
    }
    else if (m_Semantic.Variables.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            function.Name.Location,
            "'" + name + "' is already declared as a variable."
        );
    }

    // Um template nao tem assinatura unica: fica apenas no registo partilhado
    // e o corpo so e analisado quando uma chamada o instancia com tipos
    // concretos. Sem tipos nao ha funcao concreta para registar aqui.
    if (function.IsTemplate())
    {
        if (m_World)
        {
            TemplateFunctionInfo info;
            info.Node = &function;
            info.OwnerModule = m_Semantic.ModuleName;
            info.IsExported = function.IsExported;

            if (!m_World->Templates.emplace(name, info).second)
            {
                m_Diagnostics.Add(
                    DiagnosticCode::E0202_RedeclaredSymbol,
                    DiagnosticLevel::Error,
                    function.Name.Location,
                    "Template function '" + name + "' already defined."
                );
            }
        }

        return;
    }

    if (m_World && m_World->Templates.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            function.Name.Location,
            "'" + name + "' is already declared as a template function."
        );
    }

    auto rtype = ResolveType(function.ReturnType.Text, ScopePrefixOf(name));
    Type funcRetType = Type::MakeVoid();

    if(!rtype.has_value() || !rtype->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            function.ReturnType.Location,
            "Unknown return type '" + function.ReturnType.Text + "' in function '" + name + "'."
        );
    }
    else
    {
        // Structs e arrays por valor mantem o tipo do frontend (nao decaem);
        // os buffers crus continuam a decair para o endereco do primeiro byte.
        const bool aggregateRet = IsStructType(*rtype) ||
            rtype->Representation().IsArray();
        funcRetType = aggregateRet ? *rtype : DecayBufferOrArray(*rtype, m_PointerBits);

        if (aggregateRet)
        {
            // Tamanho arbitrario: structs acima da palavra nativa e arrays
            // viajam por ponteiro oculto (sret), fornecido pelo chamador. A
            // ABI nativa (dllimport) continua a nao suportar agregados por
            // valor.
            if (function.Attrs.Has(AttrId::DllImport))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.ReturnType.Location,
                    "Funcao '" + name + "' nao pode retornar '" +
                    funcRetType.DisplayName() +
                    "'; a ABI nativa nao suporta structs ou arrays por valor em retornos. Use um ponteiro."
                );
            }
        }
        else if (IsWideInteger(funcRetType))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.ReturnType.Location,
                "Funcao '" + name + "' nao pode retornar '" +
                funcRetType.DisplayName() +
                "'; inteiros com mais de 64 bits nao sao suportados em retornos."
            );
        }
        else if (funcRetType.IsFloat() || funcRetType.IsFixed())
        {
            // Valores ate 64 bits viajam em rax na ABI interna do Emux; a ABI
            // nativa (C) usa xmm e nao e implementada.
            if (funcRetType.Bits > 64)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.ReturnType.Location,
                    "Funcao '" + name + "' nao pode retornar '" +
                    funcRetType.DisplayName() +
                    "'; float e ponto fixo com mais de 64 bits nao sao suportados em retornos."
                );
            }
            else if (function.Attrs.Has(AttrId::DllImport))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.ReturnType.Location,
                    "Funcao '" + name + "' nao pode retornar '" +
                    funcRetType.DisplayName() +
                    "'; a ABI nativa nao suporta float e ponto fixo em retornos. Use um ponteiro."
                );
            }
        }
    }

    function.EvaluatedType = funcRetType;

    const int abiCount = AttributeAbiCount(function.Attrs);
    if (abiCount > 1)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            function.Name.Location,
            "Function '" + name + "' has more than one calling convention attribute."
        );
    }

    FunctionSignature signature{
        .ReturnType = funcRetType,
        .ParameterTypes = {},
        .ParameterRestricted = {},
        .CallingConvention = AttributeAbi(function.Attrs),
        .Location = function.Name.Location,
        .IsExported = function.IsExported
    };

    std::unordered_set<std::string_view> params;

    for (auto& param : function.Parameters)
    {
        const std::string& pname = param.Name.Text;

        if(params.contains(pname))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                param.Name.Location,
                "Parameter '" + pname + "' in function '" + name + "' already defined."
            );
            continue;
        }

        params.insert(pname);

        auto ptype = ResolveType(param.Type.Text, ScopePrefixOf(name));
        Type parameterType = Type::MakeInvalid();

        if(!ptype.has_value() || !ptype->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                param.Type.Location,
                "Unknown parameter type '" + param.Type.Text + "' in function '" + name + "'."
            );
        }
        else
        {
            // Structs e arrays por valor mantem o tipo do frontend (nao
            // decaem); os buffers crus continuam a decair para ponteiro.
            const bool aggregateParam = IsStructType(*ptype) ||
                ptype->Representation().IsArray();
            parameterType = aggregateParam ? *ptype : DecayBufferOrArray(*ptype, m_PointerBits);

            if (aggregateParam)
            {
                // Structs acima da palavra nativa e arrays viajam por ponteiro
                // para uma copia do chamador (byval). A ABI nativa (dllimport)
                // continua a nao suportar agregados por valor.
                if (function.Attrs.Has(AttrId::DllImport))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        param.Type.Location,
                        "Parametro '" + pname + "' de '" + name + "' nao pode ser '" +
                        parameterType.DisplayName() +
                        "'; a ABI nativa nao suporta structs ou arrays por valor em parametros. Use um ponteiro."
                    );
                }
            }
            else if (IsWideInteger(parameterType))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    param.Type.Location,
                    "Parametro '" + pname + "' de '" + name + "' nao pode ser '" +
                    parameterType.DisplayName() +
                    "'; inteiros com mais de 64 bits nao sao suportados em parametros."
                );
            }
            else if (parameterType.IsFloat() || parameterType.IsFixed())
            {
                if (parameterType.Bits > 64)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        param.Type.Location,
                        "Parametro '" + pname + "' de '" + name + "' nao pode ser '" +
                        parameterType.DisplayName() +
                        "'; float e ponto fixo com mais de 64 bits nao sao suportados em parametros."
                    );
                }
                else if (function.Attrs.Has(AttrId::DllImport))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        param.Type.Location,
                        "Parametro '" + pname + "' de '" + name + "' nao pode ser '" +
                        parameterType.DisplayName() +
                        "'; a ABI nativa nao suporta float e ponto fixo em parametros. Use um ponteiro."
                    );
                }
            }
        }

        param.EvaluatedType = parameterType;
        signature.ParameterTypes.push_back(parameterType);

        // [[restrict]] exige o tipo nominal exato; [[unrestrict]] aceita
        // semelhanca estrutural. Por omissao, usings restritos mantem a
        // restricao e os tipos anonimos usam semelhanca.
        bool restricted;
        if (param.Attrs.Has(AttrId::Unrestrict))
        {
            restricted = false;
        }
        else if (param.Attrs.Has(AttrId::Restrict))
        {
            restricted = true;
        }
        else
        {
            // Structs: por omissao a compatibilidade na chamada e estrutural
            // (como na copia), honrando [[unrestrict]] de qualquer dos lados;
            // [[restrict]] no parametro aperta para identidade nominal exata.
            // Os usings nominais mantem a restricao por omissao.
            restricted = parameterType.IsValid() && parameterType.IsNominal() &&
                !IsStructType(parameterType);
        }

        signature.ParameterRestricted.push_back(restricted);
    }

    m_Semantic.Functions.insert_or_assign(name, signature);

    if (function.Attrs.Has(AttrId::DllImport))
    {
        if (function.Attrs.Has(AttrId::Export))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Function '" + name + "' cannot be both imported and exported."
            );
        }

        ImportInfo info;
        info.Symbol = RawFunctionName(name);
        info.Library = std::string(function.Attrs.Value(AttrId::DllImport));
        info.CallingConvention = signature.CallingConvention;

        if (!IsValidSymbolName(info.Symbol))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Invalid native symbol name '" + info.Symbol + "'."
            );
        }

        if (!IsValidLibraryName(info.Library))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Invalid library name '" + info.Library + "' in [[dllimport]]."
            );
        }

        std::vector<std::uint32_t> parameterBytes;
        for (const Type& parameter : signature.ParameterTypes)
        {
            parameterBytes.push_back(parameter.GetByteSize());
        }

        info.StackSize = AbiStackBytes(
            info.CallingConvention,
            parameterBytes,
            m_PointerBits == 32 ? Architecture::X86 : Architecture::X86_64
        );

        m_Semantic.Imports.insert_or_assign(name, std::move(info));
    }
    else if (function.Attrs.Has(AttrId::Export))
    {
        std::string symbol = function.Attrs.Value(AttrId::Export).empty()
            ? RawFunctionName(name)
            : std::string(function.Attrs.Value(AttrId::Export));

        if (!IsValidSymbolName(symbol))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Invalid export symbol '" + symbol + "' for function '" + name + "'."
            );
        }
        else
        {
            RegisterExportSymbol(symbol, "function '" + name + "'", function.Name.Location);
        }
    }
}

void SemanticAnalyzer::AnalyzeFunctionBody(
    FunctionNode& function
)
{
    std::string name = function.Name.Text;
    if (!m_Semantic.Functions.contains(name))
    {
        return;
    }

    // Um [[dllimport]] so tem assinatura: nao ha corpo nem factos de corpo.
    if (function.Attrs.Has(AttrId::DllImport))
    {
        return;
    }

    m_CurrentReturnType = m_Semantic.Functions.at(name).ReturnType;
    m_CurrentFunctionName = name;
    auto scopeEnd = name.rfind("::");
    std::string scopePrefix = (scopeEnd == std::string::npos) ? name : name.substr(0, scopeEnd);
    m_CurrentScopePrefix = scopePrefix;
    m_BodyLocals.clear();
    m_CurrentFrameBytes = 0;
    m_LoopDepth = 0;

    // [[frame]] promete um slot estavel aos locais; [[noframe]] recusa-os por
    // completo. Os dois juntos nao significam nada.
    const bool stableFrame = function.Attrs.Has(AttrId::Frame);
    const bool noFrame = function.Attrs.Has(AttrId::NoFrame);

    if (stableFrame && noFrame)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            function.Name.Location,
            "Function '" + name + "' cannot be both [[frame]] and [[noframe]]."
        );
    }

    m_CurrentFunctionNoFrame = noFrame;

    std::unordered_set<std::string_view> params;
    std::vector<std::pair<std::string, std::optional<Type>>> parameterVariables;

    for (const auto& param : function.Parameters)
    {
        const std::string& pname = param.Name.Text;

        if (!params.insert(pname).second)
        {
            continue;
        }

        if (!param.EvaluatedType.IsValid())
        {
            continue;
        }

        std::string key = scopePrefix + "::" + pname;
        auto existing = m_Semantic.Variables.find(key);
        parameterVariables.emplace_back(
            key,
            existing != m_Semantic.Variables.end()
                ? std::optional<Type>(existing->second)
                : std::nullopt
        );
        m_Semantic.Variables.insert_or_assign(key, param.EvaluatedType);
    }

    for (auto& child : function.Children)
    {
        if (child) AnalyzeExpression(*child);
    }

    // Os locais existem so dentro do corpo, tal como os parametros: sair do
    // ambito apaga-os das tabelas para que uma funcao seguinte nao os veja.
    for (const std::string& local : m_BodyLocals)
    {
        m_Semantic.Variables.erase(local);
        m_Semantic.ConstVariables.erase(local);
        m_Semantic.RestrictedBuffers.erase(local);
    }

    m_BodyLocals.clear();
    m_CurrentFunctionNoFrame = false;

    for (auto it = parameterVariables.rbegin(); it != parameterVariables.rend(); ++it)
    {
        if (it->second.has_value())
        {
            m_Semantic.Variables.insert_or_assign(it->first, *it->second);
        }
        else
        {
            m_Semantic.Variables.erase(it->first);
        }
    }

    m_CurrentReturnType.reset();
    m_CurrentFunctionName.clear();
    m_CurrentScopePrefix.clear();
}

std::string SemanticAnalyzer::RestrictedBufferName(
    const Node& node
) const
{
    if (node.GetType() != NodeType::VariableCall)
    {
        return {};
    }

    const auto& variable = static_cast<const VariableCallNode&>(node);
    if (!m_Semantic.RestrictedBuffers.contains(variable.Name.Text))
    {
        return {};
    }

    const auto type = m_Semantic.Variables.find(variable.Name.Text);
    if (type == m_Semantic.Variables.end() || !type->second.IsBuffer())
    {
        return {};
    }

    return variable.Name.Text;
}

// Monta o simbolo concreto de uma instancia: 'Main::Ident$i32'. O sufixo so
// existe em funcoes instanciadas, pelo que os simbolos normais nao mudam.
static std::string MangledTemplateName(
    const std::string& baseName,
    const std::vector<Type>& argumentTypes
)
{
    std::string mangled = baseName;

    for (const Type& type : argumentTypes)
    {
        mangled += "$";
        mangled += type.Mangle();
    }

    return mangled;
}

bool SemanticAnalyzer::InstantiateTemplate(
    FunctionCallNode& callNode
)
{
    if (!m_World || callNode.TemplateArgs.empty())
    {
        return false;
    }

    const std::string baseName = callNode.Name.Text;
    auto templateIt = m_World->Templates.find(baseName);

    if (templateIt == m_World->Templates.end())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            callNode.GetLocation(),
            "Generic function '" + baseName + "' is not defined."
        );
        return false;
    }

    const TemplateFunctionInfo& info = templateIt->second;
    FunctionNode* generic = info.Node;

    if (!generic)
    {
        return false;
    }

    if (!info.IsExported &&
        info.OwnerModule != m_Semantic.ModuleName &&
        !m_Semantic.FriendModules.contains(info.OwnerModule))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0221_PrivateSymbolAccess,
            DiagnosticLevel::Error,
            callNode.GetLocation(),
            "Generic function '" + baseName + "' is local to module '" +
            info.OwnerModule + "' and is not accessible here."
        );
        return false;
    }

    if (callNode.TemplateArgs.size() != generic->TemplateParams.size())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            callNode.GetLocation(),
            "Generic function '" + baseName + "' expects " +
            std::to_string(generic->TemplateParams.size()) +
            " type argument(s), got " +
            std::to_string(callNode.TemplateArgs.size()) + "."
        );
        return false;
    }

    std::unordered_map<std::string, Type> substitutions;
    std::vector<Type> argumentTypes;
    argumentTypes.reserve(callNode.TemplateArgs.size());

    for (std::size_t i = 0; i < callNode.TemplateArgs.size(); ++i)
    {
        const Token& argument = callNode.TemplateArgs[i];
        // Os argumentos de tipo sao escritos no local da chamada: resolvem-se
        // no escopo do chamador, nao no modulo dono do template.
        auto resolved = ResolveType(argument.Text, m_CurrentScopePrefix);

        if (!resolved.has_value() || !resolved->IsValid() ||
            resolved->IsTemplateParam())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                argument.Location,
                "Unknown or unresolved type '" + argument.Text +
                "' in instantiation of '" + baseName + "'."
            );
            return false;
        }

        substitutions[generic->TemplateParams[i].Text] = *resolved;
        argumentTypes.push_back(*resolved);
    }

    // O dono instancia no seu proprio AST e nas suas tabelas. Quando a
    // chamada vem de outro modulo, a assinatura concreta e copiada para o
    // chamador para validar a chamada e emitir o simbolo externo.
    SemanticAnalyzer* owner = this;

    if (info.OwnerModule != m_Semantic.ModuleName)
    {
        auto ownerIt = m_World->Analyzers.find(info.OwnerModule);

        if (ownerIt == m_World->Analyzers.end() || !ownerIt->second)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                callNode.GetLocation(),
                "Cannot instantiate generic function '" + baseName +
                "': module '" + info.OwnerModule + "' is not available."
            );
            return false;
        }

        owner = ownerIt->second;
    }

    const std::string mangledName = MangledTemplateName(baseName, argumentTypes);
    FunctionSignature signature;
    owner->InstantiateTemplateFunction(info, mangledName, substitutions, signature);

    if (!signature.ReturnType.IsValid())
    {
        return false;
    }

    m_Semantic.Functions.insert_or_assign(mangledName, signature);
    callNode.Name.Text = mangledName;
    callNode.TemplateArgs.clear();
    return true;
}

void SemanticAnalyzer::InstantiateTemplateFunction(
    const TemplateFunctionInfo& info,
    const std::string& mangledName,
    const std::unordered_map<std::string, Type>& substitutions,
    FunctionSignature& outSignature
)
{
    auto existing = m_Semantic.Functions.find(mangledName);

    if (existing != m_Semantic.Functions.end())
    {
        outSignature = existing->second;
        return;
    }

    if (!info.Node)
    {
        return;
    }

    std::unique_ptr<FunctionNode> clone = CloneFunction(*info.Node);
    clone->Name.Text = mangledName;
    clone->TemplateParams.clear();
    clone->IsTemplateInstance = true;
    // A instancia concreta tem de estar visivel aos modulos que a referenciam,
    // mesmo quando o template generico e 'local' ao modulo dono.
    clone->IsExported = true;

    // DeclareFunction resolve 'T' atraves do mapa de substituicoes ativo.
    auto saved = m_TemplateTypeParams;
    m_TemplateTypeParams = substitutions;
    DeclareFunction(*clone);
    m_TemplateTypeParams = saved;

    auto inserted = m_Semantic.Functions.find(mangledName);

    if (inserted == m_Semantic.Functions.end())
    {
        // DeclareFunction ja diagnosticou o problema; nao ha assinatura.
        return;
    }

    outSignature = inserted->second;

    FunctionNode* rawClone = clone.get();
    AppendInstantiatedFunction(*info.Node, std::move(clone));

    if (m_World)
    {
        TemplateInstantiationJob job;
        job.Owner = this;
        job.Function = rawClone;
        job.Substitutions = substitutions;
        m_World->Pending.push_back(std::move(job));
    }
}

void SemanticAnalyzer::AnalyzeTemplateInstance(
    FunctionNode& instance,
    const std::unordered_map<std::string, Type>& substitutions
)
{
    auto saved = m_TemplateTypeParams;
    m_TemplateTypeParams = substitutions;
    AnalyzeFunctionBody(instance);
    m_TemplateTypeParams = saved;
}

void SemanticAnalyzer::AppendInstantiatedFunction(
    const FunctionNode& generic,
    std::unique_ptr<FunctionNode> clone
)
{
    for (std::size_t i = 0; i < m_Program.Children.size(); ++i)
    {
        Node* child = m_Program.Children[i].get();

        if (!child)
        {
            continue;
        }

        if (child == &generic)
        {
            m_Program.Children.push_back(std::move(clone));
            return;
        }

        if (child->GetType() != NodeType::Section)
        {
            continue;
        }

        for (std::size_t j = 0; j < child->Children.size(); ++j)
        {
            if (child->Children[j].get() == &generic)
            {
                child->Children.push_back(std::move(clone));
                return;
            }
        }
    }

    // Fallback defensivo: sem seccao localizada, a instancia vai para o topo.
    m_Program.Children.push_back(std::move(clone));
}

Type SemanticAnalyzer::AnalyzeFunctionCall(
    FunctionCallNode& function
)
{
    std::string name = function.Name.Text;

    if (!function.TemplateArgs.empty())
    {
        if (!InstantiateTemplate(function))
        {
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        name = function.Name.Text;
    }

    FunctionCallSignature signature;
    signature.Location = function.GetLocation();

    const auto functionIt = m_Semantic.Functions.find(name);
    const bool functionKnown = functionIt != m_Semantic.Functions.end();

    for (std::size_t childIndex = 0; childIndex < function.Children.size(); ++childIndex)
    {
        auto& child = function.Children[childIndex];
        Type type = AnalyzeExpression(*child);

        if (functionKnown && child &&
            childIndex < functionIt->second.ParameterTypes.size())
        {
            ResolveDecimalLiteral(*child, functionIt->second.ParameterTypes[childIndex]);
            type = child->EvaluatedType;
        }

        std::optional<std::int64_t> literalValue;
        if (child)
        {
            literalValue = LiteralValueOf(*child);
        }

        if (!type.IsValid())
        {
            // Um literal agregado anonimo nao tem identidade nominal, pelo que
            // nao e aceite como argumento de struct: declare uma local do tipo
            // e passe-a. Sob [[restrict]] a exigencia nominal e explicita.
            const bool aggregateArg = child && child->GetType() == NodeType::Aggregate;
            const bool structParam = functionKnown && child &&
                childIndex < functionIt->second.ParameterTypes.size() &&
                IsStructType(functionIt->second.ParameterTypes[childIndex]);

            if (aggregateArg && structParam)
            {
                const Type& paramTy = functionIt->second.ParameterTypes[childIndex];
                const bool strict =
                    childIndex < functionIt->second.ParameterRestricted.size() &&
                    functionIt->second.ParameterRestricted[childIndex];
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    child->GetLocation(),
                    "Um literal agregado anonimo nao e aceite como argumento da struct '" +
                    paramTy.DisplayName() + "' em '" + name +
                    (strict ? "' (parametro [[restrict]] exige identidade nominal)" : "") +
                    "; declare uma local desse tipo e passe-a."
                );
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    signature.Location,
                    "Invalid type in parameter of function call '"+
                    name +
                    "'."
                );
            }
            break;
        }

        if (type.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                signature.Location,
                "Never use void as parameter in function '"+
                name +
                "'."
            );
            continue;
        }

        if (IsWideInteger(type))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                child->GetLocation(),
                "Argumento de '" + name +
                "' excede 64 bits; inteiros largos nao sao suportados como argumentos."
            );
        }
        else if (type.IsFloat() || type.IsFixed())
        {
            if (type.Bits > 64)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    child->GetLocation(),
                    "Argumento de '" + name + "' excede 64 bits; float e ponto fixo " +
                    "largos nao sao suportados como argumentos."
                );
            }
            else if (m_Semantic.Imports.contains(name))
            {
                // A ABI nativa passa float/ponto fixo em xmm; so a ABI interna
                // do Emux usa registadores inteiros.
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    child->GetLocation(),
                    "Argumento de '" + name + "' e '" + type.DisplayName() +
                    "'; a ABI nativa nao suporta float e ponto fixo como argumentos. Use um ponteiro."
                );
            }
        }

        signature.ParameterTypes.push_back(type);
        signature.LiteralValues.push_back(literalValue);
        signature.RestrictedBuffers.push_back(
            !RestrictedBufferName(*child).empty()
        );
    }

    m_Semantic.FunctionCalls[name].emplace_back(std::move(signature));

    auto it = m_Semantic.Functions.find(name);
    if (it != m_Semantic.Functions.end())
    {
        function.EvaluatedType = it->second.ReturnType;
        return function.EvaluatedType;
    }

    function.EvaluatedType = Type::MakeSigned(32);
    return function.EvaluatedType;
}

namespace
{

// Texto do operador de atribuicao composta ('+=', '<<=', ...), para
// diagnosticos.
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

} // namespace

void SemanticAnalyzer::AnalyzeAssignment(
    AssignmentNode& node
)
{    std::string name = node.Name.Text;
    Type targetType = Type::MakeInvalid();

    // Nome de um bloco b const no caminho do endereco: escrito diretamente,
    // via &bloco, ou enterrado numa expressao como `*(b + K)` ou `b[i]`. A
    // constness de um bloco nao se transmite a um ponteiro independente, por
    // isso so o caminho do endereco e percorrido — chamadas e casts ficam de
    // fora.
    const auto constBufferName = [this](auto&& self, const Node* expr) -> std::string
    {
        if (!expr)
        {
            return {};
        }

        if (expr->GetType() == NodeType::VariableCall)
        {
            const auto& variable = static_cast<const VariableCallNode&>(*expr);

            if (!m_Semantic.ConstVariables.contains(variable.Name.Text))
            {
                return {};
            }

            const auto type = m_Semantic.Variables.find(variable.Name.Text);
            if (type == m_Semantic.Variables.end() || !type->second.IsBuffer())
            {
                return {};
            }

            return variable.Name.Text;
        }

        if (expr->GetType() == NodeType::Index)
        {
            return self(self, expr->Children.empty() ? nullptr : expr->Children[0].get());
        }

        if (expr->GetType() == NodeType::MemberAccess)
        {
            return self(self, expr->Children.empty() ? nullptr : expr->Children[0].get());
        }

        if (expr->GetType() == NodeType::Binary)
        {
            for (const auto& child : expr->Children)
            {
                if (auto found = self(self, child.get()); !found.empty())
                {
                    return found;
                }
            }
            return {};
        }

        if (expr->GetType() == NodeType::Unary)
        {
            const auto& unary = static_cast<const UnaryNode&>(*expr);

            if (unary.Operation != UnaryOperation::AddressOf &&
                unary.Operation != UnaryOperation::Deref)
            {
                return {};
            }

            return self(self, unary.Children.empty() ? nullptr : unary.Children[0].get());
        }

        if (expr->GetType() == NodeType::Cast)
        {
            // Um cast de um buffer para ponteiro/tipo numerico nao transmite
            // constness por si proprio, mas o endereco subjacente pode ser um
            // bloco [[const]]; percorre o operando para detecta-lo.
            return self(self, expr->Children.empty() ? nullptr : expr->Children[0].get());
        }

        return {};
    };

    // O alvo e sempre uma expressao lvalue. A forma do no decide o caminho:
    // VariableCall resolve o simbolo; Index/MemberAccess/Deref sao analisados
    // como expressao, o que ja valida ponteiros, indices e constness de blocos.
    if (!node.Target)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Assignment target is missing."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    const NodeType targetKind = node.Target->GetType();
    const bool isDereference =
        targetKind == NodeType::Unary &&
        static_cast<const UnaryNode&>(*node.Target).Operation == UnaryOperation::Deref;

    if (targetKind == NodeType::VariableCall)
    {
        name = static_cast<const VariableCallNode&>(*node.Target).Name.Text;

        auto it = m_Semantic.Variables.find(name);
        if (it == m_Semantic.Variables.end())
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0201_UndefinedSymbol,
                node.Name.Location,
                "Variable '" + name + "' not defined."
            );
        }
        else
        {
            targetType = it->second;
            if (m_Semantic.ConstVariables.contains(name))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Cannot assign to immutable variable '" + name +
                    "' declared [[const]]."
                );
            }
        }
    }
    else
    {
        const std::string constName = constBufferName(constBufferName, node.Target.get());

        if (!constName.empty())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Cannot write through '" + constName +
                "' because it is declared [[const]]."
            );
        }

        targetType = AnalyzeExpression(*node.Target);

        // Quando o alvo e um ponteiro lvalue (ex: static_cast<T*>(buf + K)),
        // o valor escrito e do tipo do pointee, nao do ponteiro. Usa-se o
        // pointee para a verificacao de compatibilidade abaixo.
        if (targetType.IsPointer() && !isDereference)
        {
            if (auto pointee = targetType.Pointee(); pointee && !pointee->IsVoid())
            {
                targetType = *pointee;
            }
        }

    }

    if (node.Children.empty() || !node.Children[0])
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Assignment expression is empty."
        );
        return;
    }

    Type exprType = AnalyzeExpression(*node.Children[0]);

    // Literais decimais adotam o tipo do alvo em atribuicoes simples e
    // compostas, desde que o alvo seja fixed ou float.
    if (targetType.IsValid() && IsDecimalLiteralNode(*node.Children[0]))
    {
        if (!ResolveDecimalLiteral(*node.Children[0], targetType))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Decimal literal cannot be assigned to '" +
                targetType.DisplayName() + "'; use a fixed or float variable, or static_cast."
            );
            node.EvaluatedType = targetType;
            return;
        }

        exprType = targetType;
    }

    // Em 'x op= y' o alvo tem de suportar a operacao e continuar a ser
    // atribuivel; o resultado da operacao nao muda o tipo do alvo.
    if (node.CompoundOp.has_value())
    {
        const BinaryOperation op = *node.CompoundOp;

        if (!targetType.IsValid())
        {
            node.EvaluatedType = targetType;
            return;
        }

        bool valid = false;

        if ((op == BinaryOperation::Add || op == BinaryOperation::Sub) &&
            targetType.IsPointer())
        {
            valid = exprType.IsInteger();

            if (valid && exprType.Bits > 64)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Pointer offset excede 64 bits; offsets largos nao sao suportados."
                );
            }
        }
        else if (op == BinaryOperation::Add || op == BinaryOperation::Sub ||
                 op == BinaryOperation::Mul || op == BinaryOperation::Div)
        {
            valid = targetType.IsNumeric() && exprType.IsNumeric();
        }
        else if (op == BinaryOperation::Mod)
        {
            valid = (targetType.IsInteger() && exprType.IsInteger()) ||
                (targetType.IsFixed() && exprType.IsFixed());
        }
        else
        {
            valid = targetType.IsInteger() && exprType.IsInteger();
        }

        if (!valid)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Compound assignment '" +
                std::string(CompoundOperatorText(op)) +
                "' cannot be applied to '" + targetType.DisplayName() +
                "' and '" + exprType.DisplayName() + "'."
            );
        }

        node.EvaluatedType = targetType;
        return;
    }

    // Blocos b sao donos: atribuir copia o conteudo, nao aponta o alvo para
    // outra memoria. Aceita um literal de string ou outro bloco que caiba.
    if (!isDereference && targetType.IsValid() && targetType.IsBuffer())
    {
        Node& valueNode = *node.Children[0];
        const std::uint32_t capacity = targetType.GetByteSize();
        bool compatible = false;
        bool diagnosed = false;

        if (valueNode.GetType() == NodeType::Literal)
        {
            auto& literal = static_cast<LiteralNode&>(valueNode);

            if (literal.Value.Type == TokenType::String)
            {
                const std::size_t required = literal.Value.Text.size() + 1;

                if (required > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        valueNode.GetLocation(),
                        "String literal of " + std::to_string(required) +
                        " bytes does not fit in buffer '" + name + "' of " +
                        std::to_string(capacity) + " bytes."
                    );
                    diagnosed = true;
                }
                else
                {
                    compatible = true;
                }
            }
        }
        else if (valueNode.GetType() == NodeType::VariableCall)
        {
            auto& var = static_cast<VariableCallNode&>(valueNode);
            const auto source = m_Semantic.Variables.find(var.Name.Text);

            if (source != m_Semantic.Variables.end() && source->second.IsBuffer())
            {
                const std::uint32_t size = source->second.GetByteSize();

                if (IsStructType(targetType))
                {
                    // Alvo struct: a origem tem de ser uma struct compativel
                    // (identidade nominal, ou estrutural com [[unrestrict]]).
                    if (!StructsCompatible(targetType, source->second))
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            valueNode.GetLocation(),
                            "Cannot assign '" + source->second.DisplayName() +
                            "' to struct '" + name + "' of type '" + targetType.DisplayName() +
                            "'; distinct struct types need [[unrestrict]] for structural equivalence."
                        );
                        diagnosed = true;
                    }
                    else
                    {
                        compatible = true;
                    }
                }
                else if (size > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        valueNode.GetLocation(),
                        "Buffer '" + var.Name.Text + "' of " + std::to_string(size) +
                        " bytes does not fit in buffer '" + name + "' of " +
                        std::to_string(capacity) + " bytes."
                    );
                    diagnosed = true;
                }
                else
                {
                    compatible = true;
                }
            }
        }
        else if (valueNode.GetType() == NodeType::Aggregate)
        {
            if (IsStructType(targetType))
            {
                compatible = AnalyzeAggregate(
                    static_cast<AggregateNode&>(valueNode), targetType
                );
                diagnosed = !compatible;
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    valueNode.GetLocation(),
                    "Aggregate initializer requires a struct target; '" + name +
                    "' is a buffer of " + std::to_string(capacity) + " bytes."
                );
                diagnosed = true;
            }
        }
        else if (!IsStructType(targetType) && exprType.IsBuffer())
        {
            // Alvo buffer: uma expressao cujo tipo e uma regiao (struct ou
            // bloco, ex.: um membro struct `o.inner`) copia os seus bytes, com
            // o mesmo gate de tamanho da conversao struct->buffer.
            if (exprType.GetByteSize() > capacity)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    valueNode.GetLocation(),
                    "Region of " + std::to_string(exprType.GetByteSize()) +
                    " bytes does not fit in buffer '" + name + "' of " +
                    std::to_string(capacity) + " bytes."
                );
                diagnosed = true;
            }
            else
            {
                compatible = true;
            }
        }

        if (!compatible && !diagnosed)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Cannot assign '" + exprType.DisplayName() +
                "' to buffer '" + name + "'; expected a string literal or another buffer."
            );
        }

        node.EvaluatedType = targetType;
        return;
    }

    if (targetType.IsValid() && exprType.IsVoid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Cannot assign a void expression to '" + (isDereference ? "*" + name : name) + "'."
        );
    }
    else if (targetType.IsValid() && exprType.IsValid())
    {
        // Buffer [[restrict]] so converte para ponteiro com cast explicito.
        if (targetType.IsPointer() && exprType.IsBuffer())
        {
            const std::string restricted =
                RestrictedBufferName(*node.Children[0]);

            if (!restricted.empty())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Buffer '" + restricted + "' is declared [[restrict]]; "
                    "conversion to '" + targetType.DisplayName() +
                    "' requires an explicit static_cast."
                );
                node.EvaluatedType = targetType;
                return;
            }
        }

        bool compatible = targetType.CanAssignFrom(exprType);

        // Replacement (ideia 2): ponteiro Base* aceita Derived*
        if (!compatible && targetType.IsPointer() && exprType.IsPointer() &&
            targetType.Pointee() && exprType.Pointee() &&
            IsStructType(*targetType.Pointee()) && IsStructType(*exprType.Pointee()) &&
            StructsCompatible(*targetType.Pointee(), *exprType.Pointee()))
        {
            compatible = true;
        }

        // Ponteiro nulo: apenas o inteiro constante 0 converte sem cast.
        if (!compatible && targetType.IsPointer() && exprType.IsInteger() &&
            IsNullPointerConstant(*node.Children[0]))
        {
            compatible = true;
        }

        // Uma constante que cabe no alvo nao reinterpreta nada: 5000000000
        // (inferido u64) entra num i64 sem cast. O mesmo vale para o caminho
        // 'compatible', onde a mudanca de sinal de mesma largura e aceite.
        const auto constant = EvaluateConstExpr(*node.Children[0]);
        const bool constantFits =
            constant.has_value() && FitsLiteral(targetType, *constant);

        if (!compatible)
        {
            // Converter um bloco b para T* exige sizeof(T) <= tamanho do
            // bloco; falhar aqui e erro, nao apenas um aviso.
            if (targetType.IsPointer() && exprType.IsBuffer())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Buffer of " + std::to_string(exprType.GetByteSize()) +
                    " bytes is too small to convert to '" +
                    targetType.DisplayName() + "'."
                );
                node.EvaluatedType = targetType;
                return;
            }

            // Expressoes constantes podem estreitar se o valor couber no alvo
            // (ex: 1 em bool/u1), sem abrir conversoes implicitas para
            // variaveis.
            if (!constantFits)
            {
                const DiagnosticLevel level =
                    IsReinterpretationConversion(targetType, exprType)
                        ? DiagnosticLevel::Error
                        : DiagnosticLevel::Warning;

                m_Diagnostics.Add(
                    level,
                    node.Name.Location,
                    "Implicit conversion from '" + exprType.DisplayName() + "' to '" + targetType.DisplayName() + "' in assignment to '" + (isDereference ? "*" + name : name) + "'."
                );
            }
        }
        else if (IsSignednessMismatch(targetType, exprType) && !constantFits)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                targetType.DisplayName() + "' reinterprets the value; use an explicit cast."
            );
        }
    }

    node.EvaluatedType = targetType;
}

Type SemanticAnalyzer::AnalyzeUnary(
    UnaryNode& node
)
{
    if (node.Children.empty() || !node.Children[0])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    Type operandType = AnalyzeExpression(*node.Children[0]);

    if (!operandType.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    switch (node.Operation)
    {
        case UnaryOperation::Neg:
            if (!operandType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Unary operator '-' requires numeric operand, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            // O literal mínimo de '11' e u8; negar na mesma largura daria 245.
            // Constantes ganham o tipo mínimo do valor negado; operandos sem
            // valor conhecido promovem como em C, para um tipo com sinal.
            node.EvaluatedType = operandType;
            if (operandType.IsInteger())
            {
                if (const auto value = EvaluateConstExpr(*node.Children[0]))
                {
                    node.EvaluatedType = MinimalTypeForValue(-*value);
                }
                else if (operandType.IsUnsigned())
                {
                    const std::uint32_t bits = operandType.Bits;
                    node.EvaluatedType = bits < 64
                        ? Type::MakeSigned(bits * 2)
                        : operandType;
                }
            }

            FoldConstant(node);
            return node.EvaluatedType;

        case UnaryOperation::Not:
            if (!operandType.IsInteger())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Unary operator '~' requires integer operand, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
            node.EvaluatedType = operandType;
            FoldConstant(node);
            return node.EvaluatedType;

        case UnaryOperation::LogicalNot:
            if (!operandType.IsInteger())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Unary operator '!' requires integer operand, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
            node.EvaluatedType = Type::MakeUnsigned(8);
            FoldConstant(node);
            return node.EvaluatedType;

        case UnaryOperation::AddressOf:
        {
            Node& operand = *node.Children[0];

            if (operand.GetType() != NodeType::VariableCall)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "The '&' operator requires a variable."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = Type::MakePointer(operandType, m_PointerBits);

            // O endereco de um bloco b e o endereco do primeiro byte, como
            // um u8*. O bloco em si NAO decai aqui: apenas `&` produz o
            // ponteiro. Os limites passam a viver so na view (`b + n`), nao
            // no ponteiro cru devolvido por `&`.
            if (operand.GetType() == NodeType::VariableCall)
            {
                const auto& var = static_cast<VariableCallNode&>(operand);
                const auto declared = m_Semantic.Variables.find(var.Name.Text);
                if (declared != m_Semantic.Variables.end() &&
                    declared->second.IsBuffer() &&
                    !IsStructType(declared->second))
                {
                    node.EvaluatedType =
                        Type::MakePointer(Type::MakeUnsigned(8), m_PointerBits);
                }
            }

            return node.EvaluatedType;
        }

        case UnaryOperation::Deref:
        {
            // *bloco b e o primeiro byte da view (equivale a b[0] ou
            // *(b + K) para o primeiro byte de `b + K`).
            if (operandType.IsBuffer())
            {
                if (operandType.GetByteSize() == 0)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Cannot read through an empty buffer view; the slice has no bytes left."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }

                node.EvaluatedType = Type::MakeUnsigned(8);
                return node.EvaluatedType;
            }

            if (!operandType.IsPointer())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "The '*' operator requires a pointer, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            auto pointee = operandType.Pointee();

            if (!pointee || pointee->IsVoid())
            {
                node.EvaluatedType = Type::MakeUnsigned(8);
                return node.EvaluatedType;
            }

            node.EvaluatedType = *pointee;
            return node.EvaluatedType;
        }
    }

    node.EvaluatedType = operandType;
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeIndex(
    IndexNode& node
)
{
    if (node.Children.size() < 2 || !node.Children[0] || !node.Children[1])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    Type baseType = AnalyzeExpression(*node.Children[0]);
    Type indexType = AnalyzeExpression(*node.Children[1]);

    if (!indexType.IsInteger())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Index must be an integer, but got '" + indexType.DisplayName() + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // Num bloco b o indice e um offset de byte (resultado u8), a menos que
    // seja um array tipado T[N]: ai o indice conta elementos e o resultado e
    // o tipo do elemento.
    if (baseType.IsBuffer())
    {
        const std::uint64_t capacity = baseType.GetByteSize();

        if (const auto index = EvaluateConstExpr(*node.Children[1]))
        {
            if (index->IsNegative() ||
                index->BitLength() > 63 ||
                index->ToUInt64() >= capacity)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Index " + index->ToString() +
                    " is out of bounds for a buffer of " +
                    std::to_string(capacity) + " bytes."
                );
            }
        }

        node.EvaluatedType = Type::MakeUnsigned(8);
        return node.EvaluatedType;
    }

    if (baseType.IsArray())
    {
        const std::uint64_t count = baseType.ElementCount;

        if (const auto index = EvaluateConstExpr(*node.Children[1]))
        {
            if (index->IsNegative() ||
                index->BitLength() > 63 ||
                index->ToUInt64() >= count)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Index " + index->ToString() +
                    " is out of bounds for an array of " +
                    std::to_string(count) + " elements."
                );
            }
        }

        node.EvaluatedType = *baseType.SubType;
        return node.EvaluatedType;
        
    }

    // Num ponteiro T* o indice escala por sizeof(T) e o resultado e T.
    if (baseType.IsPointer())
    {
        const auto pointee = baseType.Pointee();
        node.EvaluatedType = (pointee && !pointee->IsVoid())
            ? *pointee
            : Type::MakeUnsigned(8);
        return node.EvaluatedType;
    }

    m_Diagnostics.Add(
        DiagnosticLevel::Error,
        node.GetLocation(),
        "Cannot index '" + baseType.DisplayName() + "'; expected a buffer or a pointer."
    );
    node.EvaluatedType = Type::MakeInvalid();
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeIf(
    IfNode& node
)
{
    AnalyzeCondition(node.Condition.get(), node.GetLocation());
    if (node.Then)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Then).Statements);
    }
    if (node.Else)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Else).Statements);
    }
    return Type::MakeVoid();
}

Type SemanticAnalyzer::AnalyzeWhile(
    WhileNode& node
)
{
    AnalyzeCondition(node.Condition.get(), node.GetLocation());
    ++m_LoopDepth;
    if (node.Body)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Body).Statements);
    }
    --m_LoopDepth;
    return Type::MakeVoid();
}

Type SemanticAnalyzer::AnalyzeFor(
    ForNode& node
)
{
    if (node.Init)
    {
        AnalyzeExpression(*node.Init);
    }
    // A seccao do teste e opcional num 'for': vazia significa loop infinito,
    // que e precisamente o que o lowering emite (so sai por 'break'/'return').
    if (node.Condition)
    {
        AnalyzeCondition(node.Condition.get(), node.GetLocation());
    }
    if (node.Step)
    {
        AnalyzeExpression(*node.Step);
    }
    // O 'step' e analisado com a profundidade exterior: um 'break' la nao
    // teria alvo, porque o corpo e que e o loop.
    ++m_LoopDepth;
    if (node.Body)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Body).Statements);
    }
    --m_LoopDepth;
    return Type::MakeVoid();
}

// Um condicional e qualquer expressao inteira (inclui o u8 de uma comparacao,
// o bool u1 e um ponteiro); qualquer valor nao-zero e verdadeiro.
void SemanticAnalyzer::AnalyzeCondition(Node* condition, const SourceLocation& location)
{
    if (!condition)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Control-flow condition is missing."
        );
        return;
    }

    const Type type = AnalyzeExpression(*condition);

    if (!type.IsValid() || (!type.IsInteger() && !type.IsPointer()))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Condition must be an integer, pointer or comparison, but got '" +
            type.DisplayName() + "'."
        );
    }
}

void SemanticAnalyzer::AnalyzeStatements(std::vector<NodePtr>& statements)
{
    for (auto& child : statements)
    {
        if (child)
        {
            AnalyzeExpression(*child);
        }
    }
}

Type SemanticAnalyzer::AnalyzeBinary(
    BinaryNode& node
)
{
    if (node.Children.size() < 2 || !node.Children[0] || !node.Children[1])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    Type leftType = AnalyzeExpression(*node.Children[0]);
    Type rightType = AnalyzeExpression(*node.Children[1]);

    if (!leftType.IsValid() || !rightType.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // Literais decimais adotam o tipo fixed/float do outro operando.
    if (leftType.IsFixed() || leftType.IsFloat())
    {
        ResolveDecimalLiteral(*node.Children[1], leftType);
        rightType = node.Children[1]->EvaluatedType;
    }

    if (rightType.IsFixed() || rightType.IsFloat())
    {
        ResolveDecimalLiteral(*node.Children[0], rightType);
        leftType = node.Children[0]->EvaluatedType;
    }

    switch (node.Operation)
    {
        case BinaryOperation::Add:
        case BinaryOperation::Sub:
            // Slice / Truncamento de buffer:
            //   `b + K` avanca K BYTES e reduz o tamanho restante (cabeca).
            //   `b - K` mantem o endereco e reduz K BYTES do tamanho (cauda).
            // Ambos preservam a categoria Buffer com o tamanho restante em
            // tempo de compilacao. K tem de ser uma constante nao negativa.
            if ((node.Operation == BinaryOperation::Add || node.Operation == BinaryOperation::Sub) && leftType.IsBuffer())
            {
                if (!rightType.IsInteger())
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Buffer slice offset must be an integer, but got '" +
                        rightType.DisplayName() + "'."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }

                const auto offset = EvaluateConstExpr(*node.Children[1]);
                if (!offset || offset->IsNegative() || offset->BitLength() > 63)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Buffer slice offset must be a non-negative compile-time constant."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }

                const std::uint64_t bytes = offset->ToUInt64();
                const std::uint64_t remainingBits = leftType.Bits;
                if (bytes * 8 > remainingBits)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Buffer slice is out of bounds: wanted " +
                        std::to_string(bytes) + " bytes, but only " +
                        std::to_string(remainingBits / 8) + " bytes remain."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }

                node.EvaluatedType = Type::MakeBuffer(
                    static_cast<std::uint32_t>(remainingBits - bytes * 8)
                );
                return node.EvaluatedType;
            }

            // Distancia entre ponteiros: p - q devolve um inteiro com sinal
            // na largura do ponteiro (em elementos, nao em bytes).
            if (node.Operation == BinaryOperation::Sub &&
                leftType.IsPointer() && rightType.IsPointer())
            {
                node.EvaluatedType = Type::MakeSigned(
                    leftType.Bits > 0 ? leftType.Bits : rightType.Bits
                );
                return node.EvaluatedType;
            }

            // Aritmética de ponteiro em bytes: p + n / p - n.
            if (leftType.IsPointer() && rightType.IsInteger())
            {
                if (rightType.Bits > 64)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Pointer offset excede 64 bits; offsets largos nao sao suportados."
                    );
                }
                node.EvaluatedType = leftType;
                return node.EvaluatedType;
            }

            if (leftType.IsInteger() && rightType.IsPointer() &&
                node.Operation == BinaryOperation::Add)
            {
                if (leftType.Bits > 64)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Pointer offset excede 64 bits; offsets largos nao sao suportados."
                    );
                }
                node.EvaluatedType = rightType;
                return node.EvaluatedType;
            }

            if (!leftType.IsNumeric() || !rightType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Arithmetic operator requires numeric operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = leftType.GetCommonType(rightType);

            if (!node.EvaluatedType.IsValid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Invalid arithmetic between '" + leftType.DisplayName() + "' and '" +
                    rightType.DisplayName() +
                    "'; fixed-point operands must share the same scale (rescale with static_cast)."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            FoldConstant(node);
            return node.EvaluatedType;

        case BinaryOperation::Mul:
        case BinaryOperation::Div:
            if (!leftType.IsNumeric() || !rightType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Arithmetic operator requires numeric operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = leftType.GetCommonType(rightType);

            if (!node.EvaluatedType.IsValid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Invalid arithmetic between '" + leftType.DisplayName() + "' and '" +
                    rightType.DisplayName() +
                    "'; fixed-point operands must share the same scale (rescale with static_cast)."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            // Divisao inteira ou em ponto fixo por zero e sempre um erro; em
            // float a IEEE 754 define o resultado (+-Inf/NaN).
            if (node.Operation == BinaryOperation::Div &&
                !node.EvaluatedType.IsFloat())
            {
                const auto divisor = EvaluateConstExpr(*node.Children[1]);

                if (divisor.has_value() && divisor->IsZero())
                {
                    m_Diagnostics.Add(
                        DiagnosticCode::E0224_DivisionByZero,
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Division by zero in a constant expression."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }
            }

            FoldConstant(node);
            return node.EvaluatedType;

        case BinaryOperation::Mod:
            if ((!leftType.IsInteger() || !rightType.IsInteger()) &&
                !(leftType.IsFixed() && rightType.IsFixed()))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Modulo operator requires integer or fixed-point operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = leftType.GetCommonType(rightType);

            if (!node.EvaluatedType.IsValid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Invalid modulo between '" + leftType.DisplayName() + "' and '" +
                    rightType.DisplayName() +
                    "'; fixed-point operands must share the same scale (rescale with static_cast)."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            if (const auto divisor = EvaluateConstExpr(*node.Children[1]);
                divisor.has_value() && divisor->IsZero())
            {
                m_Diagnostics.Add(
                    DiagnosticCode::E0224_DivisionByZero,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Modulo by zero in a constant expression."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            FoldConstant(node);
            return node.EvaluatedType;

        case BinaryOperation::And:
        case BinaryOperation::Or:
        case BinaryOperation::Xor:
        case BinaryOperation::Lshift:
        case BinaryOperation::Rshift:
            if (!leftType.IsInteger() || !rightType.IsInteger())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Bitwise operator requires integer operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
            node.EvaluatedType = leftType.GetCommonType(rightType);
            FoldConstant(node);
            return node.EvaluatedType;

        case BinaryOperation::LogicalAnd:
        case BinaryOperation::LogicalOr:
        {
            // Cada lado e um condicional isolado (qualquer valor nao-zero e
            // verdadeiro), por isso os dois tipos nao precisam de coincidir:
            // os ramos nunca se combinam aritmeticamente.
            const auto checkOperand = [&](const Type& type, const char* side)
            {
                if (type.IsValid() && (type.IsInteger() || type.IsPointer()))
                {
                    return true;
                }

                m_Diagnostics.Add(
                    DiagnosticCode::E0205_InvalidBinaryOperandTypes,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    std::string("The ") + side + " operand of a logical operator must be an integer or a pointer, but got '" +
                    type.DisplayName() + "'."
                );
                return false;
            };

            if (!checkOperand(leftType, "left") || !checkOperand(rightType, "right"))
            {
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = Type::MakeUnsigned(8);
            return node.EvaluatedType;
        }

        case BinaryOperation::Eq:
        case BinaryOperation::Ne:
        case BinaryOperation::Lt:
        case BinaryOperation::Gt:
        case BinaryOperation::Le:
        case BinaryOperation::Ge:
        {
            // Fase A: comparações entre inteiros, entre ponteiros, entre
            // blocos, ponteiro vs inteiro nulo (null pointer check) e
            // inteiros wide *unsigned* (o runtime compara bytes, logo so
            // unsigned e seguro; wide signed exigiria __emux_wcmp com sinal,
            // que ainda nao existe).
            const bool integerPair = leftType.IsInteger() && rightType.IsInteger();
            const bool pointerPair = leftType.IsPointer() && rightType.IsPointer();

            // Bloco com bloco: as capacidades decidem em tempo de compilacao,
            // os bytes comuns em runtime, e só num empate de bytes vale o
            // sinal da diferenca de capacidades. Ver Ideias.txt.
            const bool bufferPair = leftType.IsBuffer() && rightType.IsBuffer();

            // Float com float, ou ponto fixo com ponto fixo (mesma escala).
            const bool floatPair = leftType.IsFloat() && rightType.IsFloat();
            const bool fixedPair =
                leftType.IsFixed() && rightType.IsFixed() &&
                leftType.Scale == rightType.Scale;

            // Null pointer: ponteiro vs inteiro constante 0 (ou vice-versa).
            // O literal 0 e tipado como f64 por omissao, por isso aceitamos
            // qualquer tipo numerico e verificamos o valor zero.
            const bool nullPtrPair =
                (leftType.IsPointer() && rightType.IsNumeric() &&
                 IsNullPointerConstant(*node.Children[1])) ||
                (rightType.IsPointer() && leftType.IsNumeric() &&
                 IsNullPointerConstant(*node.Children[0]));

            if (!integerPair && !pointerPair && !bufferPair &&
                !floatPair && !fixedPair && !nullPtrPair)
            {
                m_Diagnostics.Add(
                    DiagnosticCode::E0205_InvalidBinaryOperandTypes,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Comparison requires two integers, two pointers or two blocks, but got '" +
                    leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            if (fixedPair && leftType.Scale != rightType.Scale)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Comparison of fixed-point values requires the same scale on both sides."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            // Wide integers (signed ou unsigned) sao comparados com
            // __emux_wcmp, que agora respeita o parâmetro de sinal.
            // Float e fixed sao comparados com __emux_f_cmp.

            node.EvaluatedType = Type::MakeUnsigned(8);
            return node.EvaluatedType;
        }
    }

    node.EvaluatedType = leftType.GetCommonType(rightType);
    FoldConstant(node);
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeCast(
    CastNode& node
)
{
    if (node.Children.empty() || !node.Children[0])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    auto target = ResolveType(node.Type.Text, m_CurrentScopePrefix);

    if (!target.has_value() || !target->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Unknown or invalid type '" + node.Type.Text + "' in cast."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    const Type source = AnalyzeExpression(*node.Children[0]);

    if (!source.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // Literais decimais adotam o tipo para o qual sao explicitamente
    // convertidos.
    if (IsDecimalLiteralNode(*node.Children[0]))
    {
        ResolveDecimalLiteral(*node.Children[0], *target);
    }

    const bool sameBits = target->Bits == source.Bits;
    bool valid = false;

    if (node.Kind == CastKind::Static)
    {
        if (target->IsVoid())
        {
            valid = true;
        }
        else if (target->IsNumeric() && source.IsNumeric())
        {
            valid = true;
        }
        else if (target->IsPointer() && source.IsPointer() && sameBits)
        {
            // Como em C++: static_cast entre ponteiros só é permitido quando
            // um dos lados é void* ou quando o tipo é o mesmo.
            auto targetPointee = target->Pointee();
            auto sourcePointee = source.Pointee();
            valid =
                (targetPointee && targetPointee->IsVoid()) ||
                (sourcePointee && sourcePointee->IsVoid()) ||
                (*target == source);
        }
        else if (target->IsPointer() && source.IsBuffer())
        {
            // O cast explicito de um bloco b para T* continua a exigir
            // sizeof(T) <= tamanho do bloco.
            const std::shared_ptr<Type> pointee = target->Pointee();
            const std::uint32_t required =
                (pointee && !pointee->IsVoid()) ? pointee->GetByteSize() : 1;
            valid = source.GetByteSize() >= required;
        }
        else if (target->IsNumeric() && source.IsBuffer())
        {
            // Leitura de bytes: static_cast<T>(bloco ou view `b + K`) carrega o
            // container fisico de T a partir do endereco. O limite vem do
            // tamanho RESTANTE da view, e a largura exigida e a com que o
            // backend carrega (Representacao().GetByteSize()), nao a dos Bits
            // logicos — um q32.16 ocupa 4 bytes, um i129 ocupa 17.
            const std::uint32_t required = target->Representation().GetByteSize();

            if (source.GetByteSize() >= required)
            {
                valid = true;
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Cast to '" + target->DisplayName() + "' reads " +
                    std::to_string(required) + " bytes, but the buffer has only " +
                    std::to_string(source.GetByteSize()) + " bytes remaining."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
        }
    }
    else
    {
        // reinterpret_cast: mesma representacao, sem conversão de valor. Vale
        // para numericos de igual largura e para ponteiro <-> inteiro do
        // tamanho do ponteiro.
        const bool numericPair = target->IsNumeric() && source.IsNumeric();
        const bool pointerPair =
            (target->IsPointer() && (source.IsPointer() || source.IsInteger())) ||
            (source.IsPointer() && (target->IsPointer() || target->IsInteger()));
        valid = sameBits && (numericPair || pointerPair);
    }

    if (!valid)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            std::string("Invalid ") +
            (node.Kind == CastKind::Static ? "static_cast" : "reinterpret_cast") +
            " from '" + source.DisplayName() + "' to '" + target->ToString() + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    node.EvaluatedType = *target;

    if (m_PointerBits == 32 && (RequiresX64Runtime(*target) || RequiresX64Runtime(source)))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Cast entre '" + source.DisplayName() + "' e '" + target->DisplayName() +
            "' exige x86_64; inteiros largos, float e ponto fixo nao tem runtime em x86."
        );
        return node.EvaluatedType;
    }

    if (node.Kind == CastKind::Static &&
        target->Representation().IsInteger())
    {
        if (auto value = EvaluateConstExpr(*node.Children[0]))
        {
            const Type repr = target->Representation();
            node.FoldedValue = value->WrappedTo(repr.Bits, repr.IsSigned());
            return node.EvaluatedType;
        }
    }

    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeSizeof(
    SizeofNode& node
)
{
    Type operandType = Type::MakeInvalid();

    if (!node.Children.empty() && node.Children[0])
    {
        // A expressao e analisada apenas pelo tipo: FoldedValue no proprio no
        // impede o lowering de a avaliar ou de gerar qualquer acesso em runtime.
        operandType = AnalyzeExpression(*node.Children[0]);
    }
    else
    {
        if (const auto resolved = ResolveType(node.Type.Text, m_CurrentScopePrefix))
        {
            // Um identificador que so e um parametro de template nao resolvido
            // (ex. 'g8' nao e tipo) nao serve para sizeof: continua a busca como
            // variavel.
            if (!resolved->IsTemplateParam())
            {
                operandType = *resolved;
            }
        }

        if (!operandType.IsValid())
        {
            // Um identificador isolado e ambiguo no parser (sizeof(x)): quando
            // nao nomeia um tipo, pode nomear uma variavel local/global, um
            // parametro ou um using built-in (ex: usize). Busca por sufixo para
            // nao depender do prefixo de secao/funcao.
            std::string simple = node.Type.Text;
            std::string suffix = "::" + simple;

            bool found = false;
            for (const auto& [name, type] : m_Semantic.Variables)
            {
                // Nome simples (ex. global 'g8') ou sufixo '::nome' (ex.
                // local 'Start::x' ou global 'Main::g8').
                if (name == simple ||
                    (name.size() >= suffix.size() &&
                     name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0))
                {
                    operandType = type;
                    found = true;
                    break;
                }
            }

            if (!found)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Unknown type or variable '" + node.Type.Text + "' in sizeof."
                );
            }
        }
    }

    if (!operandType.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    if (operandType.IsVoid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "sizeof cannot be applied to 'void'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // sizeof tem semantica de usize: inteiro sem sinal com a largura de
    // ponteiro do alvo. O valor e sempre uma constante de compilacao.
    node.EvaluatedType = Type::MakeUnsigned(m_PointerBits);
    node.FoldedValue = BigInt::FromUInt64(operandType.GetByteSize());
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeExpression(
    Node& node
)
{
    const NodeType type = node.GetType();

    switch (type)
    {
        case NodeType::Literal:
        {
            LiteralNode& lit = static_cast<LiteralNode&>(node);

            if (lit.Value.Type == TokenType::String)
            {
                lit.EvaluatedType = Type::MakePointer(
                    Type::MakeUnsigned(8),
                    m_PointerBits
                );
                return lit.EvaluatedType;
            }

            // Literais decimais sem contexto explicito sao f64 por omissao.
            if (IsDecimalLiteralNode(lit))
            {
                lit.EvaluatedType = Type::MakeFloat(64);
                return lit.EvaluatedType;
            }

            const auto value = ParseNumberLiteral(lit.Value);

            if (!value.has_value())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    lit.GetLocation(),
                    "Invalid number '" + lit.Value.Text + "'."
                );
                lit.EvaluatedType = Type::MakeInvalid();
                return lit.EvaluatedType;
            }

            lit.FoldedValue = *value;
            lit.EvaluatedType = MinimalTypeForValue(*value);
            return lit.EvaluatedType;
        }

        case NodeType::Declaration:
            // Declaracao no corpo da funcao (ou dentro de um bloco de controlo).
            AnalyzeDeclaration(static_cast<DeclarationNode&>(node));
            return node.EvaluatedType;

        case NodeType::VariableCall:
        {
            VariableCallNode& varCall = static_cast<VariableCallNode&>(node);
            return AnalyzeVariableCall(varCall);
        }

        case NodeType::FunctionCall:
        {
            FunctionCallNode& funcCall = static_cast<FunctionCallNode&>(node);
            return AnalyzeFunctionCall(funcCall);
        }

        case NodeType::Assign:
        {
            AssignmentNode& assign = static_cast<AssignmentNode&>(node);
            AnalyzeAssignment(assign);
            return assign.EvaluatedType;
        }

        case NodeType::Unary:
        {
            UnaryNode& unary = static_cast<UnaryNode&>(node);
            return AnalyzeUnary(unary);
        }

        case NodeType::Index:
        {
            IndexNode& index = static_cast<IndexNode&>(node);
            return AnalyzeIndex(index);
        }

        case NodeType::MemberAccess:
        {
            MemberAccessNode& member = static_cast<MemberAccessNode&>(node);
            return AnalyzeMember(member);
        }

        case NodeType::Aggregate:
            // Um agregado anonimo so ganha tipo no contexto de uma struct alvo;
            // a validacao real acontece em AnalyzeAggregate (init/atribuicao).
            node.EvaluatedType = Type::MakeInvalid();
            return node.EvaluatedType;

        case NodeType::Binary:
        {
            BinaryNode& binary = static_cast<BinaryNode&>(node);
            return AnalyzeBinary(binary);
        }

        case NodeType::Cast:
        {
            CastNode& cast = static_cast<CastNode&>(node);
            return AnalyzeCast(cast);
        }

        case NodeType::Sizeof:
        {
            SizeofNode& size = static_cast<SizeofNode&>(node);
            return AnalyzeSizeof(size);
        }

        case NodeType::Return:
        {
            ReturnNode& ret = static_cast<ReturnNode&>(node);
            const bool hasValue = !ret.Children.empty() && ret.Children[0] != nullptr;
            Type valueType = hasValue
                ? AnalyzeExpression(*ret.Children[0])
                : Type::MakeVoid();

            if (hasValue && ret.Children[0] && m_CurrentReturnType.has_value())
            {
                if (IsDecimalLiteralNode(*ret.Children[0]))
                {
                    if (!ResolveDecimalLiteral(*ret.Children[0], *m_CurrentReturnType))
                    {
                        const Type repr = m_CurrentReturnType->Representation();

                        if (!repr.IsFixed() && !repr.IsFloat())
                        {
                            m_Diagnostics.Add(
                                DiagnosticLevel::Error,
                                ret.GetLocation(),
                                "Decimal literal cannot be returned as '" +
                                m_CurrentReturnType->DisplayName() +
                                "'; use a fixed or float return type, or static_cast."
                            );
                            return Type::MakeVoid();
                        }
                    }

                    valueType = ret.Children[0]->EvaluatedType;
                }
            }

            if (!m_CurrentReturnType.has_value())
            {
                return Type::MakeVoid();
            }

            const Type& returnType = *m_CurrentReturnType;
            const std::string& functionName = m_CurrentFunctionName;

            if (returnType.IsVoid())
            {
                if (hasValue)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        ret.GetLocation(),
                        "Void function '" + functionName + "' cannot return a value."
                    );
                }
            }
            else if (!hasValue || valueType.IsVoid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    ret.GetLocation(),
                    "Function '" + functionName + "' must return a value of type '" + returnType.DisplayName() + "'."
                );
            }
            else if (IsWideInteger(valueType))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    ret.GetLocation(),
                    "Valor de retorno excede 64 bits; retornos largos nao sao suportados."
                );
            }
            else if (returnType.IsPointer() && valueType.IsBuffer() &&
                     ret.Children[0] &&
                     !RestrictedBufferName(*ret.Children[0]).empty())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    ret.GetLocation(),
                    "Buffer '" + RestrictedBufferName(*ret.Children[0]) +
                    "' is declared [[restrict]]; returning it as '" +
                    returnType.DisplayName() + "' requires an explicit static_cast."
                );
            }
            else if (valueType.IsValid() && !returnType.CanAssignFrom(valueType) &&
                     !(returnType.IsPointer() && valueType.IsPointer() &&
                       returnType.Pointee() && valueType.Pointee() &&
                       IsStructType(*returnType.Pointee()) && IsStructType(*valueType.Pointee()) &&
                       StructsCompatible(*returnType.Pointee(), *valueType.Pointee())) &&
                     !(returnType.IsPointer() && valueType.IsInteger() &&
                       ret.Children[0] && IsNullPointerConstant(*ret.Children[0])))
            {
                const DiagnosticLevel level =
                    IsReinterpretationConversion(returnType, valueType)
                        ? DiagnosticLevel::Error
                        : DiagnosticLevel::Warning;

                m_Diagnostics.Add(
                    level,
                    ret.GetLocation(),
                    "Implicit conversion from '" + valueType.DisplayName() + "' to '" + returnType.DisplayName() + "' in return of '" + functionName + "'."
                );
            }

            return Type::MakeVoid();
        }

        case NodeType::If:
            return AnalyzeIf(static_cast<IfNode&>(node));

        case NodeType::Block:
            AnalyzeStatements(static_cast<BlockNode&>(node).Statements);
            return Type::MakeVoid();

        case NodeType::While:
            return AnalyzeWhile(static_cast<WhileNode&>(node));

        case NodeType::For:
            return AnalyzeFor(static_cast<ForNode&>(node));

        case NodeType::Break:
        case NodeType::Continue:
        {
            // Os alvos vivem na pilha de loops do lowering; aqui so se
            // garante que o statement esta de facto dentro de um loop.
            if (m_LoopDepth == 0)
            {
                DiagnosticCode code = (node.GetType() == NodeType::Break)
                    ? DiagnosticCode::E0212_BreakOutsideLoop
                    : DiagnosticCode::E0213_ContinueOutsideLoop;
                m_Diagnostics.Add(
                    code,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    std::string("'") + (node.GetType() == NodeType::Break ? "break" : "continue") +
                    "' is only allowed inside a 'while' or a 'for' loop."
                );
            }
            return Type::MakeVoid();
        }

        default:
            return Type::MakeVoid();
    }
}

void ValidateModuleCalls(
    const SemanticContext& semantic,
    Diagnostics& diagnostics
)
{
    for (const auto& [name, signatures] : semantic.FunctionCalls)
    {
        auto it = semantic.Functions.find(name);

        if (it == semantic.Functions.end())
        {
            DiagnosticCode code = DiagnosticCode::E0201_UndefinedSymbol;
            std::string message = "Function '" + name + "' not defined.";

            if (semantic.PrivateFunctions.contains(name))
            {
                code = DiagnosticCode::E0221_PrivateSymbolAccess;
                message = "Function '" + name + "' is local to module '" +
                    ModuleOfSymbol(name) + "' and is not accessible here.";
            }
            else if (semantic.PublicFunctions.contains(name))
            {
                code = DiagnosticCode::E0231_ModuleNotImported;
                message = "Function '" + name + "' belongs to module '" +
                    ModuleOfSymbol(name) + "', which is not imported.";
            }

            for (const FunctionCallSignature& signature : signatures)
            {
                diagnostics.Add(code, signature.Location, message);
            }
            continue;
        }

        const FunctionSignature& functionSignature = it->second;
        std::size_t numberOfParams = functionSignature.ParameterTypes.size();

        for (const FunctionCallSignature& signature : signatures)
        {
            std::size_t numberOfParamsReceived = signature.ParameterTypes.size();

            if (numberOfParams != numberOfParamsReceived)
            {
                diagnostics.Add(
                    DiagnosticLevel::Error,
                    signature.Location,
                    "Function '" +
                    name + "' expects " + std::to_string(numberOfParams) +
                    ", but received " + std::to_string(numberOfParamsReceived)
                );
                break;
            }

            for (size_t i = 0; i < numberOfParams; ++i)
            {
                const Type& left = signature.ParameterTypes[i];
                const Type& right = functionSignature.ParameterTypes[i];

                if (!left.IsValid() || !right.IsValid()) continue;

                // Um bloco b [[restrict]] nao converte implicitamente para
                // ponteiro; o chamador tem de usar static_cast.
                if (i < signature.RestrictedBuffers.size() &&
                    signature.RestrictedBuffers[i] &&
                    right.IsPointer() && left.IsBuffer())
                {
                    diagnostics.Add(
                        DiagnosticLevel::Error,
                        signature.Location,
                        "Buffer argument is declared [[restrict]]; conversion to '" +
                        right.DisplayName() + "' in function call '" + name +
                        "' requires an explicit static_cast."
                    );
                    break;
                }

                // Parametro de struct: a compatibilidade segue a copia —
                // identidade nominal por omissao, equivalencia estrutural quando
                // alguma das structs e [[unrestrict]]. [[restrict]] no parametro
                // exige o tipo nominal exato, rejeitando structs apenas com o
                // mesmo layout (e literais anonimos, que nao tem identidade).
                if (IsStructType(semantic, right))
                {
                    const bool strict =
                        i < functionSignature.ParameterRestricted.size() &&
                        functionSignature.ParameterRestricted[i];

                    const bool structOk = strict
                        ? (left.Kind == TypeKind::Nominal && left.Name == right.Name)
                        : (IsStructType(semantic, left) &&
                           StructsCompatible(semantic, right, left));

                    if (!structOk)
                    {
                        diagnostics.Add(
                            DiagnosticLevel::Error,
                            signature.Location,
                            strict
                                ? "Parametro [[restrict]] de '" + name +
                                  "' exige a struct nominal '" + right.DisplayName() +
                                  "'; '" + left.DisplayName() +
                                  "' nao e exatamente esse tipo (structs apenas com o "
                                  "mesmo layout ou literais anonimos sao rejeitados)."
                                : "Impossible conversion of " + left.DisplayName() +
                                  " to " + right.DisplayName() +
                                  " in function call '" + name + "'."
                        );
                        break;
                    }
                    continue;
                }

                const bool restricted =
                    i < functionSignature.ParameterRestricted.size() &&
                    functionSignature.ParameterRestricted[i];

                bool compatible = restricted
                    ? right.CanAssignFrom(left)
                    : right.Representation().CanAssignFrom(left.Representation());

                // Replacement (ideia 2): ponteiro Base* aceita Derived*
                if (!compatible && right.IsPointer() && left.IsPointer() &&
                    right.Pointee() && left.Pointee() &&
                    IsStructType(semantic, *right.Pointee()) && IsStructType(semantic, *left.Pointee()) &&
                    StructsCompatible(semantic, *right.Pointee(), *left.Pointee()))
                {
                    compatible = true;
                }

                if (!compatible &&
                    right.IsPointer() && left.IsInteger() &&
                    i < signature.LiteralValues.size() &&
                    signature.LiteralValues[i].has_value() &&
                    *signature.LiteralValues[i] == 0)
                {
                    // Ponteiro nulo constante: 0 e aceite sem cast.
                    compatible = true;
                }

                if (!compatible &&
                    i < signature.LiteralValues.size() &&
                    signature.LiteralValues[i].has_value() &&
                    FitsLiteral(right, *signature.LiteralValues[i]))
                {
                    compatible = true;
                }

                if (!compatible)
                {
                    diagnostics.Add(
                        DiagnosticLevel::Error,
                        signature.Location,
                        "Impossible conversion of " +
                        left.DisplayName() + " to " +
                        right.DisplayName() +
                        " in function call '"+
                        name +
                        "'."
                    );
                    break;
                }
            }
        }
    }
}

void ValidateProjectSemantic(
    SemanticContext& semantic,
    Diagnostics& diagnostics
)
{
    std::vector<std::string> entryModules;
    for (const auto& [name, scope] : semantic.Scopes)
    {
        (void)scope;
        if (IsEntryModuleName(name))
        {
            entryModules.push_back(name);
        }
    }

    if (entryModules.empty())
    {
        diagnostics.Add(
            DiagnosticLevel::Fatal,
            {},
            "Section 'Main' not found! This is the entry point."
        );
        return;
    }

    // [Main], [main] e [MAIN] são módulos distintos (identidade exata), mas
    // todos disputam o papel de entrada. Mais do que uma grafia é ambíguo.
    if (entryModules.size() > 1)
    {
        std::sort(entryModules.begin(), entryModules.end());
        std::string names;
        for (const std::string& name : entryModules)
        {
            if (!names.empty()) names += ", ";
            names += "[" + name + "]";
        }
        diagnostics.Add(
            DiagnosticLevel::Fatal,
            {},
            "Multiple entry modules found (" + names +
            "); the entry module may use only one spelling."
        );
        return;
    }

    const std::string entryModule = entryModules.front();
    semantic.EntryModule = entryModule;

    const std::string startKey = entryModule + "::Start";
    const std::string underscoreStartKey = entryModule + "::_Start";

    if (!semantic.Functions.contains(startKey) && !semantic.Functions.contains(underscoreStartKey))
    {
        diagnostics.Add(
            DiagnosticLevel::Fatal,
            {},
            "Function '" + entryModule + "::Start' or '" + entryModule + "::_Start' not found! This is the entry point."
        );
    }

    for (const std::string& entry : { startKey, underscoreStartKey })
    {
        if (semantic.Imports.contains(entry))
        {
            diagnostics.Add(
                DiagnosticLevel::Fatal,
                {},
                "Entry point function '" + entry + "' cannot be imported."
            );
        }
    }

    // A assinatura da entrada e validada aqui, na semantica, para que qualquer
    // consumidor (CLI, runner de diagnostico ou testes in-process) a rejeite
    // antes de gerar codigo.
    const FunctionSignature* entrySignature = nullptr;
    for (const std::string& entry : { startKey, underscoreStartKey })
    {
        const auto found = semantic.Functions.find(entry);
        if (found != semantic.Functions.end())
        {
            entrySignature = &found->second;
            break;
        }
    }

    if (!entrySignature)
    {
        return;
    }

    if (entrySignature->ReturnType.IsValid() && !entrySignature->ReturnType.IsInteger())
    {
        diagnostics.Add(
            DiagnosticCode::E0200_TypeMismatch,
            DiagnosticLevel::Fatal,
            {},
            "Entry point function must return an integer type, but returns '" +
            entrySignature->ReturnType.ToString() + "'."
        );
    }

    if (!entrySignature->ParameterTypes.empty())
    {
        diagnostics.Add(
            DiagnosticCode::E0208_ArgumentCountMismatch,
            DiagnosticLevel::Fatal,
            {},
            "Entry point function must not declare parameters."
        );
    }
}

void ValidateSemantic(
    SemanticContext& semantic,
    Diagnostics& diagnostics
)
{
    ValidateModuleCalls(semantic, diagnostics);
    ValidateProjectSemantic(semantic, diagnostics);
}

namespace
{

void InitModuleSemantics(
    std::vector<Module>& modules,
    const ModuleDependencyGraph& graph,
    std::uint32_t ptrBits
)
{
    std::unordered_map<std::string, Module*> byName;
    for (Module& module : modules)
    {
        byName.emplace(module.Name, &module);
        module.Semantic.ModuleName = module.Name;

        if (const auto imports = graph.Imports.find(module.Name);
            imports != graph.Imports.end())
        {
            module.Semantic.ImportedModules = imports->second;
        }

        if (const auto friends = graph.Friends.find(module.Name);
            friends != graph.Friends.end())
        {
            module.Semantic.FriendDeclarations = friends->second;
        }

        RegisterBuiltinTypes(module.Semantic, ptrBits);
        for (const auto& [name, scope] : module.Frontend.Scopes)
        {
            module.Semantic.Scopes.emplace(name, scope);
        }
    }

    // 'friend B' em A concede a B acesso aos 'local' de A. A inversao da
    // relacao e feita aqui para que a distribuicao de simbolos privados saiba
    // quem sao os destinatarios.
    for (Module& module : modules)
    {
        for (const std::string& friendName : module.Semantic.FriendDeclarations)
        {
            const auto target = byName.find(friendName);
            if (target != byName.end())
            {
                target->second->Semantic.FriendModules.insert(module.Name);
            }
        }
    }
}

void CollectTypesAndScopes(
    const std::vector<Module>& modules,
    SemanticContext& projectInterface,
    Diagnostics& diagnostics
)
{
    for (const Module& module : modules)
    {
        for (const auto& [name, alias] : module.Semantic.TypeAliases)
        {
            auto [it, inserted] = projectInterface.TypeAliases.emplace(name, alias);
            if (!inserted && (it->second.Target != alias.Target || it->second.Unrestricted != alias.Unrestricted))
            {
                diagnostics.Add(DiagnosticLevel::Error, alias.Location,
                    "Definicao conflitante para o alias de tipo '" + name + "'.");
            }
        }
        for (const auto& [name, elem] : module.Semantic.EnumElements)
            projectInterface.EnumElements.emplace(name, elem);
        for (const auto& [name, resolved] : module.Semantic.ResolvedTypes)
        {
            const auto sit = module.Semantic.Structs.find(name);
            if (sit != module.Semantic.Structs.end() && !sit->second.IsExported) continue;
            projectInterface.ResolvedTypes.emplace(name, resolved);
        }
        for (const auto& [name, info] : module.Semantic.Structs)
            if (info.IsExported) projectInterface.Structs.emplace(name, info);
        for (const auto& [name, scope] : module.Semantic.Scopes)
            projectInterface.Scopes.emplace(name, scope);
    }
}

bool SymbolVisibleTo(const Module& module, std::string_view symbol)
{
    const std::string owner = ModuleOfSymbol(symbol);
    return owner.empty() ||
        owner == module.Name ||
        module.Semantic.ImportedModules.contains(owner);
}

void DistributeTypesAndScopes(std::vector<Module>& modules, const SemanticContext& projectInterface)
{
    for (Module& module : modules)
    {
        for (const auto& [name, alias] : projectInterface.TypeAliases)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.TypeAliases.emplace(name, alias);
        }
        for (const auto& [name, elem] : projectInterface.EnumElements)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.EnumElements.emplace(name, elem);
        }
        for (const auto& [name, resolved] : projectInterface.ResolvedTypes)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.ResolvedTypes.emplace(name, resolved);
        }
        for (const auto& [name, info] : projectInterface.Structs)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.Structs.emplace(name, info);
        }

        // Os escopos continuam globais: sao metadados de modulo usados para
        // detetar a entrada e nao simbolos que o utilizador possa referenciar.
        for (const auto& [name, scope] : projectInterface.Scopes)
            module.Semantic.Scopes.emplace(name, scope);
    }
}

void ConfigureTypeVisibility(std::vector<Module>& modules)
{
    std::unordered_set<std::string> publicTypes;
    std::unordered_map<std::string, StructInfo> privateStructs;
    std::unordered_map<std::string, Type> privateResolvedTypes;
    std::unordered_set<std::string> privateTypes;

    for (const Module& module : modules)
    {
        for (const auto& [name, alias] : module.Semantic.TypeAliases)
        {
            (void)alias;
            publicTypes.insert(name);
        }

        for (const auto& [name, info] : module.Semantic.Structs)
        {
            if (info.IsExported)
            {
                publicTypes.insert(name);
            }
            else
            {
                privateStructs.emplace(name, info);
                privateTypes.insert(name);
            }
        }

        for (const auto& [name, type] : module.Semantic.ResolvedTypes)
        {
            const auto structure = module.Semantic.Structs.find(name);
            if (structure == module.Semantic.Structs.end() || structure->second.IsExported)
            {
                publicTypes.insert(name);
            }
            else
            {
                privateResolvedTypes.emplace(name, type);
                privateTypes.insert(name);
            }
        }
    }

    for (Module& module : modules)
    {
        module.Semantic.PublicTypes = publicTypes;
        module.Semantic.PrivateTypes = privateTypes;
        module.Semantic.PrivateStructs = privateStructs;
        module.Semantic.PrivateResolvedTypes = privateResolvedTypes;

        // Amizade: copia os tipos privados dos modulos que concederam acesso.
        for (const std::string& friendName : module.Semantic.FriendModules)
        {
            for (const auto& [name, info] : privateStructs)
            {
                if (ModuleOfSymbol(name) == friendName)
                    module.Semantic.Structs.emplace(name, info);
            }
            for (const auto& [name, type] : privateResolvedTypes)
            {
                if (ModuleOfSymbol(name) == friendName)
                    module.Semantic.ResolvedTypes.emplace(name, type);
            }
        }
    }
}

void ConfigureValueVisibility(std::vector<Module>& modules)
{
    std::unordered_set<std::string> publicFunctions;
    std::unordered_set<std::string> publicVariables;
    std::unordered_map<std::string, FunctionSignature> privateFunctions;
    std::unordered_map<std::string, Type> privateVariables;
    std::unordered_set<std::string> privateConstVariables;
    std::unordered_set<std::string> privateRestrictedBuffers;

    for (const Module& module : modules)
    {
        for (const auto& [name, signature] : module.Semantic.Functions)
        {
            if (signature.IsExported) publicFunctions.insert(name);
            else privateFunctions.emplace(name, signature);
        }

        for (const auto& [name, type] : module.Semantic.Variables)
        {
            // Elementos de enum sao constantes publicas, nao variaveis
            // privadas: nao entram na classificacao de visibilidade.
            if (module.Semantic.EnumElements.contains(name)) continue;

            if (module.Semantic.ExportedVariables.contains(name))
            {
                publicVariables.insert(name);
            }
            else
            {
                privateVariables.emplace(name, type);
                if (module.Semantic.ConstVariables.contains(name))
                    privateConstVariables.insert(name);
                if (module.Semantic.RestrictedBuffers.contains(name))
                    privateRestrictedBuffers.insert(name);
            }
        }
    }

    for (Module& module : modules)
    {
        module.Semantic.PublicFunctions = publicFunctions;
        module.Semantic.PublicVariables = publicVariables;
        module.Semantic.PrivateFunctions = privateFunctions;
        module.Semantic.PrivateVariables = privateVariables;

        for (const std::string& friendName : module.Semantic.FriendModules)
        {
            for (const auto& [name, signature] : privateFunctions)
            {
                if (ModuleOfSymbol(name) == friendName)
                    module.Semantic.Functions.emplace(name, signature);
            }

            for (const auto& [name, type] : privateVariables)
            {
                if (ModuleOfSymbol(name) != friendName) continue;

                module.Semantic.Variables.emplace(name, type);
                if (privateConstVariables.contains(name))
                    module.Semantic.ConstVariables.insert(name);
                if (privateRestrictedBuffers.contains(name))
                    module.Semantic.RestrictedBuffers.insert(name);
            }
        }

        // Quem declara amigos tem de deixar os seus 'local' ligaveis no
        // objeto. A analise semantica continua a recusar o acesso a quem nao
        // seja amigo; isto so evita que o linker nao encontre o simbolo.
        if (!module.Semantic.FriendDeclarations.empty())
        {
            for (const auto& [name, signature] : privateFunctions)
            {
                (void)signature;
                if (ModuleOfSymbol(name) == module.Name)
                    module.Semantic.FriendLinkableSymbols.insert(name);
            }

            for (const auto& [name, type] : privateVariables)
            {
                (void)type;
                if (ModuleOfSymbol(name) == module.Name)
                    module.Semantic.FriendLinkableSymbols.insert(name);
            }
        }
    }
}

void CollectModuleExports(
    const Module& module,
    SemanticContext& projectInterface,
    std::unordered_map<std::string, std::string>& symbolOwner,
    Diagnostics& diagnostics
)
{
    for (const auto& [name, sig] : module.Semantic.Functions)
    {
        if (!sig.IsExported) continue;
        if (!projectInterface.Functions.emplace(name, sig).second)
        {
            diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, sig.Location,
                "Funcao '" + name + "' ja definida/exportada pelo modulo '" + symbolOwner[name] + "'.");
        }
        else symbolOwner[name] = module.Name;
    }

    for (const auto& name : module.Semantic.ExportedVariables)
    {
        auto varIt = module.Semantic.Variables.find(name);
        if (varIt == module.Semantic.Variables.end()) continue;
        if (!projectInterface.Variables.emplace(name, varIt->second).second)
        {
            diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, {},
                "Variavel '" + name + "' ja definida/exportada pelo modulo '" + symbolOwner[name] + "'.");
        }
        else
        {
            symbolOwner[name] = module.Name;
            if (module.Semantic.ConstVariables.contains(name)) projectInterface.ConstVariables.insert(name);
            if (module.Semantic.RestrictedBuffers.contains(name)) projectInterface.RestrictedBuffers.insert(name);
        }
    }

    for (const auto& [name, info] : module.Semantic.Imports)
    {
        auto [it, inserted] = projectInterface.Imports.emplace(name, info);
        if (!inserted && it->second.Symbol != info.Symbol)
        {
            diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, {},
                "Import '" + name + "' com simbolo nativo diferente ja definido pelo modulo '" + symbolOwner[name] + "'.");
        }
        else if (inserted) symbolOwner[name] = module.Name;
    }
}

void DistributeExportsToModules(std::vector<Module>& modules, const SemanticContext& projectInterface)
{
    for (Module& module : modules)
    {
        for (const auto& [name, sig] : projectInterface.Functions)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.Functions.emplace(name, sig);
        }

        for (const auto& [name, type] : projectInterface.Variables)
        {
            if (!SymbolVisibleTo(module, name)) continue;

            if (module.Semantic.Variables.emplace(name, type).second)
            {
                if (projectInterface.ConstVariables.contains(name)) module.Semantic.ConstVariables.insert(name);
                if (projectInterface.RestrictedBuffers.contains(name)) module.Semantic.RestrictedBuffers.insert(name);
            }
        }

        for (const auto& [name, info] : projectInterface.Imports)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.Imports.emplace(name, info);
        }
    }
}

// SemanticAnalyzer(1): percorre a AST de um modulo e valida apenas regras
// estruturais, sem precisar de tipos resolvidos nem de outras tabelas.
void ValidateStructureNode(Node& node, Diagnostics& diagnostics)
{
    switch (node.GetType())
    {
        case NodeType::Struct:
        {
            auto& structNode = static_cast<StructNode&>(node);
            std::unordered_set<std::string> fieldNames;

            for (const StructFieldDecl& field : structNode.Fields)
            {
                if (!fieldNames.insert(field.Name.Text).second)
                {
                    diagnostics.Add(
                        DiagnosticCode::E0217_DuplicateField,
                        DiagnosticLevel::Error,
                        field.Name.Location,
                        "Field '" + field.Name.Text + "' is already defined in struct '" +
                        structNode.Name.Text + "'."
                    );
                }
            }
            break;
        }

        case NodeType::Function:
        {
            auto& function = static_cast<FunctionNode&>(node);
            std::unordered_set<std::string> templateParams;

            for (const Token& parameter : function.TemplateParams)
            {
                if (!templateParams.insert(parameter.Text).second)
                {
                    diagnostics.Add(
                        DiagnosticCode::E0202_RedeclaredSymbol,
                        DiagnosticLevel::Error,
                        parameter.Location,
                        "Template parameter '" + parameter.Text +
                        "' is already defined in function '" + function.Name.Text + "'."
                    );
                }
            }
            break;
        }

        case NodeType::Block:
        {
            auto& block = static_cast<BlockNode&>(node);
            for (auto& statement : block.Statements)
            {
                if (statement) ValidateStructureNode(*statement, diagnostics);
            }
            return;
        }

        case NodeType::If:
        {
            auto& ifNode = static_cast<IfNode&>(node);
            if (ifNode.Condition) ValidateStructureNode(*ifNode.Condition, diagnostics);
            if (ifNode.Then) ValidateStructureNode(*ifNode.Then, diagnostics);
            if (ifNode.Else) ValidateStructureNode(*ifNode.Else, diagnostics);
            return;
        }

        case NodeType::While:
        {
            auto& whileNode = static_cast<WhileNode&>(node);
            if (whileNode.Condition) ValidateStructureNode(*whileNode.Condition, diagnostics);
            if (whileNode.Body) ValidateStructureNode(*whileNode.Body, diagnostics);
            return;
        }

        case NodeType::For:
        {
            auto& forNode = static_cast<ForNode&>(node);
            if (forNode.Init) ValidateStructureNode(*forNode.Init, diagnostics);
            if (forNode.Condition) ValidateStructureNode(*forNode.Condition, diagnostics);
            if (forNode.Step) ValidateStructureNode(*forNode.Step, diagnostics);
            if (forNode.Body) ValidateStructureNode(*forNode.Body, diagnostics);
            return;
        }

        default:
            break;
    }

    for (auto& child : node.Children)
    {
        if (child) ValidateStructureNode(*child, diagnostics);
    }
}

} // namespace

void SemanticAnalyzer::AnalyzeStructure(
    const std::vector<Module>& modules,
    Diagnostics& diagnostics
)
{
    for (const Module& module : modules)
    {
        if (module.Frontend.AST)
        {
            ValidateStructureNode(*module.Frontend.AST, diagnostics);
        }
    }
}

bool SemanticAnalyzer::Analyze(
    std::vector<Module>& modules,
    SemanticContext& projectInterface,
    Diagnostics& diagnostics,
    std::uint32_t pointerBits,
    bool requireEntryPoint
)
{
    ModuleDependencyGraph graph;
    ValidateModuleGraph(modules, graph, diagnostics);
    InitModuleSemantics(modules, graph, pointerBits);

    std::vector<std::unique_ptr<SemanticAnalyzer>> analyzers;
    analyzers.reserve(modules.size());

    // Estado de instanciacao partilhado por todos os modulos: uma chamada num
    // modulo pode obrigar o modulo dono do template a criar a instancia.
    TemplateAnalysisWorld templateWorld;

    for (Module& module : modules)
    {
        if (!module.Frontend.AST)
        {
            continue;
        }

        analyzers.push_back(std::make_unique<SemanticAnalyzer>(
            *module.Frontend.AST,
            module.Semantic,
            diagnostics,
            pointerBits,
            &module.Types));
        analyzers.back()->SetTemplateWorld(&templateWorld);
        templateWorld.Analyzers[module.Name] = analyzers.back().get();
    }

    for (auto& a : analyzers) a->RegisterTypeAliases();
    for (auto& a : analyzers) a->RegisterEnums();
    for (auto& a : analyzers) a->RegisterStructs();

    CollectTypesAndScopes(modules, projectInterface, diagnostics);
    DistributeTypesAndScopes(modules, projectInterface);
    ConfigureTypeVisibility(modules);

    for (auto& a : analyzers) a->RegisterDeclarations();
    ConfigureValueVisibility(modules);

    std::unordered_map<std::string, std::string> symbolOwner;
    for (const Module& module : modules)
        CollectModuleExports(module, projectInterface, symbolOwner, diagnostics);
    DistributeExportsToModules(modules, projectInterface);

    for (auto& a : analyzers) a->AnalyzeBodies();

    // Instancias cujo corpo ficou pendente (para nao reentrar na analise de um
    // corpo em curso) sao consumidas por rondas. Uma instancia pode chamar
    // outra funcao generica, que entra na fila seguinte.
    std::size_t rounds = 0;
    while (!templateWorld.Pending.empty())
    {
        if (++rounds > 4096)
        {
            diagnostics.Add(
                DiagnosticLevel::Error,
                {},
                "Template instantiation limit reached; check for recursive generic specialization."
            );
            break;
        }

        std::vector<TemplateInstantiationJob> pending =
            std::move(templateWorld.Pending);
        templateWorld.Pending.clear();

        for (TemplateInstantiationJob& job : pending)
        {
            if (job.Owner && job.Function)
            {
                job.Owner->AnalyzeTemplateInstance(*job.Function, job.Substitutions);
            }
        }
    }

    for (const Module& module : modules) ValidateModuleCalls(module.Semantic, diagnostics);
    if (requireEntryPoint)
    {
        ValidateProjectSemantic(projectInterface, diagnostics);
    }

    return !diagnostics.HasErrors();
}

}
