#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace Emux::Exir
{

// Tipos da Exir V3.1. A representacao e propria do IR e nao depende do
// frontend: nao existem tipos nominais, blocos (bN/BN) nem arrays tipados.
// Regioes de memoria sao enderecos (ponteiros) e os tamanhos vivem nos
// operandos/instrucoes (memcpy/memset/gep) e nos slots/globais.
enum class TypeKind : std::uint8_t
{
    Invalid,
    Void,
    Unsigned,
    Signed,
    Float,
    // Ponto fixo q<bits>.<scale>: inteiro escalado por 2^scale.
    Fixed,
    Pointer
};

struct Type
{
    TypeKind Kind = TypeKind::Invalid;
    std::uint32_t Bits = 0;
    // Bits fracionarios de um tipo de ponto fixo (0 nos restantes).
    std::uint32_t Scale = 0;
    // Pointee de um ponteiro (nullptr quando nao e ponteiro).
    std::shared_ptr<Type> SubType = nullptr;

    Type() = default;

    Type(TypeKind kind, std::uint32_t bits = 0)
        : Kind(kind), Bits(bits)
    {
    }

    Type(TypeKind kind, std::uint32_t bits, const Type& subType)
        : Kind(kind), Bits(bits), SubType(std::make_shared<Type>(subType))
    {
    }

    static Type MakeInvalid()
    {
        return Type(TypeKind::Invalid, 0);
    }

    static Type MakeVoid()
    {
        return Type(TypeKind::Void, 0);
    }

    static Type MakeUnsigned(std::uint32_t bits)
    {
        return Type(TypeKind::Unsigned, bits);
    }

    static Type MakeSigned(std::uint32_t bits)
    {
        return Type(TypeKind::Signed, bits);
    }

    static Type MakeFloat(std::uint32_t bits = 32)
    {
        return Type(TypeKind::Float, bits);
    }

    static Type MakeFixed(std::uint32_t bits, std::uint32_t scale)
    {
        Type type(TypeKind::Fixed, bits);
        type.Scale = scale;
        return type;
    }

    static Type MakePointer(const Type& pointee, std::uint32_t ptrBits = 64)
    {
        return Type(TypeKind::Pointer, ptrBits, pointee);
    }

    bool IsValid() const { return Kind != TypeKind::Invalid; }
    bool IsVoid() const { return Kind == TypeKind::Void; }
    bool IsUnsigned() const { return Kind == TypeKind::Unsigned; }
    bool IsSigned() const { return Kind == TypeKind::Signed; }
    bool IsInteger() const
    {
        return Kind == TypeKind::Signed || Kind == TypeKind::Unsigned;
    }
    bool IsFloat() const { return Kind == TypeKind::Float; }
    bool IsFixed() const { return Kind == TypeKind::Fixed; }
    bool IsPointer() const { return Kind == TypeKind::Pointer; }
    bool IsNumeric() const { return IsInteger() || IsFloat() || IsFixed(); }

    std::uint32_t GetByteSize() const
    {
        return (Bits + 7) / 8;
    }

    // A Exir nao tem tipos nominais: a representacao e sempre o proprio tipo.
    // Mantem-se a consulta para os geradores partilharem o mesmo codigo.
    Type Representation() const { return *this; }

    std::shared_ptr<Type> Pointee() const
    {
        return Kind == TypeKind::Pointer ? SubType : nullptr;
    }

    // --- Formato de um float fN -------------------------------------------
    static std::uint32_t CeilLog2(std::uint32_t value)
    {
        std::uint32_t result = 0;
        std::uint32_t power = 1;

        while (power < value)
        {
            power <<= 1;
            ++result;
        }

        return result;
    }

    std::uint32_t FloatExponentBits() const
    {
        if (Bits <= 16) return 5;
        if (Bits <= 32) return 8;

        const std::uint32_t exponent = 4 * CeilLog2(Bits) - 13;
        return std::min<std::uint32_t>(exponent, 32);
    }

    std::uint32_t FloatMantissaBits() const
    {
        const std::uint32_t exponent = FloatExponentBits();
        return Bits > exponent + 1 ? Bits - exponent - 1 : 0;
    }

    std::uint32_t FloatSignificandBits() const
    {
        const std::uint32_t exponent = FloatExponentBits();
        return Bits > exponent ? Bits - exponent : 0;
    }

    std::uint32_t FloatBias() const
    {
        const std::uint32_t exponent = FloatExponentBits();
        return (std::uint32_t(1) << (exponent - 1)) - 1;
    }

    std::string ToString() const
    {
        switch (Kind)
        {
            case TypeKind::Void:
                return "void";
            case TypeKind::Unsigned:
                return "u" + std::to_string(Bits);
            case TypeKind::Signed:
                return "i" + std::to_string(Bits);
            case TypeKind::Float:
                return "f" + std::to_string(Bits);
            case TypeKind::Fixed:
                return "q" + std::to_string(Bits) + "." + std::to_string(Scale);
            case TypeKind::Pointer:
                return (SubType && SubType->IsValid() ? SubType->ToString() : std::string("void")) + "*";
            default:
                return "invalid";
        }
    }

    std::string DisplayName() const { return ToString(); }

    bool operator==(const Type& other) const
    {
        if (Kind != other.Kind || Bits != other.Bits || Scale != other.Scale)
        {
            return false;
        }

        if (Kind == TypeKind::Pointer)
        {
            if (SubType && other.SubType) return *SubType == *other.SubType;
            return SubType == other.SubType;
        }

        return true;
    }

    bool operator!=(const Type& other) const
    {
        return !(*this == other);
    }
};

// Um slot de pilha pode ser uma regiao de bytes (struct/array do frontend):
// esse tamanho nao cabe no tipo escalar do IR, por isso vive no proprio slot.
inline std::uint32_t RegionBytes(std::uint32_t declaredBytes, const Type& type)
{
    if (declaredBytes != 0)
    {
        return declaredBytes;
    }

    return type.IsValid() ? type.GetByteSize() : 0;
}

} // namespace Emux::Exir
