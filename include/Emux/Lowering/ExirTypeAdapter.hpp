#pragma once

#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Exir/ExirType.hpp"

#include <cstdint>

namespace Emux::LoweringDetail
{

// Fronteira frontend -> Exir. A Exir V3.1 nao conhece tipos nominais, arrays
// nem blocos: uma struct/array/buffer do frontend e uma regiao de memoria e
// chega ao IR como u8 (o tamanho real vive no slot/global/instrucao). Usings
// numericos mantem a representacao estrutural do subtipo.
inline Exir::Type ToExirType(const Type& type)
{
    switch (type.Kind)
    {
        case TypeKind::Invalid:
            return Exir::Type::MakeInvalid();
        case TypeKind::Void:
            return Exir::Type::MakeVoid();
        case TypeKind::Unsigned:
            return Exir::Type::MakeUnsigned(type.Bits);
        case TypeKind::Signed:
            return Exir::Type::MakeSigned(type.Bits);
        case TypeKind::Float:
            return Exir::Type::MakeFloat(type.Bits);
        case TypeKind::Fixed:
            return Exir::Type::MakeFixed(type.Bits, type.Scale);
        case TypeKind::Pointer:
        {
            const Exir::Type pointee =
                type.SubType && type.SubType->IsValid()
                    ? ToExirType(*type.SubType)
                    : Exir::Type::MakeVoid();
            return Exir::Type::MakePointer(pointee, type.Bits ? type.Bits : 64);
        }
        case TypeKind::FunctionPointer:
            return Exir::Type::MakePointer(
                Exir::Type::MakeVoid(),
                type.Bits ? type.Bits : 64);
        case TypeKind::Array:
        case TypeKind::Buffer:
            return Exir::Type::MakeUnsigned(8);
        case TypeKind::Nominal:
            return type.SubType && type.SubType->IsValid()
                ? ToExirType(*type.SubType)
                : Exir::Type::MakeInvalid();
        case TypeKind::Deferred:
            return Exir::Type::MakeInvalid();
        case TypeKind::Atomic:
            // atomic<T> representa-se no IR como o tipo subjacente T: a
            // atomicidade e uma propriedade de acesso, nao de armazenamento.
            return type.SubType && type.SubType->IsValid()
                ? ToExirType(*type.SubType)
                : Exir::Type::MakeInvalid();
        case TypeKind::Future:
            // future<T> representa-se no IR como ponteiro (handle) para estado.
            return type.SubType && type.SubType->IsValid()
                ? Exir::Type::MakePointer(ToExirType(*type.SubType), type.Bits ? type.Bits : 64)
                : Exir::Type::MakePointer(Exir::Type::MakeVoid(), type.Bits ? type.Bits : 64);
    }

    return Exir::Type::MakeInvalid();
}

// Um ponteiro do IR para um tipo do frontend. Regioes (struct/array/buffer)
// decaem naturalmente para u8*.
inline Exir::Type ToExirPointer(const Type& pointee, std::uint32_t ptrBits)
{
    return Exir::Type::MakePointer(ToExirType(pointee), ptrBits);
}

// Inverso estrutural, usado quando o lowering precisa de voltar a raciocinar
// com as regras do frontend sobre um tipo que ja vive no IR (por exemplo, para
// escolher a largura comum de dois operandos). Regioes ja chegam como u8.
inline Type FromExirType(const Exir::Type& type)
{
    switch (type.Kind)
    {
        case Exir::TypeKind::Invalid:
            return Type::MakeInvalid();
        case Exir::TypeKind::Void:
            return Type::MakeVoid();
        case Exir::TypeKind::Unsigned:
            return Type::MakeUnsigned(type.Bits);
        case Exir::TypeKind::Signed:
            return Type::MakeSigned(type.Bits);
        case Exir::TypeKind::Float:
            return Type::MakeFloat(type.Bits);
        case Exir::TypeKind::Fixed:
            return Type::MakeFixed(type.Bits, type.Scale);
        case Exir::TypeKind::Pointer:
        {
            const Type pointee = type.SubType && type.SubType->IsValid()
                ? FromExirType(*type.SubType)
                : Type::MakeVoid();
            return Type::MakePointer(pointee, type.Bits ? type.Bits : 64);
        }
    }

    // Note: Exir TypeKind does not have Future (future<T> is represented as pointer in IR)
    // The frontend TypeKind::Future is mapped to pointer in ToExirType.
    return Type::MakeInvalid();
}

} // namespace Emux::LoweringDetail
