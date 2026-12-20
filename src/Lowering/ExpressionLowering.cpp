#include "Emux/Lowering/ExpressionLowering.hpp"
#include "Emux/Compiler/AST/BinaryNode.hpp"
#include "Emux/Compiler/AST/CastNode.hpp"
#include "Emux/Compiler/AST/FunctionCallNode.hpp"
#include "Emux/Compiler/AST/IndexNode.hpp"
#include "Emux/Compiler/AST/LiteralNode.hpp"
#include "Emux/Compiler/AST/MemberAccessNode.hpp"
#include "Emux/Compiler/AST/NodeType.hpp"
#include "Emux/Compiler/AST/TernaryNode.hpp"
#include "Emux/Compiler/AST/UnaryNode.hpp"
#include "Emux/Compiler/AST/VariableCallNode.hpp"
#include "Emux/Compiler/Comptime/ComptimeValue.hpp"
#include "Emux/Utilities/BigInt.hpp"
#include "Emux/Utilities/NumericLiteral.hpp"

#include <stdexcept>

namespace Emux
{

namespace ExpressionLowering
{

using LoweringDetail::FromExirType;
using LoweringDetail::ToExirPointer;
using LoweringDetail::ToExirType;

namespace
{

// Ponto fixo partilha o comportamento inteiro com sinal; float e um padrao de
// bits que nao se estende.
bool IsSignedLike(const Type& type)
{
    const Type repr = type.Representation();
    return repr.IsSigned() || repr.IsFixed();
}

// Os slots de temporarios tem sempre largura de registo. Um tipo cuja
// precisao nao e 8, 16, 32 ou 64 bits (u24, i5, q12) pode deixar lixo acima
// de Bits depois de uma conta, e as leituras seguintes assumiriam que nao.
// O 'trunc' explicito devolve o valor a representacao canonica do tipo.
bool NeedsWidthMask(const Type& type)
{    const Type repr = type.Representation();

    if (repr.IsFloat() || repr.IsBuffer() || !repr.IsNumeric())
    {
        return false;
    }

    // O booleano ja so tem 0 e 1; uma mascara seria ruido no IR.
    if (repr.Bits <= 1)
    {
        return false;
    }

    if (repr.Bits > 64)
    {
        return (repr.Bits % 8) != 0;
    }

    return repr.Bits != 8 && repr.Bits != 16 && repr.Bits != 32 && repr.Bits != 64;
}

ExprResult Normalize(const ExprResult& value, const Type& type, LoweringContext& ctx)
{
    if (value.Val.Kind == Exir::ValueKind::Constant || !NeedsWidthMask(type))
    {
        return value;
    }

    const std::uint32_t dstId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Trunc;
    inst.ResultTy = ToExirType(type);
    inst.DstId = dstId;
    inst.Operands[0] = value.Val;
    ctx.Emit(std::move(inst));

    return ExprResult{ Exir::Value::MakeTemp(dstId, ToExirType(type)), false };
}

// O imediato de um Value tem 64 bits: um tipo cuja representacao ocupa mais
// que isso nao se pode escrever como imediato no proprio operando.
bool NeedsWideStorage(const Type& type)
{
    const Type repr = type.Representation();
    return repr.IsNumeric() && !repr.IsBuffer() && repr.GetByteSize() > 8;
}

// Classe numerica de um tipo, para decidir entre conversao e reinterpretacao.
enum class NumericClass
{
    Other,
    Integer,
    Float,
    Fixed
};

NumericClass GetNumericClass(const Type& type)
{
    const Type repr = type.Representation();

    if (repr.IsFloat()) return NumericClass::Float;
    if (repr.IsFixed()) return NumericClass::Fixed;
    if (repr.IsInteger()) return NumericClass::Integer;

    return NumericClass::Other;
}

// Uma chamada so precisa de conversao quando o padrao de bits muda de
// significado: classe numerica diferente, ou largura/escala de float/fixed.
// Inteiro para inteiro e ponteiro continuam a ser o mesmo padrao, pelo que o
// alargamento/estreitamento continua implicito na ABI.
bool NeedsArgumentConversion(const Type& from, const Type& to)
{
    if (!from.IsValid() || !to.IsValid())
    {
        return false;
    }

    const Type source = from.Representation();
    const Type target = to.Representation();

    if (source.IsFloat() != target.IsFloat() ||
        source.IsFixed() != target.IsFixed())
    {
        return true;
    }

    if (source.IsFloat())
    {
        return source.Bits != target.Bits ||
            source.FloatExponentBits() != target.FloatExponentBits();
    }

    if (source.IsFixed())
    {
        return source.Bits != target.Bits || source.Scale != target.Scale;
    }

    return false;
}

// Leitura do padrao de bits de um imediato ja canonico no tipo de origem.
BigInt NumericValueOf(std::uint64_t imm, const Type& type)
{
    return IsSignedLike(type)
        ? BigInt(static_cast<std::int64_t>(imm))
        : BigInt::FromUInt64(imm);
}

} // namespace

// Valor constante canonico de um tipo numerico. Abaixo de 64 bits e um
// imediato; acima, a representacao em bytes vive na .rdata e chega ao codigo
// por addr+load, porque nenhum operando guarda 128 bits.
static ExprResult MaterializeConstant(const BigInt& stored, const Type& type, LoweringContext& ctx)
{
    const Type repr = type.Representation();
    const bool signedLike = IsSignedLike(repr);
    const std::uint32_t bits = repr.Bits ? repr.Bits : 64;
    const BigInt wrapped = stored.WrappedTo(bits, signedLike);

    if (!NeedsWideStorage(repr))
    {
        // O padrao de bits do slot e de 64 bits: um negativo fica em
        // complemento de dois, nao na magnitude.
        const std::vector<std::uint8_t> pattern = wrapped.ToLittleEndianBytes(8);

        std::uint64_t imm = 0;
        for (std::size_t i = 0; i < pattern.size(); ++i)
        {
            imm |= std::uint64_t(pattern[i]) << (8 * i);
        }

        return ExprResult{ Exir::Value::MakeConstant(imm, ToExirType(type)), false };
    }

    const std::vector<std::uint8_t> bytes =
        wrapped.ToLittleEndianBytes(repr.GetByteSize());

    const std::uint32_t globalId = ctx.InternWideConstant(bytes, type);
    const std::uint32_t addrId = ctx.NewTempId();

    Exir::Instruction addr;
    addr.Op = Exir::OpCode::Addr;
    addr.ResultTy = ToExirPointer(type, ctx.pointerBits);
    addr.DstId = addrId;
    addr.Operands[0] = Exir::Value::MakeGlobal(globalId, ToExirType(type));
    ctx.Emit(std::move(addr));

    const std::uint32_t valId = ctx.NewTempId();
    Exir::Instruction load;
    load.Op = Exir::OpCode::Load;
    load.ResultTy = ToExirType(type);
    load.DstId = valId;
    load.Operands[0] = Exir::Value::MakeTemp(addrId, addr.ResultTy);
    ctx.Emit(std::move(load));

    return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(type)), false };
}

ExprResult MakeNumericConstant(const BigInt& value, const Type& type, LoweringContext& ctx)
{
    const Type repr = type.Representation();

    // Um inteiro ja e o seu padrao de bits; float e fixed vivem noutro
    // codigo e o slot tem de guardar os bits, nao o numero.
    if (repr.IsFloat())
    {
        return MaterializeConstant(NumericLiteral::FloatStorageBits(value, type), type, ctx);
    }

    if (repr.IsFixed())
    {
        return MaterializeConstant(NumericLiteral::FixedStorageValue(value, type), type, ctx);
    }

    return MaterializeConstant(value, type, ctx);
}

ExprResult MakeNumericConstant(
    const BigInt& numerator,
    const BigInt& denominator,
    const Type& type,
    LoweringContext& ctx
)
{
    const Type repr = type.Representation();

    if (repr.IsFloat())
    {
        return MaterializeConstant(
            NumericLiteral::FloatStorageBits(numerator, denominator, type), type, ctx);
    }

    if (repr.IsFixed())
    {
        return MaterializeConstant(
            NumericLiteral::FixedStorageValue(numerator, denominator, type), type, ctx);
    }

    const auto divided = numerator.DivMod(denominator);
    return MaterializeConstant(divided ? divided->first : BigInt(0), type, ctx);
}

ExprResult EmitBinaryInst(Exir::OpCode op, const ExprResult& left, const ExprResult& right, const Type& resultTy, LoweringContext& ctx)
{
    const std::uint32_t dstId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = op;
    inst.ResultTy = ToExirType(resultTy);
    inst.DstId = dstId;
    inst.Operands[0] = left.Val;
    inst.Operands[1] = right.Val;
    ctx.Emit(std::move(inst));

    return Normalize(
        ExprResult{ Exir::Value::MakeTemp(dstId, ToExirType(resultTy)), false }, resultTy, ctx);
}

namespace
{

ExprResult EmitUnaryInst(Exir::OpCode op, const ExprResult& operand, const Type& resultTy, LoweringContext& ctx)
{
    const std::uint32_t dstId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = op;
    inst.ResultTy = ToExirType(resultTy);
    inst.DstId = dstId;
    inst.Operands[0] = operand.Val;
    ctx.Emit(std::move(inst));

    return Normalize(
        ExprResult{ Exir::Value::MakeTemp(dstId, ToExirType(resultTy)), false }, resultTy, ctx);
}

// O decaimento de um bloco e um unico 'addr' tipado como u8*, quer a regiao
// viva num slot da frame quer numa seccao de dados estatica.
Exir::Value DecayBuffer(const VariableCallNode& varCall, LoweringContext& ctx)
{
    const Type ptrTy = Type::MakePointer(Type::MakeUnsigned(8), ctx.pointerBits);
    const std::string name = varCall.Name.Text;

    Exir::Value target;
    if (auto slotOpt = ctx.FindLocalSlot(name); slotOpt.has_value())
    {
        target = Exir::Value::MakeLocal(*slotOpt, ToExirType(varCall.EvaluatedType));
    }
    else
    {
        target = ctx.MakeGlobalValue(
            ctx.FindOrImportGlobal(name).value_or(0), varCall.EvaluatedType);
    }

    const std::uint32_t addrId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Addr;
    inst.ResultTy = ToExirType(ptrTy);
    inst.DstId = addrId;
    inst.Operands[0] = target;
    ctx.Emit(std::move(inst));

    return Exir::Value::MakeTemp(addrId, ToExirType(ptrTy));
}

} // namespace

ExprResult AddressOfLocal(
    LoweringContext& ctx,
    std::uint32_t slotId,
    const Type& type
)
{
    const Type ptrTy = Type::MakePointer(type, ctx.pointerBits);

    const std::uint32_t addrId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Addr;
    inst.ResultTy = ToExirPointer(type, ctx.pointerBits);
    inst.DstId = addrId;
    inst.Operands[0] = Exir::Value::MakeLocal(slotId, ToExirType(type));
    ctx.Emit(std::move(inst));

    return ExprResult{ Exir::Value::MakeTemp(addrId, ToExirType(ptrTy)), false };
}

void EmitRegionCopy(
    LoweringContext& ctx,
    const Exir::Value& dst,
    const Exir::Value& src,
    std::uint32_t bytes
)
{
    if (bytes == 0)
    {
        return;
    }

    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Memcpy;
    inst.Operands[0] = dst;
    inst.Operands[1] = src;
    inst.Operands[2] = Exir::Value::MakeConstant(
        bytes, Exir::Type::MakeUnsigned(ctx.pointerBits));
    ctx.Emit(std::move(inst));
}

Exir::OpCode MapBinaryOp(BinaryOperation operation, const Type& type)
{
    // Ponto fixo partilha o comportamento inteiro com sinal; float nao tem
    // divisao com sinal separada, mas usa a mesma rota do lado assinado.
    const bool signedLike = IsSignedLike(type);

    switch (operation)
    {
        case BinaryOperation::Add:    return Exir::OpCode::Add;
        case BinaryOperation::Sub:    return Exir::OpCode::Sub;
        case BinaryOperation::Mul:    return Exir::OpCode::Mul;
        case BinaryOperation::Div:    return signedLike ? Exir::OpCode::SDiv : Exir::OpCode::UDiv;
        case BinaryOperation::Mod:    return signedLike ? Exir::OpCode::SRem : Exir::OpCode::URem;
        case BinaryOperation::Xor:        return Exir::OpCode::Xor;
        case BinaryOperation::And:
        case BinaryOperation::LogicalAnd: return Exir::OpCode::And;
        case BinaryOperation::Or:
        case BinaryOperation::LogicalOr:  return Exir::OpCode::Or;
        case BinaryOperation::Lshift:     return Exir::OpCode::Shl;
        case BinaryOperation::Rshift: return signedLike ? Exir::OpCode::AShr : Exir::OpCode::LShr;
        case BinaryOperation::Eq:     return Exir::OpCode::CmpEq;
        case BinaryOperation::Ne:     return Exir::OpCode::CmpNe;
        case BinaryOperation::Lt:     return signedLike ? Exir::OpCode::CmpSlt : Exir::OpCode::CmpUlt;
        case BinaryOperation::Gt:     return signedLike ? Exir::OpCode::CmpSgt : Exir::OpCode::CmpUgt;
        case BinaryOperation::Le:     return signedLike ? Exir::OpCode::CmpSle : Exir::OpCode::CmpUle;
        case BinaryOperation::Ge:     return signedLike ? Exir::OpCode::CmpSge : Exir::OpCode::CmpUge;
    }
    return Exir::OpCode::Add;
}

ExprResult Coerce(const ExprResult& value, const Type& target, LoweringContext& ctx)
{
    if (value.Val.Ty == ToExirType(target))
    {
        return value;
    }

    if (value.Val.Kind == Exir::ValueKind::Constant)
    {
        const Type sourceType = FromExirType(value.Val.Ty);
        const Type sourceRepr = sourceType.Representation();
        const Type targetRepr = target.Representation();
        const NumericClass sourceClass = GetNumericClass(sourceType);
        const NumericClass targetClass = GetNumericClass(target);

        // Entre inteiros (e para tudo o que nao e numero) o padrao de bits
        // nao muda. Ja mudar de classe, ou de escala/largura dentro de um
        // fixed ou de um float, e uma conversao a serio.
        const bool changesMeaning =
            sourceClass != NumericClass::Other && targetClass != NumericClass::Other &&
            (sourceClass != targetClass ||
             ((sourceClass == NumericClass::Fixed || sourceClass == NumericClass::Float) &&
              (sourceRepr.Bits != targetRepr.Bits || sourceRepr.Scale != targetRepr.Scale)));

        if (!changesMeaning)
        {
            if (!NeedsWideStorage(targetRepr))
            {
                return ExprResult{
                    Exir::Value::MakeConstant(value.Val.Imm, ToExirType(target)), false };
            }

            // Um immediato nao guarda mais de 64 bits; o valor reescreve-se no
            // tipo alvo a partir da leitura, com sinal, do imediato actual.
            return MakeNumericConstant(NumericValueOf(value.Val.Imm, sourceRepr), target, ctx);
        }

        // Inteiro -> float/fixo: o imediato E o numero, basta codifica-lo.
        if (sourceClass == NumericClass::Integer)
        {
            return MakeNumericConstant(
                NumericValueOf(value.Val.Imm, sourceRepr), target, ctx);
        }
    }

    const std::uint32_t dstId = ctx.NewTempId();
    Exir::Instruction inst;

    inst.DstId = dstId;
    inst.ResultTy = ToExirType(target);
    inst.Operands[0] = value.Val;

    if (target.IsPointer() || value.Val.Ty.IsPointer() || target.IsBuffer())
    {
        // Enderecos, blocos e inteiros do mesmo tamanho sao padroes de bits:
        // nao ha conversao numerica e ponteiro <-> inteiro tambem e bitcast.
        inst.Op = Exir::OpCode::BitCast;
    }
    else if (target.IsInteger() && value.Val.Ty.IsInteger())
    {
        // Entre inteiros so muda a largura: truncar, zero ou sinal.
        if (target.Bits < value.Val.Ty.Bits)
        {
            inst.Op = Exir::OpCode::Trunc;
        }
        else if (value.Val.Ty.IsSigned())
        {
            inst.Op = Exir::OpCode::SExt;
        }
        else
        {
            inst.Op = Exir::OpCode::ZExt;
        }
    }
    else if (target.IsValid() && value.Val.Ty.IsValid() &&
             GetNumericClass(target) == GetNumericClass(FromExirType(value.Val.Ty)))
    {
        // Mesmo padrao de bits, classe numerica diferente so por nome.
        inst.Op = Exir::OpCode::BitCast;
    }
    else
    {
        // Float, ponto fixo e escalas: o valor reinterpreta-se, nao os bits.
        inst.Op = Exir::OpCode::Conv;
    }

    ctx.Emit(std::move(inst));
    return ExprResult{ Exir::Value::MakeTemp(dstId, ToExirType(target)), false };
}

std::uint32_t PointerElementSize(const Type& pointerType)
{
    const auto pointee = pointerType.Pointee();
    return pointee ? pointee->GetByteSize() : 1;
}

std::uint32_t PointerElementSize(const Exir::Type& pointerType)
{
    const auto pointee = pointerType.Pointee();
    return pointee ? pointee->GetByteSize() : 1;
}

ExprResult EmitGep(
    const ExprResult& base,
    const ExprResult& index,
    std::uint32_t elementSize,
    const Type& resultType,
    LoweringContext& ctx,
    bool subtract
)
{
    const Type addrType = Type::MakeUnsigned(ctx.pointerBits);
    ExprResult rawIndex = Coerce(index, addrType, ctx);

    if (subtract)
    {
        if (rawIndex.Val.Kind == Exir::ValueKind::Constant)
        {
            rawIndex = ExprResult{
                Exir::Value::MakeConstant(
                    std::uint64_t{ 0 } - rawIndex.Val.Imm, ToExirType(addrType)),
                false
            };
        }
        else
        {
            rawIndex = EmitUnaryInst(Exir::OpCode::Neg, rawIndex, addrType, ctx);
        }
    }

    const std::uint32_t dstId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Gep;
    inst.ResultTy = ToExirType(resultType);
    inst.DstId = dstId;
    inst.Operands[0] = base.Val;
    inst.Operands[1] = rawIndex.Val;
    inst.Operands[2] = Exir::Value::MakeConstant(
        elementSize == 0 ? 1 : elementSize, ToExirType(addrType));
    ctx.Emit(std::move(inst));

    return ExprResult{ Exir::Value::MakeTemp(dstId, ToExirType(resultType)), false };
}

namespace
{

// O resultado literal de um desempate de capacidades, quando o conteudo nao e
// preciso perguntar ao runtime.
bool TieSatisfies(BinaryOperation operation, int tie)
{
    switch (operation)
    {
        case BinaryOperation::Eq: return tie == 0;
        case BinaryOperation::Ne: return tie != 0;
        case BinaryOperation::Lt: return tie < 0;
        case BinaryOperation::Gt: return tie > 0;
        case BinaryOperation::Le: return tie <= 0;
        case BinaryOperation::Ge: return tie >= 0;
        default: return false;
    }
}

// Comparacao entre dois blocos. A capacidade e um facto de compilacao, o
// conteudo nao: capacidades diferentes decidem '==' e '!=' sem runtime, e nos
// restantes operadores os bytes comuns mandam e so um empate faz valer o
// desempate estatico. Como a memcmp so conhece os bytes comuns, o desempate
// entra por arimetica: sign(2*cmp + tie) nao altera o sinal de cmp.
ExprResult LowerBufferComparison(BinaryNode& node, LoweringContext& ctx)
{
    Node& lhs = *node.Children[0];
    Node& rhs = *node.Children[1];

    const std::uint32_t sizeA = lhs.EvaluatedType.GetByteSize();
    const std::uint32_t sizeB = rhs.EvaluatedType.GetByteSize();
    const std::uint32_t common = sizeA < sizeB ? sizeA : sizeB;
    const int tie = sizeA == sizeB ? 0 : (sizeA > sizeB ? 1 : -1);

    // Avaluar os dois lados primeiro: um slice pode esconder uma chamada no
    // indice e os seus efeitos colaterais tem de acontecer mesmo quando o
    // resultado se dobra.
    const ExprResult left = GetValue(lhs, ctx);
    const ExprResult right = GetValue(rhs, ctx);

    const Type boolTy = Type::MakeUnsigned(8);
    if (common == 0 ||
        (tie != 0 && (node.Operation == BinaryOperation::Eq ||
                      node.Operation == BinaryOperation::Ne)))
    {
        return ExprResult{
            Exir::Value::MakeConstant(
                TieSatisfies(node.Operation, tie) ? 1 : 0, ToExirType(boolTy)),
            false
        };
    }

    const Type cmpTy = Type::MakeSigned(32);
    const std::uint32_t cmpId = ctx.NewTempId();
    Exir::Instruction cmpInst;
    cmpInst.Op = Exir::OpCode::Memcmp;
    cmpInst.ResultTy = ToExirType(cmpTy);
    cmpInst.DstId = cmpId;
    cmpInst.Operands[0] = left.Val;
    cmpInst.Operands[1] = right.Val;
    cmpInst.Operands[2] = Exir::Value::MakeConstant(
        common, Exir::Type::MakeUnsigned(ctx.pointerBits));
    ctx.Emit(std::move(cmpInst));

    ExprResult outcome{ Exir::Value::MakeTemp(cmpId, ToExirType(cmpTy)), false };
    if (tie != 0)
    {
        outcome = EmitBinaryInst(
            Exir::OpCode::Mul, outcome,
            ExprResult{ Exir::Value::MakeConstant(2, ToExirType(cmpTy)), false }, cmpTy, ctx);
        outcome = EmitBinaryInst(
            Exir::OpCode::Add, outcome,
            ExprResult{ Exir::Value::MakeConstant(
                static_cast<std::uint64_t>(static_cast<std::int64_t>(tie)),
                ToExirType(cmpTy)), false },
            cmpTy, ctx);
    }

    return EmitBinaryInst(
        MapBinaryOp(node.Operation, cmpTy), outcome,
        ExprResult{ Exir::Value::MakeConstant(0, ToExirType(cmpTy)), false }, boolTy, ctx);
}

bool IsBlockComparison(BinaryNode& node)
{
    if (node.Children.size() < 2 || !node.Children[0] || !node.Children[1])
    {
        return false;
    }

    switch (node.Operation)
    {
        case BinaryOperation::Eq:
        case BinaryOperation::Ne:
        case BinaryOperation::Lt:
        case BinaryOperation::Gt:
        case BinaryOperation::Le:
        case BinaryOperation::Ge:
            return (node.Children[0]->EvaluatedType.IsBuffer() ||
                    node.Children[0]->EvaluatedType.IsArray()) &&
                   (node.Children[1]->EvaluatedType.IsBuffer() ||
                    node.Children[1]->EvaluatedType.IsArray());
        default:
            return false;
    }
}

} // namespace

ExprResult LowerBinary(BinaryNode& node, LoweringContext& ctx)
{
    Node& leftNode = *node.Children[0];
    Node& rightNode = *node.Children[1];

    // Curto-circuito para LogicalAnd (&&)
    if (node.Operation == BinaryOperation::LogicalAnd)
    {
        const Type resTy = node.EvaluatedType.IsValid() ? node.EvaluatedType : Type::MakeUnsigned(1);
        const std::uint32_t resSlot = ctx.localCounter++;
        Exir::LocalSlot slot;
        slot.Id = resSlot;
        slot.Name = "__sc_" + std::to_string(resSlot);
        slot.Ty = ToExirType(resTy);
        slot.ByteSize = resTy.IsValid() ? resTy.GetByteSize() : 0;
        ctx.CurrentFunction->Locals.push_back(std::move(slot));

        Exir::BasicBlock* evalRightBb = ctx.CreateBlock("and.rhs");
        Exir::BasicBlock* falseBb = ctx.CreateBlock("and.false");
        Exir::BasicBlock* mergeBb = ctx.CreateBlock("and.end");

        ExprResult left = GetValue(leftNode, ctx);
        ExprResult zero = ExprResult{ Exir::Value::MakeConstant(0, left.Val.Ty), false };
        ExprResult cond = EmitBinaryInst(Exir::OpCode::CmpNe, left, zero, Type::MakeUnsigned(1), ctx);

        Exir::Instruction cbr;
        cbr.Op = Exir::OpCode::CBr;
        cbr.Operands[0] = cond.Val;
        cbr.Operands[1] = Exir::Value::MakeBlock(evalRightBb->Id);
        cbr.Operands[2] = Exir::Value::MakeBlock(falseBb->Id);
        ctx.Emit(std::move(cbr));

        // falseBb: grava 0
        ctx.SetInsertPoint(falseBb);
        {
            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
            addrInst.DstId = addrId;
            addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
            ctx.Emit(std::move(addrInst));

            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = ToExirType(resTy);
            storeInst.Operands[0] = Exir::Value::MakeConstant(0, ToExirType(resTy));
            storeInst.Operands[1] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(storeInst));

            Exir::Instruction brMerge;
            brMerge.Op = Exir::OpCode::Br;
            brMerge.Operands[0] = Exir::Value::MakeBlock(mergeBb->Id);
            ctx.Emit(std::move(brMerge));
        }

        // evalRightBb: avalia rightNode, grava (right != 0)
        ctx.SetInsertPoint(evalRightBb);
        {
            ExprResult right = GetValue(rightNode, ctx);
            ExprResult zeroR = ExprResult{ Exir::Value::MakeConstant(0, right.Val.Ty), false };
            ExprResult rightBool = EmitBinaryInst(Exir::OpCode::CmpNe, right, zeroR, Type::MakeUnsigned(1), ctx);
            ExprResult valToStore = Coerce(rightBool, resTy, ctx);

            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
            addrInst.DstId = addrId;
            addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
            ctx.Emit(std::move(addrInst));

            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = ToExirType(resTy);
            storeInst.Operands[0] = valToStore.Val;
            storeInst.Operands[1] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(storeInst));

            Exir::Instruction brMerge;
            brMerge.Op = Exir::OpCode::Br;
            brMerge.Operands[0] = Exir::Value::MakeBlock(mergeBb->Id);
            ctx.Emit(std::move(brMerge));
        }

        // mergeBb: recarrega resultado
        ctx.SetInsertPoint(mergeBb);
        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
        ctx.Emit(std::move(addrInst));

        const std::uint32_t loadId = ctx.NewTempId();
        Exir::Instruction loadInst;
        loadInst.Op = Exir::OpCode::Load;
        loadInst.ResultTy = ToExirType(resTy);
        loadInst.DstId = loadId;
        loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
        ctx.Emit(std::move(loadInst));

        return ExprResult{ Exir::Value::MakeTemp(loadId, ToExirType(resTy)), false };
    }

    // Curto-circuito para LogicalOr (||)
    if (node.Operation == BinaryOperation::LogicalOr)
    {
        const Type resTy = node.EvaluatedType.IsValid() ? node.EvaluatedType : Type::MakeUnsigned(1);
        const std::uint32_t resSlot = ctx.localCounter++;
        Exir::LocalSlot slot;
        slot.Id = resSlot;
        slot.Name = "__sc_" + std::to_string(resSlot);
        slot.Ty = ToExirType(resTy);
        slot.ByteSize = resTy.IsValid() ? resTy.GetByteSize() : 0;
        ctx.CurrentFunction->Locals.push_back(std::move(slot));

        Exir::BasicBlock* evalRightBb = ctx.CreateBlock("or.rhs");
        Exir::BasicBlock* trueBb = ctx.CreateBlock("or.true");
        Exir::BasicBlock* mergeBb = ctx.CreateBlock("or.end");

        ExprResult left = GetValue(leftNode, ctx);
        ExprResult zero = ExprResult{ Exir::Value::MakeConstant(0, left.Val.Ty), false };
        ExprResult cond = EmitBinaryInst(Exir::OpCode::CmpNe, left, zero, Type::MakeUnsigned(1), ctx);

        Exir::Instruction cbr;
        cbr.Op = Exir::OpCode::CBr;
        cbr.Operands[0] = cond.Val;
        cbr.Operands[1] = Exir::Value::MakeBlock(trueBb->Id);
        cbr.Operands[2] = Exir::Value::MakeBlock(evalRightBb->Id);
        ctx.Emit(std::move(cbr));

        // trueBb: grava 1
        ctx.SetInsertPoint(trueBb);
        {
            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
            addrInst.DstId = addrId;
            addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
            ctx.Emit(std::move(addrInst));

            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = ToExirType(resTy);
            storeInst.Operands[0] = Exir::Value::MakeConstant(1, ToExirType(resTy));
            storeInst.Operands[1] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(storeInst));

            Exir::Instruction brMerge;
            brMerge.Op = Exir::OpCode::Br;
            brMerge.Operands[0] = Exir::Value::MakeBlock(mergeBb->Id);
            ctx.Emit(std::move(brMerge));
        }

        // evalRightBb: avalia rightNode, grava (right != 0)
        ctx.SetInsertPoint(evalRightBb);
        {
            ExprResult right = GetValue(rightNode, ctx);
            ExprResult zeroR = ExprResult{ Exir::Value::MakeConstant(0, right.Val.Ty), false };
            ExprResult rightBool = EmitBinaryInst(Exir::OpCode::CmpNe, right, zeroR, Type::MakeUnsigned(1), ctx);
            ExprResult valToStore = Coerce(rightBool, resTy, ctx);

            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
            addrInst.DstId = addrId;
            addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
            ctx.Emit(std::move(addrInst));

            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = ToExirType(resTy);
            storeInst.Operands[0] = valToStore.Val;
            storeInst.Operands[1] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(storeInst));

            Exir::Instruction brMerge;
            brMerge.Op = Exir::OpCode::Br;
            brMerge.Operands[0] = Exir::Value::MakeBlock(mergeBb->Id);
            ctx.Emit(std::move(brMerge));
        }

        // mergeBb: recarrega resultado
        ctx.SetInsertPoint(mergeBb);
        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
        ctx.Emit(std::move(addrInst));

        const std::uint32_t loadId = ctx.NewTempId();
        Exir::Instruction loadInst;
        loadInst.Op = Exir::OpCode::Load;
        loadInst.ResultTy = ToExirType(resTy);
        loadInst.DstId = loadId;
        loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
        ctx.Emit(std::move(loadInst));

        return ExprResult{ Exir::Value::MakeTemp(loadId, ToExirType(resTy)), false };
    }

    if (IsBlockComparison(node))
    {
        return LowerBufferComparison(node, ctx);
    }

    ExprResult left = GetValue(leftNode, ctx);
    ExprResult right = GetValue(rightNode, ctx);

    // Fatiamento de buffer/array (avanco ou truncamento de cauda)
    if ((leftNode.EvaluatedType.IsBuffer() || leftNode.EvaluatedType.IsArray()) &&
        rightNode.EvaluatedType.IsInteger())
    {
        if (node.Operation == BinaryOperation::Add)
        {
            const Type ptrTy = Type::MakePointer(Type::MakeUnsigned(8), ctx.pointerBits);
            return EmitGep(left, right, 1, ptrTy, ctx);
        }
        if (node.Operation == BinaryOperation::Sub)
        {
            // Truncamento de cauda: endereco inalterado
            return left;
        }
    }

    // Aritmetica de ponteiros: exatamente um dos lados e ponteiro e o offset
    // do outro conta elementos do tipo apontado.
    const bool leftIsPointer = left.Val.Ty.IsPointer();
    const bool rightIsPointer = right.Val.Ty.IsPointer();
    if ((node.Operation == BinaryOperation::Add ||
         node.Operation == BinaryOperation::Sub) &&
        leftIsPointer != rightIsPointer)
    {
        const ExprResult ptrOperand = leftIsPointer ? left : right;
        const ExprResult offset = leftIsPointer ? right : left;
        const Type ptrTy = FromExirType(ptrOperand.Val.Ty);

        return EmitGep(
            ptrOperand,
            offset,
            PointerElementSize(ptrTy),
            ptrTy,
            ctx,
            node.Operation == BinaryOperation::Sub);
    }

    // Aritmetica e logica
    const Type resultType = node.EvaluatedType.IsValid()
        ? node.EvaluatedType
        : FromExirType(left.Val.Ty);

    // O tipo da conta e o dos operandos, nao o do resultado: uma comparacao
    // devolve um booleano mas compara na largura dos lados.
    Type operandType = FromExirType(left.Val.Ty);
    if (right.Val.Ty.Representation().Bits > operandType.Representation().Bits)
    {
        operandType = FromExirType(right.Val.Ty);
    }

    const Exir::OpCode op = MapBinaryOp(node.Operation, operandType);

    left = Coerce(left, operandType, ctx);
    right = Coerce(right, operandType, ctx);

    return EmitBinaryInst(op, left, right, resultType, ctx);
}

// cond ? a : b avalia apenas um dos ramos, como em C. O resultado e escrito
// num slot da frame e relido no bloco de juncao; usar cmov/select obrigaria a
// avaliar os dois ramos (e os seus efeitos laterais).
ExprResult LowerTernary(TernaryNode& node, LoweringContext& ctx)
{
    ExprResult cond = GetValue(*node.Children[0], ctx);
    ExprResult zero = ExprResult{
        Exir::Value::MakeConstant(0, cond.Val.Ty), false };
    ExprResult truth = EmitBinaryInst(
        Exir::OpCode::CmpNe, cond, zero, Type::MakeUnsigned(1), ctx);

    const Type resTy = node.EvaluatedType.IsValid()
        ? node.EvaluatedType
        : Type::MakeVoid();

    const bool hasResult = !resTy.IsVoid();
    std::uint32_t resSlot = 0;

    if (hasResult)
    {
        resSlot = ctx.localCounter++;
        Exir::LocalSlot slot;
        slot.Id = resSlot;
        slot.Name = "__tern_" + std::to_string(resSlot);
        slot.Ty = ToExirType(resTy);
        slot.ByteSize = resTy.GetByteSize();
        ctx.CurrentFunction->Locals.push_back(std::move(slot));
    }

    Exir::BasicBlock* thenBb = ctx.CreateBlock("tern.then");
    Exir::BasicBlock* elseBb = ctx.CreateBlock("tern.else");
    Exir::BasicBlock* mergeBb = ctx.CreateBlock("tern.end");

    Exir::Instruction cbr;
    cbr.Op = Exir::OpCode::CBr;
    cbr.Operands[0] = truth.Val;
    cbr.Operands[1] = Exir::Value::MakeBlock(thenBb->Id);
    cbr.Operands[2] = Exir::Value::MakeBlock(elseBb->Id);
    ctx.Emit(std::move(cbr));

    const auto lowerBranch = [&](Node& branch, Exir::BasicBlock* target)
    {
        ctx.SetInsertPoint(target);
        ExprResult value = branch.EvaluatedType.IsVoid() && !hasResult
            ? ExprResult{ Exir::Value::MakeNone(), false }
            : GetValue(branch, ctx);

        if (hasResult)
        {
            ExprResult coerced = Coerce(value, resTy, ctx);

            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
            addrInst.DstId = addrId;
            addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
            ctx.Emit(std::move(addrInst));

            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = ToExirType(resTy);
            storeInst.Operands[0] = coerced.Val;
            storeInst.Operands[1] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(storeInst));
        }

        Exir::Instruction br;
        br.Op = Exir::OpCode::Br;
        br.Operands[0] = Exir::Value::MakeBlock(mergeBb->Id);
        ctx.Emit(std::move(br));
    };

    lowerBranch(*node.Children[1], thenBb);
    lowerBranch(*node.Children[2], elseBb);

    ctx.SetInsertPoint(mergeBb);

    if (!hasResult)
    {
        return ExprResult{ Exir::Value::MakeNone(), false };
    }

    const std::uint32_t loadAddr = ctx.NewTempId();
    Exir::Instruction addrInst;
    addrInst.Op = Exir::OpCode::Addr;
    addrInst.ResultTy = ToExirType(Type::MakePointer(resTy, ctx.pointerBits));
    addrInst.DstId = loadAddr;
    addrInst.Operands[0] = Exir::Value::MakeLocal(resSlot, ToExirType(resTy));
    ctx.Emit(std::move(addrInst));

    const std::uint32_t loadId = ctx.NewTempId();
    Exir::Instruction loadInst;
    loadInst.Op = Exir::OpCode::Load;
    loadInst.ResultTy = ToExirType(resTy);
    loadInst.DstId = loadId;
    loadInst.Operands[0] = Exir::Value::MakeTemp(loadAddr, addrInst.ResultTy);
    ctx.Emit(std::move(loadInst));

    return ExprResult{ Exir::Value::MakeTemp(loadId, ToExirType(resTy)), false };
}

ExprResult LowerUnary(UnaryNode& node, LoweringContext& ctx)
{
    Node& childNode = *node.Children[0];

    // '&b' de um bloco e o endereco do primeiro byte como ponteiro de
    // buffer (bN*), nao como u8*. Emite Addr com o tipo do buffer como
    // pointee; o Exir ainda o representa como ponteiro para u8, mas o tipo
    // do frontend mantem-se bN*.
    if (node.Operation == UnaryOperation::AddressOf &&
        childNode.GetType() == NodeType::VariableCall &&
        childNode.EvaluatedType.IsBuffer())
    {
        auto& varCall = static_cast<VariableCallNode&>(childNode);
        const std::string name = varCall.Name.Text;
        const Type ty = varCall.EvaluatedType;

        Exir::Value target;
        if (auto slotOpt = ctx.FindLocalSlot(name); slotOpt.has_value())
        {
            target = Exir::Value::MakeLocal(*slotOpt, ToExirType(ty));
        }
        else
        {
            target = ctx.MakeGlobalValue(
                ctx.FindOrImportGlobal(name).value_or(0), ty);
        }

        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction inst;
        inst.Op = Exir::OpCode::Addr;
        inst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
        inst.DstId = addrId;
        inst.Operands[0] = target;
        ctx.Emit(std::move(inst));

        return ExprResult{ Exir::Value::MakeTemp(addrId, inst.ResultTy), false };
    }

    // '&funcao' devolve o endereco da funcao como ponteiro opaco (void*).
    // O nome do operando ja foi reescrito para o simbolo mangled pela
    // analise semantica. Nao avalia o operando como valor: emite Addr com
    // Extra->Text = simbolo e regista em calledFunctions.
    if (node.Operation == UnaryOperation::AddressOf &&
        childNode.GetType() == NodeType::VariableCall &&
        childNode.EvaluatedType.IsFunctionPointer())
    {
        auto& varCall = static_cast<VariableCallNode&>(childNode);
        const std::string symbol = varCall.Name.Text;

        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = ToExirType(varCall.EvaluatedType);
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeNone();
        addrInst.Extra = std::make_unique<Exir::InstructionExtra>();
        addrInst.Extra->Text = symbol;
        ctx.Emit(std::move(addrInst));

        ctx.calledFunctions.insert(symbol);

        return ExprResult{ Exir::Value::MakeTemp(addrId, addrInst.ResultTy), false };
    }

    ExprResult child = GetValue(childNode, ctx);

    if (node.Operation == UnaryOperation::LogicalNot)
    {
        // Negacao logica canonica: xor u1 %val, 1
        const Type u1Type = Type::MakeUnsigned(1);
        child = Coerce(child, u1Type, ctx);
        const ExprResult one = ExprResult{
            Exir::Value::MakeConstant(1, ToExirType(u1Type)), false };
        return EmitBinaryInst(Exir::OpCode::Xor, child, one, u1Type, ctx);
    }

    if (child.Val.Kind == Exir::ValueKind::Constant)
    {
        if (node.Operation == UnaryOperation::Neg)
        {
            return ExprResult{ Exir::Value::MakeConstant(static_cast<std::uint64_t>(-static_cast<std::int64_t>(child.Val.Imm)), child.Val.Ty), false };
        }
        if (node.Operation == UnaryOperation::Not)
        {
            return ExprResult{ Exir::Value::MakeConstant(~child.Val.Imm, child.Val.Ty), false };
        }
    }

    if (node.Operation == UnaryOperation::Deref)
    {
        Type valueType = node.EvaluatedType;
        if (!valueType.IsValid() || valueType.IsVoid())
        {
            valueType = Type::MakeUnsigned(8);
        }

        const std::uint32_t valId = ctx.NewTempId();
        Exir::Instruction loadInst;
        loadInst.Op = Exir::OpCode::Load;
        loadInst.ResultTy = ToExirType(valueType);
        loadInst.DstId = valId;
        loadInst.Operands[0] = child.Val;
        ctx.Emit(std::move(loadInst));
        return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(valueType)), true };
    }

    if (node.Operation == UnaryOperation::AddressOf)
    {
        if (childNode.GetType() == NodeType::VariableCall)
        {
            auto& varCall = static_cast<VariableCallNode&>(childNode);
            const std::string name = varCall.Name.Text;

            if (auto slotOpt = ctx.FindLocalSlot(name); slotOpt.has_value())
            {
                const std::uint32_t slotId = *slotOpt;
                const Type ty = ctx.FindLocalType(name).IsValid() ? ctx.FindLocalType(name) : varCall.EvaluatedType;

                const std::uint32_t addrId = ctx.NewTempId();
                Exir::Instruction addrInst;
                addrInst.Op = Exir::OpCode::Addr;
                addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
                addrInst.DstId = addrId;
                addrInst.Operands[0] = Exir::Value::MakeLocal(
                    slotId, ToExirType(ty));
                ctx.Emit(std::move(addrInst));

                return ExprResult{ Exir::Value::MakeTemp(addrId, addrInst.ResultTy), false };
            }

            const std::uint32_t globalId = ctx.FindOrImportGlobal(name).value_or(0);
            const Type ty = varCall.EvaluatedType;

            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
            addrInst.DstId = addrId;
            addrInst.Operands[0] = ctx.MakeGlobalValue(globalId, ty);
            ctx.Emit(std::move(addrInst));

            return ExprResult{ Exir::Value::MakeTemp(addrId, addrInst.ResultTy), false };
        }
    }

    const Exir::OpCode op = (node.Operation == UnaryOperation::Neg) ? Exir::OpCode::Neg : Exir::OpCode::Not;
    return EmitUnaryInst(op, child, FromExirType(child.Val.Ty), ctx);
}

// Endereco do armazenamento de um valor ja materializado. Usado para passar
// escalares largos por ponteiro: o tipo concreto e mais largo que a palavra e
// nao cabe num registador da ABI interna.
ExprResult AddressOfValue(const ExprResult& value, LoweringContext& ctx)
{
    Exir::Value storage = value.Val;

    // Um imediato nao tem memoria: guarda-se numa regiao local do proprio tipo
    // para que 'addr' tenha sempre um slot. Normalmente a conversao previa ja
    // materializa, mas isto mantem a ABI segura para qualquer origem.
    if (storage.Kind == Exir::ValueKind::Constant)
    {
        const Type ty = FromExirType(storage.Ty);
        const std::uint32_t bytes = ty.IsValid() ? ty.GetByteSize() : 8;
        const std::uint32_t slotId = ctx.NewRegionLocal(bytes ? bytes : 8);

        Exir::Instruction store;
        store.Op = Exir::OpCode::Store;
        store.ResultTy = storage.Ty;
        store.Operands[0] = storage;
        store.Operands[1] = Exir::Value::MakeLocal(
            slotId, Exir::Type::MakeUnsigned(8));
        ctx.Emit(std::move(store));

        storage = Exir::Value::MakeLocal(slotId, storage.Ty);
    }

    const std::uint32_t addrId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Addr;
    inst.ResultTy = Exir::Type::MakePointer(
        Exir::Type::MakeUnsigned(8), ctx.pointerBits);
    inst.DstId = addrId;
    inst.Operands[0] = storage;
    ctx.Emit(std::move(inst));

    return ExprResult{ Exir::Value::MakeTemp(addrId, inst.ResultTy), false };
}

ExprResult LowerFunctionCall(FunctionCallNode& node, LoweringContext& ctx)
{
    // Agregados por valor: structs ate a palavra nativa viajam no carrier
    // inteiro; structs maiores, arrays e escalares largos usam o ponteiro
    // oculto (byval/sret).
    const bool aggregateRet = IsAggregateValue(node.EvaluatedType);
    const bool hiddenRet = AbiUsesPointer(node.EvaluatedType, ctx.pointerBits);
    const bool carrierRet = aggregateRet && !hiddenRet;
    const Type retCarrier = StructCarrier(ctx.pointerBits);

    // A assinatura conhecida do callee decide o tipo de cada parametro. A
    // conversao e emitida aqui, em IR, para que os dois backends recebam o
    // mesmo 'conv' em vez de cada um inventar a sua.
    const FunctionSignature* signature = nullptr;
    for (const std::string& key :
         { node.Name.Text, LoweringContext::ReplaceDoublePoints(node.Name.Text) })
    {
        if (auto it = ctx.functionSignatures.find(key); it != ctx.functionSignatures.end())
        {
            signature = it->second;
            break;
        }
    }

    // Chamada indireta via ponteiro de funcao: f(args) ou table[0](args).
    // Detecta quando o callee e um ponteiro de funcao.
    // Obtem o ponteiro via GetValue (Addr + Load do slot) e emite CallPtr.
    // Nao insere em calledFunctions (o simbolo e um valor em tempo de execucao).
    if (!signature &&
        node.Children.size() >= 1)
    {
        const Type* fpTyPtr = nullptr;

        if (node.IsIndirectCall && node.CalleeBase)
        {
            // Callee e uma expressao: obtem o tipo do frontend.
            fpTyPtr = &node.CalleeBase->EvaluatedType;
            if (!fpTyPtr->IsFunctionPointer())
            {
                throw std::runtime_error(
                    "Backend: indirect call callee is not a function pointer."
                );
            }
        }
        else
        {
            // Callee e uma variavel pelo nome: procura nas tabelas de tipos.
            std::optional<Type> fpTyOpt = ctx.LookupType(node.Name.Text);
            if (fpTyOpt.has_value() && fpTyOpt->IsFunctionPointer())
            {
                fpTyPtr = &(*fpTyOpt);
            }
        }

        if (fpTyPtr)
        {
            const Type& fpTy = *fpTyPtr;
            const Type fpRet = fpTy.SubType && fpTy.SubType->IsValid()
                ? *fpTy.SubType
                : Type::MakeVoid();

            // Obtem o ponteiro da funcao via Addr+Load do slot/local/global.
            ExprResult calleePtr;
            if (node.IsIndirectCall && node.CalleeBase)
            {
                // Para chamada indireta (table[0](args)), o callee e uma
                // expressao ja analisada; GetValue devolve o ponteiro.
                calleePtr = GetValue(*node.CalleeBase, ctx);
            }
            else
            {
                // Variavel local ou global: procura o slot e faz Addr+Load.
                std::optional<std::uint32_t> slotOpt =
                    ctx.FindLocalSlot(node.Name.Text);
                if (slotOpt.has_value())
                {
                    const std::uint32_t slotId = *slotOpt;
                    const Type ty = ctx.FindLocalType(node.Name.Text).IsValid()
                        ? ctx.FindLocalType(node.Name.Text)
                        : fpTy;

                    const std::uint32_t addrId = ctx.NewTempId();
                    Exir::Instruction addrInst;
                    addrInst.Op = Exir::OpCode::Addr;
                    addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
                    addrInst.DstId = addrId;
                    addrInst.Operands[0] = Exir::Value::MakeLocal(
                        slotId, ToExirType(ty));
                    ctx.Emit(std::move(addrInst));

                    const std::uint32_t valId = ctx.NewTempId();
                    Exir::Instruction loadInst;
                    loadInst.Op = Exir::OpCode::Load;
                    loadInst.ResultTy = Exir::Type::MakePointer(
                        Exir::Type::MakeVoid(), ctx.pointerBits);
                    loadInst.DstId = valId;
                    loadInst.Operands[0] = Exir::Value::MakeTemp(
                        addrId, addrInst.ResultTy);
                    ctx.Emit(std::move(loadInst));

                    calleePtr = ExprResult{
                        Exir::Value::MakeTemp(
                            valId, loadInst.ResultTy), false };
                }
                else
                {
                    // Global: FindOrImportGlobal, depois Addr+Load.
                    const std::uint32_t globalId =
                        ctx.FindOrImportGlobal(node.Name.Text).value_or(0);
                    const Type ty = fpTy;

                    const std::uint32_t addrId = ctx.NewTempId();
                    Exir::Instruction addrInst;
                    addrInst.Op = Exir::OpCode::Addr;
                    addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
                    addrInst.DstId = addrId;
                    addrInst.Operands[0] = ctx.MakeGlobalValue(globalId, ty);
                    ctx.Emit(std::move(addrInst));

                    const std::uint32_t valId = ctx.NewTempId();
                    Exir::Instruction loadInst;
                    loadInst.Op = Exir::OpCode::Load;
                    loadInst.ResultTy = Exir::Type::MakePointer(
                        Exir::Type::MakeVoid(), ctx.pointerBits);
                    loadInst.DstId = valId;
                    loadInst.Operands[0] = Exir::Value::MakeTemp(
                        addrId, addrInst.ResultTy);
                    ctx.Emit(std::move(loadInst));

                    calleePtr = ExprResult{
                        Exir::Value::MakeTemp(
                            valId, loadInst.ResultTy), false };
                }
            }

            // Constrói argumentos, usando os ParamTypes do fp para coercao
            // quando disponiveis.
            std::vector<Exir::Value> args;
            for (std::size_t i = 0; i < node.Children.size(); ++i)
            {
                const auto& argNode = node.Children[i];
                ExprResult arg = GetValue(*argNode, ctx);

                Type paramTy = argNode ? argNode->EvaluatedType : Type{};
                if (i < fpTy.ParamTypes.size())
                {
                    paramTy = fpTy.ParamTypes[i];
                }

                if (IsAggregateValue(paramTy))
                {
                    if (!AggregateUsesPointer(paramTy, ctx.pointerBits))
                    {
                        arg = LoadStructCarrier(arg.Val, paramTy, ctx);
                    }
                }
                else if (AbiUsesPointer(paramTy, ctx.pointerBits))
                {
                    if (arg.Val.Ty != ToExirType(paramTy))
                    {
                        arg = Coerce(arg, paramTy, ctx);
                    }
                    arg = AddressOfValue(arg, ctx);
                }
                else
                {
                    if (NeedsArgumentConversion(FromExirType(arg.Val.Ty), paramTy))
                    {
                        arg = Coerce(arg, paramTy, ctx);
                    }
                }

                args.push_back(arg.Val);
            }

            const bool noResult = fpRet.IsVoid();
            const std::uint32_t dstId = noResult ? 0 : ctx.NewTempId();
            Exir::Instruction inst;
            inst.Op = Exir::OpCode::CallPtr;
            inst.ResultTy = ToExirType(fpRet);
            inst.DstId = dstId;
            inst.Operands[0] = calleePtr.Val;
            inst.Extra = std::make_unique<Exir::InstructionExtra>();
            inst.Extra->Arguments = std::move(args);
            ctx.Emit(std::move(inst));

            if (noResult)
            {
                return ExprResult{ Exir::Value::MakeNone(), false };
            }
            return ExprResult{
                Exir::Value::MakeTemp(dstId, ToExirType(fpRet)), false };
        }
    }

    std::vector<Exir::Value> args;
    for (std::size_t i = 0; i < node.Children.size(); ++i)
    {
        const auto& argNode = node.Children[i];
        ExprResult arg = GetValue(*argNode, ctx);

        // O parametro declarado pelo callee manda; o tipo anotado no argumento
        // e a alternativa quando a assinatura nao e conhecida.
        Type paramTy = argNode ? argNode->EvaluatedType : Type{};
        if (signature && i < signature->ParameterTypes.size())
        {
            paramTy = signature->ParameterTypes[i];
        }

        if (IsAggregateValue(paramTy))
        {
            // Replacement (ideia 2): se a funcao espera uma struct base, o
            // carrier e lido com o tamanho da struct esperada.
            if (AggregateUsesPointer(paramTy, ctx.pointerBits))
            {
                // GetValue ja devolve o endereco da regiao de origem (u8*); o
                // callee copia-a para a sua propria frame.
            }
            else
            {
                // Struct pequena: GetValue devolve o endereco da regiao e os
                // bytes crus viajam como carrier inteiro.
                arg = LoadStructCarrier(arg.Val, paramTy, ctx);
            }
        }
        else if (AbiUsesPointer(paramTy, ctx.pointerBits))
        {
            // Escalar largo: o callee copia os bytes do tipo declarado a partir
            // do ponteiro, por isso o argumento tem de estar materializado
            // exatamente nessa largura. Inteiro->inteiro e "implicito" num
            // registador, mas nao num ponteiro: aqui a conversao e obrigatoria.
            if (arg.Val.Ty != ToExirType(paramTy))
            {
                arg = Coerce(arg, paramTy, ctx);
            }

            arg = AddressOfValue(arg, ctx);
        }
        else if (signature && i < signature->ParameterTypes.size())
        {
            if (NeedsArgumentConversion(FromExirType(arg.Val.Ty), paramTy))
            {
                arg = Coerce(arg, paramTy, ctx);
            }
        }

        args.push_back(arg.Val);
    }

    // Retorno oculto: o chamador reserva uma regiao propria na frame e passa o
    // seu endereco como ultimo argumento. A regiao fica acessivel depois da
    // chamada como qualquer bloco (endereco do primeiro byte).
    std::uint32_t sretSlotId = 0;
    if (hiddenRet)
    {
        sretSlotId = ctx.NewRegionLocal(node.EvaluatedType.GetByteSize());

        const Type ptrTy = Type::MakePointer(Type::MakeUnsigned(8), ctx.pointerBits);
        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = ToExirType(ptrTy);
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeLocal(
            sretSlotId, ToExirType(Type::MakeUnsigned(8)));
        ctx.Emit(std::move(addrInst));

        args.push_back(Exir::Value::MakeTemp(addrId, addrInst.ResultTy));
    }

    const bool noResult = node.EvaluatedType.IsVoid() || hiddenRet;
    const std::uint32_t dstId = noResult ? 0 : ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Call;
    inst.ResultTy = hiddenRet
        ? Exir::Type::MakeVoid()
        : ToExirType(carrierRet ? retCarrier : node.EvaluatedType);
    inst.DstId = dstId;

    std::string callee = LoweringContext::ReplaceDoublePoints(node.Name.Text);
    if (auto it = ctx.importSymbols.find(node.Name.Text); it != ctx.importSymbols.end())
    {
        callee = it->second;
    }
    else if (auto it2 = ctx.importSymbols.find(callee); it2 != ctx.importSymbols.end())
    {
        callee = it2->second;
    }

    inst.Extra = std::make_unique<Exir::InstructionExtra>();
    inst.Extra->Text = callee;
    inst.Extra->Arguments = std::move(args);
    inst.Extra->CallConv = signature ? signature->CallingConvention : Abi::Cdecl;

    // O simbolo final (ja resolvido para o import, quando aplicavel) e o que
    // o linker ve. No fim do modulo, os que nao pertencem a este ficheiro
    // tornam-se ExternalFunctions.
    ctx.calledFunctions.insert(callee);

    ctx.Emit(std::move(inst));

    if (node.EvaluatedType.IsVoid())
    {
        return ExprResult{ Exir::Value::MakeNone(), false };
    }

    if (hiddenRet)
    {
        // Devolve o endereco da regiao do chamador onde o callee escreveu. Para
        // um escalar largo, le o valor da regiao e devolve-o como temporario do
        // tipo do frontend; para um agregado, o endereco da regiao e o valor.
        const Type ptrTy = Type::MakePointer(Type::MakeUnsigned(8), ctx.pointerBits);
        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = ToExirType(ptrTy);
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeLocal(
            sretSlotId, ToExirType(Type::MakeUnsigned(8)));
        ctx.Emit(std::move(addrInst));

        if (!IsAggregateValue(node.EvaluatedType))
        {
            const std::uint32_t valId = ctx.NewTempId();
            Exir::Instruction loadInst;
            loadInst.Op = Exir::OpCode::Load;
            loadInst.ResultTy = ToExirType(node.EvaluatedType);
            loadInst.DstId = valId;
            loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(loadInst));

            return ExprResult{
                Exir::Value::MakeTemp(valId, ToExirType(node.EvaluatedType)), false };
        }

        return ExprResult{ Exir::Value::MakeTemp(addrId, addrInst.ResultTy), false };
    }

    if (carrierRet)
    {
        // O carrier recebido (slot de palavra) e a propria regiao da struct;
        // devolve o endereco para acesso a campo / copia, como qualquer bloco.
        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = Exir::Type::MakePointer(
            Exir::Type::MakeUnsigned(8), ctx.pointerBits);
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeTemp(dstId, ToExirType(retCarrier));
        ctx.Emit(std::move(addrInst));
        return ExprResult{ Exir::Value::MakeTemp(addrId, addrInst.ResultTy), false };
    }

    return ExprResult{ Exir::Value::MakeTemp(dstId, ToExirType(node.EvaluatedType)), false };
}

ExprResult LoadStructCarrier(const Exir::Value& addr, const Type& structType, LoweringContext& ctx)
{
    const Type carrier = Type::MakeUnsigned(structType.GetByteSize() * 8);
    const std::uint32_t valId = ctx.NewTempId();
    Exir::Instruction loadInst;
    loadInst.Op = Exir::OpCode::Load;
    loadInst.ResultTy = ToExirType(carrier);
    loadInst.DstId = valId;
    loadInst.Operands[0] = addr;
    ctx.Emit(std::move(loadInst));
    return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(carrier)), false };
}

ExprResult GetValue(Node& node, LoweringContext& ctx)
{
    // Constantes chegam de duas formas: enums e [[const]] trazem FoldedValue
    // preenchido pela semantica (e um facto do simbolo), as restantes
    // expressoes constantes sao dobradas aqui, a pedido. Emitir o valor dispensa
    // descer aos filhos, preserva o sinal e aceita os bits para la de 64.
    if (!node.Attrs.Has(AttrId::Volatile) &&
        node.EvaluatedType.IsInteger() && !node.EvaluatedType.IsBuffer())
    {
        if (node.FoldedValue.has_value())
        {
            return MakeNumericConstant(*node.FoldedValue, node.EvaluatedType, ctx);
        }

        if (const auto value = EvaluateConstExpr(node))
        {
            return MakeNumericConstant(*value, node.EvaluatedType, ctx);
        }
    }

    switch (node.GetType())
    {
        case NodeType::Literal:
        {
            auto& lit = static_cast<LiteralNode&>(node);
            if (lit.Value.Type == TokenType::Char)
            {
                // Literal de caractere (ex: 'A') e um u8 com o valor ASCII.
                return MakeNumericConstant(
                    BigInt(static_cast<std::int64_t>(static_cast<unsigned char>(lit.Value.Text[0]))),
                    lit.EvaluatedType, ctx);
            }

            if (lit.Value.Type == TokenType::String)
            {
                // Literais iguais partilham um bloco de dados: o internamento
                // da ao gerador um unico __emux_strN por conteudo.
                const std::uint32_t strGlobalId = ctx.InternString(lit.Value.Text);

                const std::uint32_t addrId = ctx.NewTempId();
                Exir::Instruction addrInst;
                addrInst.Op = Exir::OpCode::Addr;
                addrInst.ResultTy = Exir::Type::MakePointer(
                    Exir::Type::MakeUnsigned(8), ctx.pointerBits);
                addrInst.DstId = addrId;
                addrInst.Operands[0] = Exir::Value::MakeGlobal(strGlobalId, addrInst.ResultTy);
                ctx.Emit(std::move(addrInst));

                return ExprResult{ Exir::Value::MakeTemp(addrId, addrInst.ResultTy), false };
            }

            // Detecta a base do literal numerico (hex 0x, bin 0b, dec)
            const std::string& litText = lit.Value.Text;

            if (auto fraction = NumericLiteral::ParseDecimal(litText))
            {
                return MakeNumericConstant(
                    fraction->first, fraction->second, lit.EvaluatedType, ctx);
            }

            int base = 10;
            std::string_view digits = litText;
            if (litText.size() > 2 && litText[0] == '0')
            {
                if (litText[1] == 'x' || litText[1] == 'X')
                {
                    base = 16;
                    digits = std::string_view(litText).substr(2);
                }
                else if (litText[1] == 'b' || litText[1] == 'B')
                {
                    base = 2;
                    digits = std::string_view(litText).substr(2);
                }
            }

            auto val = BigInt::Parse(std::string(digits), base).value_or(BigInt(0));
            return MakeNumericConstant(val, lit.EvaluatedType, ctx);
        }

        case NodeType::VariableCall:
        {
            auto& varCall = static_cast<VariableCallNode&>(node);
            const std::string name = varCall.Name.Text;

            // Enum e [[const]] escalares chegam com FoldedValue preenchido e
            // sao materializados pelo caminho comum de constante no inicio de
            // GetValue: nao ha memoria a ler.

            // Um bloco/buffer e uma regiao de memoria: para indexacao/GEP o
            // lowering precisa do endereco do primeiro byte como u8*. Isto e
            // interno a memoria; o tipo do frontend continua bN e a copia
            // entre variaveis/parametros e feita pela regiao. Quem precisa do
            // endereco no fonte usa '&' explicitamente.
            if (varCall.EvaluatedType.IsBuffer())
            {
                return ExprResult{ DecayBuffer(varCall, ctx), false };
            }

            // Se for variavel local na stack ou parametro
            if (auto slotOpt = ctx.FindLocalSlot(name); slotOpt.has_value())
            {
                const std::uint32_t slotId = *slotOpt;
                const Type ty = ctx.FindLocalType(name).IsValid() ? ctx.FindLocalType(name) : varCall.EvaluatedType;

                // Arrays continuam a decair para o endereco do primeiro byte
                // (sao valores agregados; os buffers ja foram tratados acima).
                if (ty.IsArray())
                {
                    const std::uint32_t addrId = ctx.NewTempId();
                    Exir::Instruction addrInst;
                    addrInst.Op = Exir::OpCode::Addr;
                    addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
                    addrInst.DstId = addrId;
                    addrInst.Operands[0] = Exir::Value::MakeLocal(
                        slotId, ToExirType(ty));
                    ctx.Emit(std::move(addrInst));

                    return ExprResult{ Exir::Value::MakeTemp(
                        addrId, ToExirPointer(ty, ctx.pointerBits)), false };
                }

                // addr ptr, %local
                const std::uint32_t addrId = ctx.NewTempId();
                Exir::Instruction addrInst;
                addrInst.Op = Exir::OpCode::Addr;
                addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
                addrInst.DstId = addrId;
                addrInst.Operands[0] = Exir::Value::MakeLocal(
                    slotId, ToExirType(ty));
                ctx.Emit(std::move(addrInst));

                // load <T>, %addr
                const std::uint32_t valId = ctx.NewTempId();
                Exir::Instruction loadInst;
                loadInst.Op = Exir::OpCode::Load;
                loadInst.ResultTy = ToExirType(ty);
                loadInst.DstId = valId;
                loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
                ctx.Emit(std::move(loadInst));

                return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(ty)), true };
            }

            // Global
            const std::uint32_t globalId = ctx.FindOrImportGlobal(name).value_or(0);
            const Type ty = varCall.EvaluatedType;

            // Regioes (buffer/array) decai para o endereco: nao ha load.
            if (ty.IsBuffer() || ty.IsArray())
            {
                const std::uint32_t addrId = ctx.NewTempId();
                Exir::Instruction addrInst;
                addrInst.Op = Exir::OpCode::Addr;
                addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
                addrInst.DstId = addrId;
                addrInst.Operands[0] = ctx.MakeGlobalValue(globalId, ty);
                ctx.Emit(std::move(addrInst));

                return ExprResult{ Exir::Value::MakeTemp(
                    addrId, ToExirPointer(ty, ctx.pointerBits)), false };
            }

            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
            addrInst.DstId = addrId;
            addrInst.Operands[0] = ctx.MakeGlobalValue(globalId, ty);
            ctx.Emit(std::move(addrInst));

            const std::uint32_t valId = ctx.NewTempId();
            Exir::Instruction loadInst;
            loadInst.Op = Exir::OpCode::Load;
            loadInst.ResultTy = ToExirType(ty);
            loadInst.DstId = valId;
            loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(loadInst));

            return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(ty)), true };
        }

        case NodeType::Binary:
            return LowerBinary(static_cast<BinaryNode&>(node), ctx);

        case NodeType::Ternary:
            return LowerTernary(static_cast<TernaryNode&>(node), ctx);

        case NodeType::Unary:
            return LowerUnary(static_cast<UnaryNode&>(node), ctx);

        case NodeType::FunctionCall:
            return LowerFunctionCall(static_cast<FunctionCallNode&>(node), ctx);

        case NodeType::Cast:
        {
            auto& castNode = static_cast<CastNode&>(node);
            if (!castNode.Children.empty() && castNode.Children[0])
            {
                auto inner = GetValue(*castNode.Children[0], ctx);

                // Leitura numerica de um bloco ou view: o operando ja decaiu
                // para o endereco, por isso o cast vira um 'load' da largura
                // fisica do alvo. Os limites sao verificados na analise
                // semantica contra o tamanho restante da view.
                if (castNode.Children[0]->EvaluatedType.IsBuffer() &&
                    castNode.EvaluatedType.IsNumeric())
                {
                    const std::uint32_t loadId = ctx.NewTempId();
                    Exir::Instruction loadInst;
                    loadInst.Op = Exir::OpCode::Load;
                    loadInst.ResultTy = ToExirType(castNode.EvaluatedType);
                    loadInst.DstId = loadId;
                    loadInst.Operands[0] = inner.Val;
                    ctx.Emit(std::move(loadInst));

                    return ExprResult{
                        Exir::Value::MakeTemp(loadId, ToExirType(castNode.EvaluatedType)), false };
                }

                // Um 'reinterpret_cast' nao converte valores: copia o padrao
                // de bits, mesmo entre classes numericas diferentes.
                if (castNode.Kind == CastKind::Reinterpret)
                {
                    if (inner.Val.Ty == ToExirType(castNode.EvaluatedType))
                    {
                        return inner;
                    }

                    const std::uint32_t castId = ctx.NewTempId();
                    Exir::Instruction castInst;
                    castInst.Op = Exir::OpCode::BitCast;
                    castInst.ResultTy = ToExirType(castNode.EvaluatedType);
                    castInst.DstId = castId;
                    castInst.Operands[0] = inner.Val;
                    ctx.Emit(std::move(castInst));

                    return ExprResult{
                        Exir::Value::MakeTemp(castId, ToExirType(castNode.EvaluatedType)), false
                    };
                }

                return Coerce(inner, castNode.EvaluatedType, ctx);
            }
            return ExprResult{ Exir::Value::MakeNone(), false };
        }

        case NodeType::Index:
        {
            auto& indexNode = static_cast<IndexNode&>(node);

            // Indexacao por bit explicita: b[indice...tipo] le M bits a partir
            // do bit indice * M. Com M = 8 coincide com a indexacao por bytes.
            if (indexNode.BitType.has_value())
            {
                // O buffer decai para o endereco do primeiro byte (u8*).
                ExprResult baseVal = GetValue(*indexNode.Children[0], ctx);
                auto idxVal = GetValue(*indexNode.Children[1], ctx);
                const Type addrType = Type::MakeUnsigned(ctx.pointerBits);
                idxVal = Coerce(idxVal, addrType, ctx);

                Type bitType = indexNode.EvaluatedType;
                if (!bitType.IsValid()) bitType = Type::MakeUnsigned(8);
                const std::uint32_t width = bitType.Representation().Bits;
                const bool isSigned = bitType.IsSigned();

                // bitOffset = indice * largura (em u64).
                const std::uint32_t bitOffsetId = ctx.NewTempId();
                Exir::Instruction bitOffsetInst;
                bitOffsetInst.Op = Exir::OpCode::Mul;
                bitOffsetInst.ResultTy = ToExirType(addrType);
                bitOffsetInst.DstId = bitOffsetId;
                bitOffsetInst.Operands[0] = idxVal.Val;
                bitOffsetInst.Operands[1] = Exir::Value::MakeConstant(
                    static_cast<std::uint64_t>(width), ToExirType(addrType));
                ctx.Emit(std::move(bitOffsetInst));
                ExprResult bitOffset{
                    Exir::Value::MakeTemp(bitOffsetId, ToExirType(addrType)), false };

                if (width <= 64)
                {
                    // rt_bits_load64(base, bitOffset, width) -> u64
                    const std::uint32_t loadId = ctx.NewTempId();
                    Exir::Instruction callInst;
                    callInst.Op = Exir::OpCode::Call;
                    callInst.ResultTy = Exir::Type::MakeUnsigned(64);
                    callInst.DstId = loadId;
                    callInst.Extra = std::make_unique<Exir::InstructionExtra>();
                    callInst.Extra->Text = "rt_bits_load64";
                    {
                        std::vector<Exir::Value> args;
                        args.push_back(baseVal.Val);
                        args.push_back(bitOffset.Val);
                        args.push_back(Exir::Value::MakeConstant(width, Exir::Type::MakeUnsigned(32)));
                        callInst.Extra->Arguments = std::move(args);
                    }
                    ctx.Emit(std::move(callInst));
                    ExprResult loaded{
                        Exir::Value::MakeTemp(loadId, Exir::Type::MakeUnsigned(64)), false };

                    // Coerce trunca para a largura alvo; o backend estende o
                    // sinal para tipos assinados (EmitIsolate usa sar).
                    return Coerce(loaded, bitType, ctx);
                }

                // Largura acima de 64 bits: regiao de scratch + leitura
                // generica byte a byte.
                const std::uint32_t scratchBytes = (width + 7) / 8;
                const std::uint32_t slotId = ctx.NewRegionLocal(scratchBytes);
                ExprResult scratchAddr =
                    AddressOfLocal(ctx, slotId, bitType);

                // rt_bits_read(scratch, scratchBytes, base, bitOffset, width, sign)
                Exir::Instruction readInst;
                readInst.Op = Exir::OpCode::Call;
                readInst.ResultTy = Exir::Type::MakeVoid();
                readInst.Extra = std::make_unique<Exir::InstructionExtra>();
                readInst.Extra->Text = "rt_bits_read";
                readInst.Extra->Arguments = {
                    scratchAddr.Val,
                    Exir::Value::MakeConstant(
                        scratchBytes, Exir::Type::MakeUnsigned(32)),
                    baseVal.Val,
                    bitOffset.Val,
                    Exir::Value::MakeConstant(width, Exir::Type::MakeUnsigned(32)),
                    Exir::Value::MakeConstant(
                        isSigned ? 1u : 0u, Exir::Type::MakeUnsigned(32))
                };
                ctx.Emit(std::move(readInst));

                // Carrega a regiao como o tipo alvo.
                const std::uint32_t valId = ctx.NewTempId();
                Exir::Instruction loadInst;
                loadInst.Op = Exir::OpCode::Load;
                loadInst.ResultTy = ToExirType(bitType);
                loadInst.DstId = valId;
                loadInst.Operands[0] = scratchAddr.Val;
                ctx.Emit(std::move(loadInst));
                return ExprResult{
                    Exir::Value::MakeTemp(valId, ToExirType(bitType)), true };
            }

            // Um bloco ja decai para o endereco do primeiro byte em contexto
            // de valor; um ponteiro T* e lido e o indice escala por sizeof(T).
            ExprResult baseVal = GetValue(*indexNode.Children[0], ctx);
            auto idxVal = GetValue(*indexNode.Children[1], ctx);

            Type elemType = indexNode.EvaluatedType;
            if (!elemType.IsValid()) elemType = Type::MakeUnsigned(8);

            ExprResult effectiveAddr = EmitGep(
                baseVal,
                idxVal,
                elemType.GetByteSize(),
                Type::MakePointer(elemType, ctx.pointerBits),
                ctx);

            // Um elemento que e ele proprio uma regiao (array/struct) decai para
            // o endereco, tal como um bloco em contexto de valor.
            if (elemType.IsBuffer() || elemType.IsArray())
            {
                return ExprResult{ effectiveAddr.Val, false };
            }

            const std::uint32_t valId = ctx.NewTempId();
            Exir::Instruction loadInst;
            loadInst.Op = Exir::OpCode::Load;
            loadInst.ResultTy = ToExirType(elemType);
            loadInst.DstId = valId;
            loadInst.Operands[0] = effectiveAddr.Val;
            ctx.Emit(std::move(loadInst));

            return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(elemType)), true };
        }

        case NodeType::MemberAccess:
        {
            auto& member = static_cast<MemberAccessNode&>(node);
            ExprResult addr = GetAddress(node, ctx);

            Type fieldTy = member.EvaluatedType;
            if (!fieldTy.IsValid()) fieldTy = Type::MakeUnsigned(8);

            // Um campo que e ele proprio uma regiao (struct/bloco/array) decai para
            // o endereco, tal como um bloco em contexto de valor.
            if (fieldTy.IsBuffer() || fieldTy.IsArray())
            {
                return ExprResult{ addr.Val, false };
            }

            const std::uint32_t valId = ctx.NewTempId();
            Exir::Instruction loadInst;
            loadInst.Op = Exir::OpCode::Load;
            loadInst.ResultTy = ToExirType(fieldTy);
            loadInst.DstId = valId;
            loadInst.Operands[0] = addr.Val;
            ctx.Emit(std::move(loadInst));

            return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(fieldTy)), true };
        }

        default:
            return ExprResult{ Exir::Value::MakeNone(), false };
    }
}

ExprResult GetAddress(Node& node, LoweringContext& ctx)
{
    if (node.GetType() == NodeType::VariableCall)
    {
        auto& varCall = static_cast<VariableCallNode&>(node);
        const std::string name = varCall.Name.Text;

        // Local / parametro
        if (auto slotOpt = ctx.FindLocalSlot(name); slotOpt.has_value())
        {
            const std::uint32_t slotId = *slotOpt;
            const Type ty = ctx.FindLocalType(name).IsValid() ? ctx.FindLocalType(name) : varCall.EvaluatedType;

            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
            addrInst.DstId = addrId;
            addrInst.Operands[0] = Exir::Value::MakeLocal(
                slotId, ToExirType(ty));
            ctx.Emit(std::move(addrInst));

            return ExprResult{ Exir::Value::MakeTemp(
                addrId, ToExirPointer(ty, ctx.pointerBits)), false };
        }

        // Global
        const std::uint32_t globalId = ctx.FindOrImportGlobal(name).value_or(0);
        const Type ty = varCall.EvaluatedType;

        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = ToExirPointer(ty, ctx.pointerBits);
        addrInst.DstId = addrId;
        addrInst.Operands[0] = ctx.MakeGlobalValue(globalId, ty);
        ctx.Emit(std::move(addrInst));

        return ExprResult{ Exir::Value::MakeTemp(
            addrId, ToExirPointer(ty, ctx.pointerBits)), false };
    }

    if (node.GetType() == NodeType::Cast)
    {
        // O endereco de um cast de buffer (para ponteiro ou tipo numerico) e o
        // endereco do operando: um buffer decai para o endereco do primeiro
        // byte em contexto de valor.
        auto& cast = static_cast<CastNode&>(node);
        return GetValue(*cast.Children[0], ctx);
    }

    if (node.GetType() == NodeType::MemberAccess)
    {
        auto& member = static_cast<MemberAccessNode&>(node);
        // Se o receptor do membro e um ponteiro (ex.: 'p.x' com p : Base*),
        // o valor de p ja e o endereco da struct; senao (ex.: 's.x' com s : Base),
        // obtemos o endereco da variavel local/global.
        ExprResult baseAddr = member.Children[0]->EvaluatedType.IsPointer()
            ? GetValue(*member.Children[0], ctx)
            : GetAddress(*member.Children[0], ctx);

        if (member.FieldOffsetBytes != 0)
        {
            const Type addrType = Type::MakeUnsigned(ctx.pointerBits);
            ExprResult offset = ExprResult{
                Exir::Value::MakeConstant(
                    member.FieldOffsetBytes, ToExirType(addrType)), false
            };
            // O offset de um campo ja vem em bytes: escala 1, nao sizeof(campo).
            baseAddr = EmitGep(
                baseAddr,
                offset,
                1,
                Type::MakePointer(member.EvaluatedType, ctx.pointerBits),
                ctx);
        }

        return baseAddr;
    }

    // Fallback: avalia a expressao normalmente
    return GetValue(node, ctx);
}

} // namespace ExpressionLowering

} // namespace Emux
