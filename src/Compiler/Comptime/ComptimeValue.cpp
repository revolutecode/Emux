#include <Emux/Compiler/Comptime/ComptimeValue.hpp>

#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/CastNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Utilities/BigInt.hpp>
#include <Emux/Utilities/NumericLiteral.hpp>

#include <optional>

namespace Emux
{

std::optional<BigInt> ApplyBinaryConstImpl(
    BinaryOperation operation,
    const BigInt& leftValue,
    const BigInt& rightValue,
    const Type& type
);

std::optional<BigInt> ApplyUnaryConstImpl(
    UnaryOperation operation,
    const BigInt& value,
    const Type& type
);

// Constrói a partir de um nó literal da AST.
ComptimeValue ComptimeValue::FromLiteral(const Node& node)
{
    if (node.GetType() != NodeType::Literal)
    {
        return ComptimeValue();
    }

    const auto& literal = static_cast<const LiteralNode&>(node);

    if (literal.Value.Type != TokenType::Number)
    {
        return ComptimeValue();
    }

    const bool isHex =
        literal.Value.Text.size() > 2 &&
        literal.Value.Text[0] == '0' &&
        (literal.Value.Text[1] == 'x' || literal.Value.Text[1] == 'X');

    auto big = BigInt::Parse(literal.Value.Text, isHex ? 16 : 10);
    if (!big.has_value())
    {
        return ComptimeValue();
    }

    return ComptimeValue(*big);
}

// Cabe na representacao do tipo alvo?
bool ComptimeValue::fits(const Type& target) const
{
    return FitsLiteral(target, value);
}

// Cabe num ponto fixo q<bits>.<scale>?
bool ComptimeValue::fitsFixed(const Type& target) const
{
    return FitsFixedLiteral(target, value);
}

// Cabe num float fN sem arredondamento?
bool ComptimeValue::fitsFloat(const Type& target) const
{
    return FitsFloatLiteral(target, value);
}

// Menor tipo inteiro que representa o valor exatamente.
Type ComptimeValue::minimalType() const
{
    return MinimalTypeForValue(value);
}

// Aplica a semantica de largura fixa: resultado modulo 2^bits.
ComptimeValue ComptimeValue::wrapped(const Type& target) const
{
    return ComptimeValue(WrapValue(value, target), target);
}

// Aritmetica binaria com outro ComptimeValue (mesmo tipo alvo).
std::optional<ComptimeValue> ComptimeValue::apply(
    BinaryOperation op,
    const ComptimeValue& other
) const
{
    auto result = ApplyBinaryConstImpl(op, value, other.value, type);
    if (!result.has_value())
    {
        return std::nullopt;
    }
    return ComptimeValue(*result, type);
}

// Operacao unaria.
std::optional<ComptimeValue> ComptimeValue::unary(UnaryOperation op) const
{
    auto result = ApplyUnaryConstImpl(op, value, type);
    if (!result.has_value())
    {
        return std::nullopt;
    }
    return ComptimeValue(*result, type);
}

// Dobra uma subarvore constante (literal, binario ou unario).
std::optional<ComptimeValue> ComptimeValue::Fold(const Node& node)
{
    auto value = EvaluateConstExpr(node);
    if (!value.has_value())
    {
        return std::nullopt;
    }

    Type type;
    if (node.GetType() == NodeType::Binary)
    {
        type = static_cast<const BinaryNode&>(node).EvaluatedType;
    }
    else if (node.GetType() == NodeType::Unary)
    {
        type = static_cast<const UnaryNode&>(node).EvaluatedType;
    }

    return ComptimeValue(*value, type);
}

// Inteiro constante zero: o unico valor que converte implicitamente para ponteiro.
bool ComptimeValue::IsNullPointer(const Node& node)
{
    return IsNullPointerConstant(node);
}

// --- Wrappers finos ---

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

    if (literal.Value.Type == TokenType::Char)
    {
        return BigInt(static_cast<std::int64_t>(static_cast<unsigned char>(literal.Value.Text[0])));
    }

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

bool RequiresX64Runtime(const Type& type)
{
    const Type repr = type.Representation();

    if (repr.IsFloat())
    {
        // IEEE-754 f32/f64 tem caminho nativo SSE2 em x86 e x86_64.
        if (repr.Bits == 32 || repr.Bits == 64)
        {
            return false;
        }
        return true;
    }

    if (IsWideInteger(repr) || repr.IsFixed())
    {
        return true;
    }

    if (repr.IsPointer() && repr.SubType)
    {
        return RequiresX64Runtime(*repr.SubType);
    }

    return false;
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

bool FitsFixedLiteral(const Type& type, const BigInt& value)
{
    if (value.IsZero()) return true;
    if (type.Scale >= type.Bits) return false;
    return value.FitsBits(type.Bits - type.Scale, true);
}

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

bool IsSignednessMismatch(const Type& to, const Type& from)
{
    return to.IsInteger() && from.IsInteger() &&
           to.Bits == from.Bits && to.IsSigned() != from.IsSigned();
}

BigInt WrapValue(const BigInt& value, const Type& type)
{
    if (!type.IsValid() || !type.IsInteger() ||
        type.Bits == 0)
    {
        return value;
    }

    return value.WrappedTo(type.Bits, type.IsSigned());
}

std::optional<BigInt> ApplyBinaryConstImpl(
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

std::optional<BigInt> ApplyUnaryConstImpl(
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

// Wrappers publicos (mantidos para compatibilidade com chamadas existentes).
std::optional<BigInt> ApplyBinaryConst(
    BinaryOperation operation,
    const BigInt& leftValue,
    const BigInt& rightValue,
    const Type& type
)
{
    return ApplyBinaryConstImpl(operation, leftValue, rightValue, type);
}

std::optional<BigInt> ApplyUnaryConst(
    UnaryOperation operation,
    const BigInt& value,
    const Type& type
)
{
    return ApplyUnaryConstImpl(operation, value, type);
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

        // O tipo da operacao vem dos operandos, nao do resultado: o resultado
        // de uma constante larga pode ter sido refinado para o tipo minimo do
        // valor, e reavaliar na largura minima mudaria a conta (ex.:
        // '10^30 % 7' avaliado em u8 da 0 em vez de 1).
        Type operationType = binary.EvaluatedType;
        const Type& leftType = binary.Children[0]->EvaluatedType;
        const Type& rightType = binary.Children[1]->EvaluatedType;
        if (leftType.IsValid() && rightType.IsValid())
        {
            const Type common = leftType.GetCommonType(rightType);
            if (common.IsValid())
            {
                operationType = common;
            }
        }

        return ApplyBinaryConst(
            binary.Operation,
            *left,
            *right,
            operationType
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

    if (node.GetType() == NodeType::Cast)
    {
        // static_cast para inteiro e transparente no valor: converte-se
        // truncando/estendendo a representacao alvo, como em runtime.
        const auto& cast = static_cast<const CastNode&>(node);

        if (cast.Kind != CastKind::Static || cast.Children.empty() ||
            !cast.Children[0])
        {
            return std::nullopt;
        }

        const Type repr = cast.EvaluatedType.Representation();
        if (!cast.EvaluatedType.IsInteger())
        {
            return std::nullopt;
        }

        const auto value = EvaluateConstExpr(*cast.Children[0]);
        if (!value)
        {
            return std::nullopt;
        }

        return value->WrappedTo(repr.Bits, repr.IsSigned());
    }

    return std::nullopt;
}

bool IsNullPointerConstant(const Node& node)
{
    const auto value = EvaluateConstExpr(node);
    return value.has_value() && value->IsZero();
}

void RefineConstantType(Node& node)
{
    if (!node.EvaluatedType.IsInteger() || node.EvaluatedType.Bits <= 64)
    {
        return;
    }

    const auto value = EvaluateConstExpr(node);
    if (!value.has_value())
    {
        return;
    }

    const Type minimal = MinimalTypeForValue(*value);
    if (minimal.Bits < node.EvaluatedType.Bits)
    {
        node.EvaluatedType = minimal;
    }
}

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
    RefineConstantType(node);
}

} // namespace Emux
