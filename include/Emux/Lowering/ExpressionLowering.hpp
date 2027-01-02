#pragma once

#include "Emux/Lowering/LoweringContext.hpp"
#include "Emux/Compiler/AST/BinaryNode.hpp"
#include "Emux/Compiler/AST/Node.hpp"
#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Exir/Exir.hpp"

#include <cstdint>

namespace Emux
{

class ConcurrencyNode;

namespace ExpressionLowering
{

// Resultado da avaliacao de uma expressao: um Exir::Value nativo em memoria.
struct ExprResult
{
    Exir::Value Val;
    bool IsLValue = false;
};

// Uma struct por valor e um tipo nominal cuja representacao e um bloco. Na ABI
// interna os seus bytes crus viajam num registo inteiro da palavra nativa
// (carrier); o acesso a campo continua sobre a regiao em memoria. So structs
// com tamanho <= palavra nativa sao passadas/retornadas por valor.
inline bool IsStructValue(const Type& type)
{
    return type.IsNominal() && type.IsBuffer();
}

// Array tipado (anonimo ou escondido num using). Ao contrario dos buffers crus,
// um array pode ser passado/retornado por valor sem decair.
inline bool IsArrayValue(const Type& type)
{
    return type.Representation().IsArray();
}

// Agregado por valor: struct, array ou buffer. Os buffers sao donos da
// memoria e viajam por copia (ponteiro oculto), nunca por referencia.
inline bool IsAggregateValue(const Type& type)
{
    return IsStructValue(type) || IsArrayValue(type) || type.IsBuffer();
}

// Agregados por valor seguem a regra C (Win64): structs cujo tamanho seja
// potencia de dois ate a palavra nativa (1, 2, 4 ou 8 bytes em x64; 1, 2 ou 4
// em x86) viajam no carrier inteiro; structs de tamanho nao-potencia-de-dois
// (3, 5, 6, 7 bytes) ou maiores que a palavra, bem como arrays e buffers crus,
// viajam por ponteiro oculto (byval nos parametros, sret no retorno como 1o
// parametro oculto).
inline bool IsRegisterSizedAggregate(std::uint32_t bytes, std::uint32_t pointerBits)
{
    const std::uint32_t maxBytes = pointerBits / 8;
    if (bytes == 0 || bytes > maxBytes)
    {
        return false;
    }
    return (bytes & (bytes - 1)) == 0;
}

inline bool AggregateUsesPointer(const Type& type, std::uint32_t pointerBits)
{
    if (!IsAggregateValue(type))
    {
        return false;
    }

    if (type.IsBuffer())
    {
        return true;
    }

    if (IsArrayValue(type))
    {
        return true;
    }

    return !IsRegisterSizedAggregate(type.GetByteSize(), pointerBits);
}

inline Type StructCarrier(std::uint32_t pointerBits)
{
    return Type::MakeUnsigned(pointerBits);
}

// Escalar numerico (inteiro, float ou ponto fixo) cujo tamanho excede a
// palavra nativa. Tambem viaja por ponteiro: copia para o callee nos
// parametros (byval) e ponteiro do chamador no retorno (sret).
inline bool ScalarUsesPointer(const Type& type, std::uint32_t pointerBits)
{
    if (IsAggregateValue(type))
    {
        return false;
    }

    const Type repr = type.Representation();
    if (!repr.IsValid() || repr.IsPointer() || repr.IsVoid())
    {
        return false;
    }

    // Escalares ate 64 bits (i64, u64, f64, q64.s) viajam por valor mesmo em
    // x86 (2 slots de 32 bits em cdecl/stdcall), alinhando com a ABI C e com
    // NonNativeLowering (que passa spec/packed como ConstU64).
    const std::uint32_t maxScalarBytes = std::max<std::uint32_t>(pointerBits / 8, 8);
    return repr.GetByteSize() > maxScalarBytes;
}

// Decisao unica da ABI interna: agregados grandes e escalares largos partilham
// o mesmo caminho por ponteiro (byval nos parametros, sret no retorno).
inline bool AbiUsesPointer(const Type& type, std::uint32_t pointerBits)
{
    return AggregateUsesPointer(type, pointerBits) ||
        ScalarUsesPointer(type, pointerBits);
}

// Materializa o endereco de um slot local como ponteiro para o tipo do
// frontend. Regioes (struct/array) chegam ao IR como u8*, por isso o 'addr'
// aponta para o primeiro byte da regiao.
ExprResult AddressOfLocal(LoweringContext& ctx, std::uint32_t slotId, const Type& type);

// Copia 'bytes' de 'src' para 'dst' (ambos ponteiros ja materializados).
void EmitRegionCopy(
    LoweringContext& ctx,
    const Exir::Value& dst,
    const Exir::Value& src,
    std::uint32_t bytes);

// Endereco do armazenamento de um valor ja materializado. Usado para passar
// escalares largos por ponteiro (byval/sret): o valor fica num slot e o
// ponteiro e o endereco desse slot, nunca uma releitura dos primeiros bytes.
ExprResult AddressOfValue(const ExprResult& value, LoweringContext& ctx);

// Converte um valor para o tipo pedido, emitindo instrucoes de cast explicitas (zext, sext, trunc, etc.).
ExprResult Coerce(const ExprResult& value, const Type& target, LoweringContext& ctx);

// Constante canonica de um tipo numerico: imediato ate 64 bits, regiao de
// dados na .rdata acima disso (o imediato de um Value nao guarda mais).
ExprResult MakeNumericConstant(const BigInt& value, const Type& type, LoweringContext& ctx);

// Idem para um literal decimal, onde o valor e a fracao num/den e a
// arredondamento para o padrao de bits de float/fixed acontece aqui.
ExprResult MakeNumericConstant(
    const BigInt& numerator,
    const BigInt& denominator,
    const Type& type,
    LoweringContext& ctx
);

// Emite uma instrucao binaria tipada no bloco corrente e devolve o temporario gerado.
ExprResult EmitBinaryInst(
    Exir::OpCode op,
    const ExprResult& left,
    const ExprResult& right,
    const Type& resultTy,
    LoweringContext& ctx
);

// Mapeia BinaryOperation do AST para OpCode canonico da Exir.
Exir::OpCode MapBinaryOp(BinaryOperation operation, const Type& type);

// Emite 'gep': endereco base + index * elementSize. O indice conta elementos
// (nao bytes); para deslocamentos em bytes use elementSize = 1. O resultado e
// um ponteiro e 'subtract' recua o indice em complemento para dois.
ExprResult EmitGep(
    const ExprResult& base,
    const ExprResult& index,
    std::uint32_t elementSize,
    const Type& resultType,
    LoweringContext& ctx,
    bool subtract = false
);

// Bytes de um elemento do tipo apontado; 1 para ponteiros opacos/blocos.
std::uint32_t PointerElementSize(const Type& pointerType);
std::uint32_t PointerElementSize(const Exir::Type& pointerType);

// Avalia um no da AST e devolve o Exir::Value correspondente.
ExprResult GetValue(Node& node, LoweringContext& ctx);

// Baixa 'thread f(args)': aloca o estado do future, guarda os argumentos,
// gera o thunk da thread e chama __emux_thread_create. Devolve o handle do
// future como temporario.
ExprResult LowerThreadSpawn(const ConcurrencyNode& node, LoweringContext& ctx);

// Obtem o endereco de base de uma variavel (Addr sem Load).
// Para variaveis locais/globais devolve o ponteiro bruto; para buffer
// types isto e o endereco do buffer directamente (sem dereferencia).
ExprResult GetAddress(Node& node, LoweringContext& ctx);

// Le os bytes crus de uma regiao struct (endereco u8*) como um inteiro sem
// sinal da largura exata da struct (<= palavra nativa), para passar/retornar a
// struct por valor na ABI interna. O gerador zero-estende o load ao registo.
ExprResult LoadStructCarrier(const Exir::Value& addr, const Type& structType, LoweringContext& ctx);

} // namespace ExpressionLowering

} // namespace Emux
