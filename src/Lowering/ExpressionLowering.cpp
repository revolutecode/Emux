#include "Emux/Lowering/ExpressionLowering.hpp"
#include "Emux/Compiler/AST/BinaryNode.hpp"
#include "Emux/Compiler/AST/CastNode.hpp"
#include "Emux/Compiler/AST/ConcurrencyNode.hpp"
#include "Emux/Compiler/AST/FunctionCallNode.hpp"
#include "Emux/Compiler/AST/IRNode.hpp"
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
        if (childNode.GetType() == NodeType::MemberAccess ||
            childNode.GetType() == NodeType::Index)
        {
            return GetAddress(childNode, ctx);
        }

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

        const std::uint32_t addrId = ctx.NewTempId();
        const Exir::Type ptrTy = Exir::Type::MakePointer(
            Exir::Type::MakeUnsigned(8), ctx.pointerBits);
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = ptrTy;
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeLocal(
            slotId, Exir::Type::MakeUnsigned(8));
        ctx.Emit(std::move(addrInst));
        const Exir::Value addr = Exir::Value::MakeTemp(addrId, ptrTy);

        Exir::Instruction store;
        store.Op = Exir::OpCode::Store;
        store.ResultTy = storage.Ty;
        store.Operands[0] = storage;
        store.Operands[1] = addr;
        ctx.Emit(std::move(store));

        return ExprResult{ addr, false };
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

namespace
{

struct ThreadSpawnArg
{
    Exir::Value Val;
    Exir::Type IrTy;
    std::uint32_t Offset = 0;
    bool ByPointer = false;
    std::uint32_t DataOffset = 0;
    std::uint32_t Bytes = 0;
};

// Endereco base + offset em bytes (escala 1), para o layout do estado.
Exir::Value EmitByteOffsetAddr(
    const Exir::Value& base,
    std::uint32_t offset,
    const Exir::Type& usizeTy,
    const Exir::Type& ptrTy,
    LoweringContext& ctx
)
{
    const std::uint32_t gepId = ctx.NewTempId();
    Exir::Instruction gep;
    gep.Op = Exir::OpCode::Gep;
    gep.ResultTy = ptrTy;
    gep.DstId = gepId;
    gep.Operands[0] = base;
    gep.Operands[1] = Exir::Value::MakeConstant(offset, usizeTy);
    gep.Operands[2] = Exir::Value::MakeConstant(1, usizeTy);
    ctx.Emit(std::move(gep));
    return Exir::Value::MakeTemp(gepId, ptrTy);
}

} // namespace

ExprResult LowerThreadSpawn(const ConcurrencyNode& node, LoweringContext& ctx)
{
    if (node.Children.empty() || !node.Children[0])
    {
        return ExprResult{ Exir::Value::MakeNone(), false };
    }

    auto* callNode = dynamic_cast<FunctionCallNode*>(node.Children[0].get());
    if (!callNode)
    {
        return ExprResult{ Exir::Value::MakeNone(), false };
    }

    const std::string calleeName =
        LoweringContext::ReplaceDoublePoints(callNode->Name.Text);

    const FunctionSignature* signature = nullptr;
    for (const std::string& key : { callNode->Name.Text, calleeName })
    {
        if (auto it = ctx.functionSignatures.find(key);
            it != ctx.functionSignatures.end())
        {
            signature = it->second;
            break;
        }
    }

    std::string callee = calleeName;
    if (auto it = ctx.importSymbols.find(callNode->Name.Text);
        it != ctx.importSymbols.end())
    {
        callee = it->second;
    }
    else if (auto it2 = ctx.importSymbols.find(calleeName);
             it2 != ctx.importSymbols.end())
    {
        callee = it2->second;
    }

    const std::uint32_t ptrBits = ctx.pointerBits;
    const std::uint32_t ptrBytes = ptrBits / 8;

    // Detecta chamada indireta via ponteiro de funcao.
    bool isPtrCall = false;
    Type fpTy;
    if (callNode->IsIndirectCall && callNode->CalleeBase)
    {
        fpTy = callNode->CalleeBase->EvaluatedType;
        if (fpTy.IsFunctionPointer()) isPtrCall = true;
    }
    else if (!callNode->Name.Text.empty())
    {
        // First, check if the name refers to a local variable with function pointer type.
        if (ctx.FindLocalSlot(callNode->Name.Text).has_value())
        {
            fpTy = ctx.FindLocalType(callNode->Name.Text);
            if (fpTy.IsValid() && fpTy.IsFunctionPointer())
            {
                isPtrCall = true;
            }
        }

        // Fall back to global/type lookup if local check didn't find a function pointer.
        if (!isPtrCall)
        {
            std::optional<Type> fpTyOpt = ctx.LookupType(callNode->Name.Text);
            if (fpTyOpt.has_value() && fpTyOpt->IsFunctionPointer())
            {
                fpTy = *fpTyOpt;
                isPtrCall = true;
            }
        }
    }

    const Type returnType = isPtrCall
        ? (fpTy.SubType && fpTy.SubType->IsValid() ? *fpTy.SubType : Type::MakeVoid())
        : callNode->EvaluatedType;
    if (!returnType.IsValid() || returnType.IsVoid())
    {
        return ExprResult{ Exir::Value::MakeNone(), false };
    }
    const Exir::Type usizeTy = Exir::Type::MakeUnsigned(ptrBits);
    const Exir::Type ptrTy = Exir::Type::MakePointer(
        Exir::Type::MakeUnsigned(8), ptrBits);

    const bool aggregateRet = IsAggregateValue(returnType);
    const bool hiddenRet = AbiUsesPointer(returnType, ptrBits);
    const bool carrierRet = aggregateRet && !hiddenRet;
    const Type retCarrier = StructCarrier(ptrBits);
    const Exir::Type retIrTy = ToExirType(returnType);
    const Exir::Type carrierIrTy = ToExirType(retCarrier);
    if (!hiddenRet && !carrierRet && !retIrTy.IsValid())
    {
        throw std::runtime_error("thread spawn: invalid return type.");
    }

    // Layout do estado:
    //   [0] handle da thread
    //   [1] resultado inline (escalar/ponteiro <= palavra) ou ponteiro para a
    //       area de resultado no proprio bloco
    //   depois N slots de 8 bytes para os argumentos, seguidos da area de
    //   dados (copias byval dos agregados/escalares largos e resultado).
    const std::uint32_t slotBase = ((2u * ptrBytes) + 7u) & ~std::uint32_t{ 7 };
    const std::uint32_t argCount =
        static_cast<std::uint32_t>(callNode->Children.size());
    // Chamadas indiretas reservam um slot extra no estado para o ponteiro da
    // funcao, capturado no contexto do chamador.
    const std::uint32_t calleeSlotOffset = slotBase + argCount * 8u;
    const std::uint32_t extraSlots = isPtrCall ? 1u : 0u;
    std::uint32_t dataOffset =
        (slotBase + (argCount + extraSlots) * 8u + 7u) & ~std::uint32_t{ 7 };
    std::vector<ThreadSpawnArg> spawnArgs;
    spawnArgs.reserve(callNode->Children.size());

    for (std::size_t i = 0; i < callNode->Children.size(); ++i)
    {
        Node* argNode = callNode->Children[i].get();
        if (!argNode)
        {
            throw std::runtime_error("thread spawn: missing argument.");
        }

        Type paramTy = argNode->EvaluatedType;
        if (signature && i < signature->ParameterTypes.size())
        {
            paramTy = signature->ParameterTypes[i];
        }
        else if (isPtrCall && i < fpTy.ParamTypes.size())
        {
            paramTy = fpTy.ParamTypes[i];
        }
        if (!paramTy.IsValid())
        {
            throw std::runtime_error("thread spawn: invalid argument type.");
        }

        ThreadSpawnArg arg;
        arg.Offset = slotBase + static_cast<std::uint32_t>(i) * 8u;

        ExprResult val = GetValue(*argNode, ctx);
        if (IsAggregateValue(paramTy))
        {
            if (AggregateUsesPointer(paramTy, ptrBits))
            {
                // GetValue de um agregado ja e o endereco da regiao de origem;
                // a copia para o estado acontece depois da alocacao.
                arg.ByPointer = true;
                arg.Bytes = paramTy.GetByteSize();
                arg.IrTy = ptrTy;
                arg.Val = val.Val;
            }
            else
            {
                // Struct pequena viaja no carrier inteiro (tal como na chamada
                // normal); o slot guarda os bytes crus nesse carrier.
                const Type carrierTy =
                    Type::MakeUnsigned(paramTy.GetByteSize() * 8);
                ExprResult carrier = LoadStructCarrier(val.Val, paramTy, ctx);
                arg.IrTy = ToExirType(carrierTy);
                arg.Val = carrier.Val;
            }
        }
        else if (AbiUsesPointer(paramTy, ptrBits))
        {
            if (val.Val.Ty != ToExirType(paramTy))
            {
                val = Coerce(val, paramTy, ctx);
            }
            ExprResult addr = AddressOfValue(val, ctx);
            arg.ByPointer = true;
            arg.Bytes = paramTy.GetByteSize();
            arg.IrTy = ptrTy;
            arg.Val = addr.Val;
        }
        else
        {
            if (signature && i < signature->ParameterTypes.size() &&
                NeedsArgumentConversion(FromExirType(val.Val.Ty), paramTy))
            {
                val = Coerce(val, paramTy, ctx);
            }

            const Exir::Type irTy = ToExirType(paramTy);
            if (!irTy.IsValid())
            {
                throw std::runtime_error("thread spawn: invalid argument type.");
            }
            arg.IrTy = irTy;
            arg.Val = val.Val;
        }

        if (arg.ByPointer)
        {
            dataOffset = (dataOffset + 7u) & ~std::uint32_t{ 7 };
            arg.DataOffset = dataOffset;
            const std::uint32_t bytes = arg.Bytes > 0 ? arg.Bytes : 1u;
            dataOffset += (bytes + 7u) & ~std::uint32_t{ 7 };
        }

        spawnArgs.push_back(std::move(arg));
    }

    std::uint32_t resultOffset = 0;
    if (hiddenRet)
    {
        dataOffset = (dataOffset + 7u) & ~std::uint32_t{ 7 };
        resultOffset = dataOffset;
        const std::uint32_t resultBytes =
            returnType.GetByteSize() > 0 ? returnType.GetByteSize() : 1u;
        dataOffset += (resultBytes + 7u) & ~std::uint32_t{ 7 };
    }
    const std::uint32_t stateBytes = dataOffset;

    // 1. Aloca o estado do future (header + argumentos) com memoria zerada.
    const std::uint32_t allocId = ctx.NewTempId();
    Exir::Instruction allocInst;
    allocInst.Op = Exir::OpCode::Call;
    allocInst.ResultTy = ptrTy;
    allocInst.DstId = allocId;
    allocInst.Extra = std::make_unique<Exir::InstructionExtra>();
    allocInst.Extra->Text = "__emux_future_alloc";
    allocInst.Extra->Arguments.push_back(
        Exir::Value::MakeConstant(stateBytes, usizeTy));
    ctx.Emit(std::move(allocInst));
    const Exir::Value statePtr = Exir::Value::MakeTemp(allocId, ptrTy);

    // 2. Guarda os argumentos no estado antes de lancar a thread. Os
    // argumentos byval sao copiados para a area de dados do estado; o slot
    // guarda apenas o ponteiro para essa copia.
    for (const ThreadSpawnArg& arg : spawnArgs)
    {
        const Exir::Value addr = EmitByteOffsetAddr(
            statePtr, arg.Offset, usizeTy, ptrTy, ctx);
        if (arg.ByPointer)
        {
            const Exir::Value dataAddr = EmitByteOffsetAddr(
                statePtr, arg.DataOffset, usizeTy, ptrTy, ctx);
            EmitRegionCopy(ctx, dataAddr, arg.Val, arg.Bytes);

            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = arg.IrTy;
            storeInst.Operands[0] = dataAddr;
            storeInst.Operands[1] = addr;
            ctx.Emit(std::move(storeInst));
        }
        else
        {
            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = arg.IrTy;
            storeInst.Operands[0] = arg.Val;
            storeInst.Operands[1] = addr;
            ctx.Emit(std::move(storeInst));
        }
    }

    // 2b. Para chamadas indiretas, captura o ponteiro da funcao no contexto do
    // chamador (antes de trocar para o thunk, onde os slots locais sao outros)
    // e guarda-o no estado da thread.
    if (isPtrCall)
    {
        Exir::Value callerCalleePtr;

        if (!callNode->Name.Text.empty())
        {
            std::optional<std::uint32_t> slotOpt =
                ctx.FindLocalSlot(callNode->Name.Text);
            if (slotOpt.has_value())
            {
                const std::uint32_t slotId = *slotOpt;
                const Type ty = ctx.FindLocalType(callNode->Name.Text).IsValid()
                    ? ctx.FindLocalType(callNode->Name.Text)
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

                callerCalleePtr = Exir::Value::MakeTemp(
                    valId, loadInst.ResultTy);
            }
            else
            {
                const std::uint32_t globalId =
                    ctx.FindOrImportGlobal(callNode->Name.Text).value_or(0);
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

                callerCalleePtr = Exir::Value::MakeTemp(
                    valId, loadInst.ResultTy);
            }
        }
        else if (callNode->IsIndirectCall && callNode->CalleeBase)
        {
            ExprResult calleeVal = GetValue(*callNode->CalleeBase, ctx);
            callerCalleePtr = calleeVal.Val;
        }

        const Exir::Value calleeAddr = EmitByteOffsetAddr(
            statePtr, calleeSlotOffset, usizeTy, ptrTy, ctx);
        Exir::Instruction storeCallee;
        storeCallee.Op = Exir::OpCode::Store;
        storeCallee.ResultTy = callerCalleePtr.Ty;
        storeCallee.Operands[0] = callerCalleePtr;
        storeCallee.Operands[1] = calleeAddr;
        ctx.Emit(std::move(storeCallee));
    }

    // 3. Gera o thunk que a thread executa: carrega os argumentos do estado,
    // chama a funcao alvo, guarda o resultado em state[1] e devolve 0.
    const std::string modulePart = ctx.CurrentModule && !ctx.CurrentModule->Name.empty()
        ? LoweringContext::ReplaceDoublePoints(ctx.CurrentModule->Name)
        : std::string("module");
    const std::string thunkName = "__emux_thread_thunk_" + modulePart + "_" +
        std::to_string(ctx.threadThunkCounter++);

    auto thunk = std::make_unique<Exir::Function>();
    thunk->Name = thunkName;
    thunk->ReturnType = Exir::Type::MakeUnsigned(32);
    thunk->Convention = Abi::Stdcall;
    thunk->IsExported = false;

    Exir::LocalSlot stateSlot;
    stateSlot.Id = 0;
    stateSlot.Name = "state";
    stateSlot.Ty = ptrTy;
    stateSlot.ByteSize = ptrBytes;
    thunk->Locals.push_back(std::move(stateSlot));

    Exir::Parameter stateParam;
    stateParam.Name = "state";
    stateParam.Ty = ptrTy;
    thunk->Parameters.push_back(std::move(stateParam));

    Exir::Function* savedFunction = ctx.CurrentFunction;
    Exir::BasicBlock* savedBlock = ctx.CurrentBlock;
    const std::uint32_t savedTemp = ctx.tempCounter;
    const std::uint32_t savedBlockCounter = ctx.blockCounter;
    const std::uint32_t savedLocalCounter = ctx.localCounter;

    ctx.CurrentFunction = thunk.get();
    ctx.CurrentBlock = nullptr;
    ctx.tempCounter = 0;
    ctx.blockCounter = 0;
    ctx.localCounter = 1;

    Exir::BasicBlock* entry = ctx.CreateBlock("entry");
    ctx.SetInsertPoint(entry);

    // Carrega o ponteiro de estado do slot do parametro.
    const Exir::Type stateAddrTy =
        Exir::Type::MakePointer(ptrTy, ptrBits);
    const std::uint32_t stateAddrId = ctx.NewTempId();
    Exir::Instruction stateAddrInst;
    stateAddrInst.Op = Exir::OpCode::Addr;
    stateAddrInst.ResultTy = stateAddrTy;
    stateAddrInst.DstId = stateAddrId;
    stateAddrInst.Operands[0] = Exir::Value::MakeLocal(0, ptrTy);
    ctx.Emit(std::move(stateAddrInst));

    const std::uint32_t stateLoadId = ctx.NewTempId();
    Exir::Instruction stateLoadInst;
    stateLoadInst.Op = Exir::OpCode::Load;
    stateLoadInst.ResultTy = ptrTy;
    stateLoadInst.DstId = stateLoadId;
    stateLoadInst.Operands[0] =
        Exir::Value::MakeTemp(stateAddrId, stateAddrTy);
    ctx.Emit(std::move(stateLoadInst));
    const Exir::Value thunkStatePtr =
        Exir::Value::MakeTemp(stateLoadId, ptrTy);

    // Carrega cada argumento do seu slot no estado.
    std::vector<Exir::Value> callArgs;
    callArgs.reserve(spawnArgs.size());
    for (const ThreadSpawnArg& arg : spawnArgs)
    {
        const Exir::Value addr = EmitByteOffsetAddr(
            thunkStatePtr, arg.Offset, usizeTy, ptrTy, ctx);
        const std::uint32_t loadId = ctx.NewTempId();
        Exir::Instruction loadInst;
        loadInst.Op = Exir::OpCode::Load;
        loadInst.ResultTy = arg.IrTy;
        loadInst.DstId = loadId;
        loadInst.Operands[0] = addr;
        ctx.Emit(std::move(loadInst));
        callArgs.push_back(Exir::Value::MakeTemp(loadId, arg.IrTy));
    }

    // Retorno oculto (ABI C): o alvo recebe o ponteiro como 1o argumento
    // (rcx em Win64, rdi em SysV, [esp+4] em i386), escreve na area de
    // resultado do estado e devolve o mesmo ponteiro em rax.
    Exir::Value hiddenResultPtr;
    if (hiddenRet)
    {
        hiddenResultPtr = EmitByteOffsetAddr(
            thunkStatePtr, resultOffset, usizeTy, ptrTy, ctx);
        callArgs.insert(callArgs.begin(), hiddenResultPtr);
    }

    const Exir::Type targetResultTy = hiddenRet
        ? ptrTy
        : (carrierRet ? carrierIrTy : retIrTy);
    const std::uint32_t targetCallId = ctx.NewTempId();
    Exir::Instruction targetCall;
    targetCall.ResultTy = targetResultTy;
    targetCall.DstId = targetCallId;
    targetCall.ResultTy = targetResultTy;
    targetCall.DstId = targetCallId;

    if (isPtrCall)
    {
        // Carrega o ponteiro da funcao capturado no chamador a partir do estado
        // da thread (nao pode ser resolvido aqui: os slots locais do thunk sao
        // outros).
        const Exir::Value calleeAddr = EmitByteOffsetAddr(
            thunkStatePtr, calleeSlotOffset, usizeTy, ptrTy, ctx);
        const std::uint32_t calleeLoadId = ctx.NewTempId();
        Exir::Instruction calleeLoad;
        calleeLoad.Op = Exir::OpCode::Load;
        calleeLoad.ResultTy = Exir::Type::MakePointer(
            Exir::Type::MakeVoid(), ctx.pointerBits);
        calleeLoad.DstId = calleeLoadId;
        calleeLoad.Operands[0] = calleeAddr;
        ctx.Emit(std::move(calleeLoad));

        targetCall.Op = Exir::OpCode::CallPtr;
        targetCall.Operands[0] = Exir::Value::MakeTemp(
            calleeLoadId, calleeLoad.ResultTy);
        targetCall.Extra = std::make_unique<Exir::InstructionExtra>();
        targetCall.Extra->Arguments = std::move(callArgs);
        // Nao insere em calledFunctions: o alvo e um valor em tempo de execucao.
    }
    else
    {
        // Chamada direta por nome: comportamento existente.
        targetCall.Op = Exir::OpCode::Call;
        targetCall.Extra = std::make_unique<Exir::InstructionExtra>();
        targetCall.Extra->Text = callee;
        targetCall.Extra->Arguments = std::move(callArgs);
        targetCall.Extra->CallConv =
            signature ? signature->CallingConvention : Abi::Cdecl;
        ctx.calledFunctions.insert(callee);
    }

    ctx.Emit(std::move(targetCall));

    // state[1] = resultado (inline) ou ponteiro para o resultado (indireto).
    const Exir::Value resultAddr = EmitByteOffsetAddr(
        thunkStatePtr, ptrBytes, usizeTy, ptrTy, ctx);
    Exir::Instruction resultStore;
    resultStore.Op = Exir::OpCode::Store;
    resultStore.ResultTy = hiddenRet ? ptrTy : targetResultTy;
    resultStore.Operands[0] = hiddenRet
        ? hiddenResultPtr
        : Exir::Value::MakeTemp(targetCallId, targetResultTy);
    resultStore.Operands[1] = resultAddr;
    ctx.Emit(std::move(resultStore));

    Exir::Instruction retInst;
    retInst.Op = Exir::OpCode::Ret;
    retInst.ResultTy = Exir::Type::MakeUnsigned(32);
    retInst.Operands[0] =
        Exir::Value::MakeConstant(0, retInst.ResultTy);
    ctx.Emit(std::move(retInst));

    ctx.CurrentFunction = savedFunction;
    ctx.CurrentBlock = savedBlock;
    ctx.tempCounter = savedTemp;
    ctx.blockCounter = savedBlockCounter;
    ctx.localCounter = savedLocalCounter;

    ctx.CurrentModule->Functions.push_back(std::move(thunk));

    // 4. Obtem o endereco do thunk (Addr por simbolo) e lanca a thread.
    const Exir::Type thunkPtrTy = Exir::Type::MakePointer(
        Exir::Type::MakeVoid(), ptrBits);
    const std::uint32_t thunkAddrId = ctx.NewTempId();
    Exir::Instruction thunkAddrInst;
    thunkAddrInst.Op = Exir::OpCode::Addr;
    thunkAddrInst.ResultTy = thunkPtrTy;
    thunkAddrInst.DstId = thunkAddrId;
    thunkAddrInst.Operands[0] = Exir::Value::MakeNone();
    thunkAddrInst.Extra = std::make_unique<Exir::InstructionExtra>();
    thunkAddrInst.Extra->Text = thunkName;
    ctx.Emit(std::move(thunkAddrInst));
    const Exir::Value thunkPtr =
        Exir::Value::MakeTemp(thunkAddrId, thunkPtrTy);

    const Exir::Type futureTy = Exir::Type::MakePointer(retIrTy, ptrBits);
    const std::uint32_t createId = ctx.NewTempId();
    Exir::Instruction createInst;
    createInst.Op = Exir::OpCode::Call;
    createInst.ResultTy = futureTy;
    createInst.DstId = createId;
    createInst.Extra = std::make_unique<Exir::InstructionExtra>();
    createInst.Extra->Text = "__emux_thread_create";
    createInst.Extra->Arguments.push_back(thunkPtr);
    createInst.Extra->Arguments.push_back(statePtr);
    ctx.Emit(std::move(createInst));

    return ExprResult{
        Exir::Value::MakeTemp(createId, futureTy), false };
}

ExprResult LowerFunctionCall(FunctionCallNode& node, LoweringContext& ctx)
{
    // Metodo builtin de atomic<T>: .exchange() ou .cas().
    // O receiver e um atomic<T>; o lowering emite AtomicLoad/AtomicStore/
    // AtomicExchange/AtomicCas diretamente, sem chamar funcao de runtime.
    if (node.IsAtomicMethod && node.CalleeBase)
    {
        auto* member = static_cast<MemberAccessNode*>(node.CalleeBase.get());
        if (!member || member->Children.empty())
        {
            return ExprResult{ Exir::Value::MakeNone(), false };
        }

        // Obtem o endereco do atomic<T> (receiver).
        ExprResult receiverAddr = GetAddress(*member->Children[0], ctx);
        if (receiverAddr.Val.Kind == Exir::ValueKind::None)
        {
            return ExprResult{ Exir::Value::MakeNone(), false };
        }

        const Type receiverType = member->Children[0]->EvaluatedType;
        if (!receiverType.IsAtomic() || !receiverType.SubType ||
            !receiverType.SubType->IsValid())
        {
            return ExprResult{ Exir::Value::MakeNone(), false };
        }
        const Type atomicValueType = *receiverType.SubType;
        const Exir::Type valueTy = ToExirType(atomicValueType);

        if (node.AtomicMethodKind == AtomicMethod::Exchange)
        {
            // atomic<T>.exchange(novo) -> retorna o valor antigo (T).
            // AtomicExchange(ptr, novo) -> antigo: uma unica leitura-escrita
            // atomica (XCHG no x86/x64, ou ciclo CMPXCHG8B para 8 bytes em x86).
            const std::uint32_t exchangeId = ctx.NewTempId();
            Exir::Instruction exchangeInst;
            exchangeInst.Op = Exir::OpCode::AtomicExchange;
            exchangeInst.ResultTy = valueTy;
            exchangeInst.DstId = exchangeId;
            exchangeInst.Operands[0] = receiverAddr.Val;
            ExprResult newVal = Coerce(GetValue(*node.Children[0], ctx), atomicValueType, ctx);
            exchangeInst.Operands[1] = newVal.Val;
            ctx.Emit(std::move(exchangeInst));

            return ExprResult{
                Exir::Value::MakeTemp(exchangeId, valueTy), false };
        }
        else if (node.AtomicMethodKind == AtomicMethod::Cas)
        {
            // atomic<T>.cas(esperado, novo) -> u1.
            // AtomicCas(ptr, expected, desired) -> u1
            const std::uint32_t casId = ctx.NewTempId();
            Exir::Instruction casInst;
            casInst.Op = Exir::OpCode::AtomicCas;
            casInst.ResultTy = Exir::Type::MakeUnsigned(1);
            casInst.DstId = casId;
            casInst.Operands[0] = receiverAddr.Val;
            ExprResult expectedVal = Coerce(GetValue(*node.Children[0], ctx), atomicValueType, ctx);
            ExprResult desiredVal = Coerce(GetValue(*node.Children[1], ctx), atomicValueType, ctx);
            casInst.Operands[1] = expectedVal.Val;
            casInst.Operands[2] = desiredVal.Val;
            ctx.Emit(std::move(casInst));

            return ExprResult{
                Exir::Value::MakeTemp(casId, Exir::Type::MakeUnsigned(1)), false };
        }

        return ExprResult{ Exir::Value::MakeNone(), false };
    }

    // Metodo builtin de future<T>: .join() ou .try_join().
    // O receiver e um future<T>; o lowering emite Call para runtime helper.
    if (node.IsFutureMethod && node.CalleeBase)
    {
        auto* member = static_cast<MemberAccessNode*>(node.CalleeBase.get());
        if (!member || member->Children.empty())
        {
            return ExprResult{ Exir::Value::MakeNone(), false };
        }

        // Obtem o endereco/valor do future<T> (receiver).
        ExprResult receiverVal = GetValue(*member->Children[0], ctx);
        if (receiverVal.Val.Kind == Exir::ValueKind::None)
        {
            return ExprResult{ Exir::Value::MakeNone(), false };
        }

        const Type receiverType = member->Children[0]->EvaluatedType;
        if (!receiverType.IsFuture() || !receiverType.SubType ||
            !receiverType.SubType->IsValid())
        {
            return ExprResult{ Exir::Value::MakeNone(), false };
        }
        const Type futureValueType = *receiverType.SubType;
        const Exir::Type valueTy = ToExirType(futureValueType);
        const std::uint32_t ptrBits = ctx.pointerBits;
        const Exir::Type usizeTy = Exir::Type::MakeUnsigned(ptrBits);
        const Type u8PtrType =
            Type::MakePointer(Type::MakeUnsigned(8), ptrBits);
        const Exir::Type u8PtrIrTy = ToExirType(u8PtrType);
        const bool aggregateRet = IsAggregateValue(futureValueType);
        const bool hiddenRet = AbiUsesPointer(futureValueType, ptrBits);
        const bool carrierRet = aggregateRet && !hiddenRet;
        const Type retCarrier = StructCarrier(ptrBits);
        const Exir::Type carrierIrTy = ToExirType(retCarrier);

        auto emitFutureFree = [&]()
        {
            Exir::Instruction freeInst;
            freeInst.Op = Exir::OpCode::Call;
            freeInst.ResultTy = Exir::Type::MakeVoid();
            freeInst.Extra = std::make_unique<Exir::InstructionExtra>();
            freeInst.Extra->Text = "__emux_future_free";
            freeInst.Extra->Arguments.push_back(receiverVal.Val);
            ctx.Emit(std::move(freeInst));
        };

        if (node.FutureMethodKind == FutureMethod::Join)
        {
            // future<T>.join() -> T
            // __emux_future_join devolve o valor inline ou o ponteiro para a
            // area de resultado. O estado e libertado depois de o resultado
            // ser copiado/carregado para o chamador.
            const Exir::Type joinResTy = hiddenRet
                ? usizeTy
                : (carrierRet ? carrierIrTy : valueTy);
            const std::uint32_t joinId = ctx.NewTempId();
            Exir::Instruction joinInst;
            joinInst.Op = Exir::OpCode::Call;
            joinInst.ResultTy = joinResTy;
            joinInst.DstId = joinId;
            joinInst.Extra = std::make_unique<Exir::InstructionExtra>();
            joinInst.Extra->Text = "__emux_future_join";
            joinInst.Extra->Arguments.push_back(receiverVal.Val);
            ctx.Emit(std::move(joinInst));

            if (hiddenRet)
            {
                // O resultado vive numa area do estado; obtem o ponteiro e
                // traz os bytes/valor para storage do chamador antes de
                // libertar o estado.
                ExprResult raw{ Exir::Value::MakeTemp(joinId, joinResTy), false };
                ExprResult resultPtr = Coerce(raw, u8PtrType, ctx);

                if (aggregateRet)
                {
                    const std::uint32_t bytes =
                        futureValueType.GetByteSize() > 0
                            ? futureValueType.GetByteSize()
                            : 1u;
                    const std::uint32_t regionSlot = ctx.NewRegionLocal(bytes);
                    ExprResult regionAddr = AddressOfLocal(
                        ctx, regionSlot, Type::MakeUnsigned(8));
                    EmitRegionCopy(
                        ctx, regionAddr.Val, resultPtr.Val, bytes);
                    emitFutureFree();
                    return regionAddr;
                }

                if (!valueTy.IsValid())
                {
                    throw std::runtime_error(
                        "future.join(): invalid wide result type.");
                }
                const std::uint32_t valId = ctx.NewTempId();
                Exir::Instruction loadInst;
                loadInst.Op = Exir::OpCode::Load;
                loadInst.ResultTy = valueTy;
                loadInst.DstId = valId;
                loadInst.Operands[0] = resultPtr.Val;
                ctx.Emit(std::move(loadInst));
                emitFutureFree();
                return ExprResult{
                    Exir::Value::MakeTemp(valId, valueTy), false };
            }

            emitFutureFree();

            if (carrierRet)
            {
                // Struct pequena: o resultado chegou como carrier num slot do
                // chamador; o endereco desse slot e a regiao devolvida.
                const std::uint32_t addrId = ctx.NewTempId();
                Exir::Instruction addrInst;
                addrInst.Op = Exir::OpCode::Addr;
                addrInst.ResultTy = u8PtrIrTy;
                addrInst.DstId = addrId;
                addrInst.Operands[0] =
                    Exir::Value::MakeTemp(joinId, carrierIrTy);
                ctx.Emit(std::move(addrInst));
                return ExprResult{
                    Exir::Value::MakeTemp(addrId, u8PtrIrTy), false };
            }

            return ExprResult{
                Exir::Value::MakeTemp(joinId, valueTy), false };
        }
        else if (node.FutureMethodKind == FutureMethod::TryJoin)
        {
            // future<T>.try_join(timeout) -> u1
            // Chama __emux_future_try_join(future_handle, timeout) -> u1
            const std::uint32_t tryJoinId = ctx.NewTempId();
            Exir::Instruction tryJoinInst;
            tryJoinInst.Op = Exir::OpCode::Call;
            tryJoinInst.ResultTy = Exir::Type::MakeUnsigned(1);
            tryJoinInst.DstId = tryJoinId;
            tryJoinInst.Extra = std::make_unique<Exir::InstructionExtra>();
            tryJoinInst.Extra->Text = "__emux_future_try_join";
            {
                std::vector<Exir::Value> args;
                args.push_back(receiverVal.Val);
                ExprResult timeoutVal = GetValue(*node.Children[0], ctx);
                args.push_back(timeoutVal.Val);
                tryJoinInst.Extra->Arguments = std::move(args);
            }
            ctx.Emit(std::move(tryJoinInst));

            return ExprResult{
                Exir::Value::MakeTemp(tryJoinId, Exir::Type::MakeUnsigned(1)), false };
        }

        return ExprResult{ Exir::Value::MakeNone(), false };
    }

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
    const bool isHomogeneousVariadic =
        signature && signature->VariadicElementType.has_value() &&
        !signature->ParameterTypes.empty();
    const std::size_t fixedArgCount = isHomogeneousVariadic
        ? signature->ParameterTypes.size() - 1
        : node.Children.size();

    for (std::size_t i = 0; i < fixedArgCount && i < node.Children.size(); ++i)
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
        else if (signature && signature->IsVariadic)
        {
            // Promocoes padrao de argumentos variadicos em C:
            //   float (f32) -> double (f64)
            //   inteiros < 32 bits -> i32 (com sinal) ou u32 (sem sinal)
            const Type actualTy = FromExirType(arg.Val.Ty);
            if (actualTy.IsFloat() && actualTy.Bits < 64)
            {
                const std::uint32_t convId = ctx.NewTempId();
                Exir::Instruction convInst;
                convInst.Op = Exir::OpCode::Conv;
                convInst.ResultTy = Exir::Type::MakeFloat(64);
                convInst.DstId = convId;
                convInst.Operands[0] = arg.Val;
                ctx.Emit(std::move(convInst));
                arg = ExprResult{ Exir::Value::MakeTemp(convId, Exir::Type::MakeFloat(64)), false };
            }
            else if (actualTy.IsInteger() && actualTy.Bits < 32)
            {
                arg = Coerce(
                    arg,
                    actualTy.IsSigned() ? Type::MakeSigned(32) : Type::MakeUnsigned(32),
                    ctx);
            }
        }

        args.push_back(arg.Val);
    }

    // Variadica homogenea T[...]: materializa os argumentos extras numa regiao
    // contigua na stack do chamador e passa (ptr, length).
    if (isHomogeneousVariadic)
    {
        const Type& elemTy = *signature->VariadicElementType;
        const std::uint32_t elemBytes = elemTy.GetByteSize() > 0 ? elemTy.GetByteSize() : 1u;
        const std::size_t varCount = node.Children.size() > fixedArgCount
            ? node.Children.size() - fixedArgCount
            : 0;
        const Exir::Type elemPtrTy = ToExirPointer(elemTy, ctx.pointerBits);
        const Exir::Type lenTy = Exir::Type::MakeUnsigned(64);

        if (varCount == 0)
        {
            args.push_back(Exir::Value::MakeConstant(0, elemPtrTy));
            args.push_back(Exir::Value::MakeConstant(0, lenTy));
        }
        else
        {
            const std::uint32_t regionSlot =
                ctx.NewRegionLocal(static_cast<std::uint32_t>(varCount) * elemBytes);
            const std::uint32_t addrId = ctx.NewTempId();
            Exir::Instruction addrInst;
            addrInst.Op = Exir::OpCode::Addr;
            addrInst.ResultTy = elemPtrTy;
            addrInst.DstId = addrId;
            addrInst.Operands[0] = Exir::Value::MakeLocal(
                regionSlot, ToExirType(Type::MakeUnsigned(8)));
            ctx.Emit(std::move(addrInst));
            const Exir::Value basePtr = Exir::Value::MakeTemp(addrId, elemPtrTy);

            for (std::size_t k = 0; k < varCount; ++k)
            {
                const auto& argNode = node.Children[fixedArgCount + k];
                ExprResult arg = GetValue(*argNode, ctx);
                if (arg.Val.Ty != ToExirType(elemTy) && !IsAggregateValue(elemTy))
                {
                    arg = Coerce(arg, elemTy, ctx);
                }

                Exir::Value slotPtr = basePtr;
                if (k > 0)
                {
                    slotPtr = EmitGep(
                        ExprResult{ basePtr, false },
                        ExprResult{ Exir::Value::MakeConstant(k, Exir::Type::MakeUnsigned(ctx.pointerBits)), false },
                        elemBytes,
                        Type::MakePointer(elemTy, ctx.pointerBits),
                        ctx).Val;
                }

                if (IsAggregateValue(elemTy))
                {
                    EmitRegionCopy(ctx, slotPtr, arg.Val, elemBytes);
                }
                else
                {
                    Exir::Instruction st;
                    st.Op = Exir::OpCode::Store;
                    st.ResultTy = ToExirType(elemTy);
                    st.Operands[0] = arg.Val;
                    st.Operands[1] = slotPtr;
                    ctx.Emit(std::move(st));
                }
            }

            args.push_back(basePtr);
            args.push_back(Exir::Value::MakeConstant(varCount, lenTy));
        }
    }

    // Retorno oculto (ABI C): o chamador reserva uma regiao propria na frame e
    // passa o seu endereco como PRIMEIRO argumento (rcx/rdi/[esp+4]).
    std::uint32_t sretSlotId = 0;
    const Exir::Type sretPtrTy = Exir::Type::MakePointer(
        Exir::Type::MakeUnsigned(8), ctx.pointerBits);
    if (hiddenRet)
    {
        sretSlotId = ctx.NewRegionLocal(node.EvaluatedType.GetByteSize());

        const std::uint32_t addrId = ctx.NewTempId();
        Exir::Instruction addrInst;
        addrInst.Op = Exir::OpCode::Addr;
        addrInst.ResultTy = sretPtrTy;
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Exir::Value::MakeLocal(
            sretSlotId, ToExirType(Type::MakeUnsigned(8)));
        ctx.Emit(std::move(addrInst));

        args.insert(args.begin(), Exir::Value::MakeTemp(addrId, addrInst.ResultTy));
    }

    const bool noResult = node.EvaluatedType.IsVoid();
    const std::uint32_t dstId = noResult ? 0 : ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Call;
    inst.ResultTy = hiddenRet
        ? sretPtrTy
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
    inst.Extra->IsVariadic = signature ? signature->IsVariadic : false;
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

                // load <T>, %addr (AtomicLoad se ty e atomic<T>)
                const std::uint32_t valId = ctx.NewTempId();
                Exir::Instruction loadInst;
                loadInst.Op = ty.IsAtomic() ? Exir::OpCode::AtomicLoad : Exir::OpCode::Load;
                const Type loadTy = ty.IsAtomic() && ty.SubType && ty.SubType->IsValid()
                    ? *ty.SubType : ty;
                loadInst.ResultTy = ToExirType(loadTy);
                loadInst.DstId = valId;
                loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
                ctx.Emit(std::move(loadInst));

                return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(loadTy)), true };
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
            loadInst.Op = ty.IsAtomic() ? Exir::OpCode::AtomicLoad : Exir::OpCode::Load;
            const Type loadTy = ty.IsAtomic() && ty.SubType && ty.SubType->IsValid()
                ? *ty.SubType : ty;
            loadInst.ResultTy = ToExirType(loadTy);
            loadInst.DstId = valId;
            loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
            ctx.Emit(std::move(loadInst));

            return ExprResult{ Exir::Value::MakeTemp(valId, ToExirType(loadTy)), true };
        }

        case NodeType::Binary:
            return LowerBinary(static_cast<BinaryNode&>(node), ctx);

        case NodeType::Ternary:
            return LowerTernary(static_cast<TernaryNode&>(node), ctx);

        case NodeType::Unary:
            return LowerUnary(static_cast<UnaryNode&>(node), ctx);

        case NodeType::FunctionCall:
            return LowerFunctionCall(static_cast<FunctionCallNode&>(node), ctx);

        case NodeType::Concurrency:
        {
            auto& concNode = static_cast<ConcurrencyNode&>(node);
            if (concNode.GetKind() == ConcurrencyKind::ThreadSpawn)
            {
                return LowerThreadSpawn(concNode, ctx);
            }
            return ExprResult{ Exir::Value::MakeNone(), false };
        }

        case NodeType::Cast:
        {
            auto& castNode = static_cast<CastNode&>(node);
            if (!castNode.Children.empty() && castNode.Children[0])
            {
                auto inner = GetValue(*castNode.Children[0], ctx);

                const Type& srcType = castNode.Children[0]->EvaluatedType;
                const Type& dstType = castNode.EvaluatedType;

                // Conversao explicita bN / BN -> T (decisao Q21):
                // - T numerico: 'load' da largura fisica a partir do endereco.
                // - T ponteiro: um buffer inteiro segue a reinterpretacao de
                //   bytes (le o ponteiro guardado nos bytes); uma view/slice
                //   (`b + K`) representa um endereco deslocado e entrega esse
                //   endereco como ponteiro (aliasing), coerente com o alvo de
                //   escrita `static_cast<T*>(b + K) = v`.
                // - T agregado (struct/array): copia para slot temporario de regiao.
                if (srcType.IsBuffer() && !dstType.IsBuffer() && !dstType.IsVoid())
                {
                    if (dstType.IsPointer())
                    {
                        const bool isBufferView =
                            castNode.Children[0]->EvaluatedType.IsBuffer() &&
                            castNode.Children[0]->GetType() == NodeType::Binary;
                        if (isBufferView)
                        {
                            return Coerce(inner, dstType, ctx);
                        }

                        const std::uint32_t loadId = ctx.NewTempId();
                        Exir::Instruction loadInst;
                        loadInst.Op = Exir::OpCode::Load;
                        loadInst.ResultTy = ToExirType(dstType);
                        loadInst.DstId = loadId;
                        loadInst.Operands[0] = inner.Val;
                        ctx.Emit(std::move(loadInst));

                        return ExprResult{
                            Exir::Value::MakeTemp(loadId, ToExirType(dstType)), false };
                    }

                    if (dstType.IsNumeric())
                    {
                        const std::uint32_t loadId = ctx.NewTempId();
                        Exir::Instruction loadInst;
                        loadInst.Op = Exir::OpCode::Load;
                        loadInst.ResultTy = ToExirType(dstType);
                        loadInst.DstId = loadId;
                        loadInst.Operands[0] = inner.Val;
                        ctx.Emit(std::move(loadInst));

                        return ExprResult{
                            Exir::Value::MakeTemp(loadId, ToExirType(dstType)), false };
                    }

                    const std::uint32_t dstBytes = std::max<std::uint32_t>(
                        dstType.Representation().GetByteSize(), 1);
                    const std::uint32_t slotId = ctx.NewRegionLocal(dstBytes);
                    ExprResult slotAddr = AddressOfLocal(ctx, slotId, dstType);
                    EmitRegionCopy(ctx, slotAddr.Val, inner.Val, dstBytes);
                    return ExprResult{ slotAddr.Val, true };
                }

                // Conversao explicita T -> bN / BN (decisao Q21):
                // reserva um buffer temporario zerado e copia os bytes de T.
                if (dstType.IsBuffer() && !srcType.IsVoid())
                {
                    const std::uint32_t dstBytes = std::max<std::uint32_t>(dstType.GetByteSize(), 1);
                    const std::uint32_t srcBytes = std::max<std::uint32_t>(
                        srcType.Representation().GetByteSize(), 1);
                    const std::uint32_t copyBytes = std::min(dstBytes, srcBytes);
                    const std::uint32_t slotId = ctx.NewRegionLocal(dstBytes);
                    ExprResult slotAddr = AddressOfLocal(ctx, slotId, dstType);
                    {
                        Exir::Instruction zeroInst;
                        zeroInst.Op = Exir::OpCode::Memset;
                        zeroInst.Operands[0] = slotAddr.Val;
                        zeroInst.Operands[1] = Exir::Value::MakeConstant(0, Exir::Type::MakeUnsigned(8));
                        zeroInst.Operands[2] = Exir::Value::MakeConstant(
                            dstBytes, Exir::Type::MakeUnsigned(ctx.pointerBits));
                        ctx.Emit(std::move(zeroInst));
                    }
                    if (srcType.IsBuffer() || IsStructValue(srcType) || srcType.IsArray())
                    {
                        EmitRegionCopy(ctx, slotAddr.Val, inner.Val, copyBytes);
                    }
                    else
                    {
                        Exir::Instruction storeInst;
                        storeInst.Op = Exir::OpCode::Store;
                        storeInst.ResultTy = inner.Val.Ty;
                        storeInst.Operands[0] = inner.Val;
                        storeInst.Operands[1] = slotAddr.Val;
                        ctx.Emit(std::move(storeInst));
                    }
                    return ExprResult{ slotAddr.Val, true };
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
                    // rt_bits_load64(base, bitOffset, width) -> u64. Em x86 o
                    // retorno u64 excede a palavra nativa e usa o ponteiro
                    // oculto (sret) como primeiro argumento.
                    const Type u64Type = Type::MakeUnsigned(64);
                    const bool hiddenRet = AbiUsesPointer(u64Type, ctx.pointerBits);
                    std::uint32_t sretSlotId = 0;
                    Exir::Value sretAddr = Exir::Value::MakeNone();
                    if (hiddenRet)
                    {
                        sretSlotId = ctx.NewRegionLocal(8);
                        const Exir::Type sretPtrTy = Exir::Type::MakePointer(
                            Exir::Type::MakeUnsigned(8), ctx.pointerBits);
                        const std::uint32_t addrId = ctx.NewTempId();
                        Exir::Instruction addrInst;
                        addrInst.Op = Exir::OpCode::Addr;
                        addrInst.ResultTy = sretPtrTy;
                        addrInst.DstId = addrId;
                        addrInst.Operands[0] = Exir::Value::MakeLocal(
                            sretSlotId, ToExirType(Type::MakeUnsigned(8)));
                        ctx.Emit(std::move(addrInst));
                        sretAddr = Exir::Value::MakeTemp(addrId, sretPtrTy);
                    }

                    const std::uint32_t loadId = ctx.NewTempId();
                    Exir::Instruction callInst;
                    callInst.Op = Exir::OpCode::Call;
                    callInst.ResultTy = hiddenRet
                        ? Exir::Type::MakePointer(
                            Exir::Type::MakeUnsigned(8), ctx.pointerBits)
                        : Exir::Type::MakeUnsigned(64);
                    callInst.DstId = loadId;
                    callInst.Extra = std::make_unique<Exir::InstructionExtra>();
                    callInst.Extra->Text = "rt_bits_load64";
                    {
                        std::vector<Exir::Value> args;
                        if (hiddenRet)
                        {
                            args.push_back(sretAddr);
                        }
                        args.push_back(baseVal.Val);
                        args.push_back(bitOffset.Val);
                        args.push_back(Exir::Value::MakeConstant(width, Exir::Type::MakeUnsigned(32)));
                        callInst.Extra->Arguments = std::move(args);
                    }
                    ctx.Emit(std::move(callInst));

                    ExprResult loaded;
                    if (hiddenRet)
                    {
                        const std::uint32_t valId = ctx.NewTempId();
                        Exir::Instruction loadInst;
                        loadInst.Op = Exir::OpCode::Load;
                        loadInst.ResultTy = Exir::Type::MakeUnsigned(64);
                        loadInst.DstId = valId;
                        loadInst.Operands[0] = sretAddr;
                        ctx.Emit(std::move(loadInst));
                        loaded = ExprResult{
                            Exir::Value::MakeTemp(valId, Exir::Type::MakeUnsigned(64)), false };
                    }
                    else
                    {
                        loaded = ExprResult{
                            Exir::Value::MakeTemp(loadId, Exir::Type::MakeUnsigned(64)), false };
                    }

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
            if (!member.Children.empty() && member.Children[0] &&
                member.FieldName.Text == "length")
            {
                Type baseTy = member.Children[0]->EvaluatedType;
                if (baseTy.IsPointer() && baseTy.Pointee())
                {
                    baseTy = *baseTy.Pointee();
                }
                if (baseTy.IsArray())
                {
                    return ExprResult{
                        Exir::Value::MakeConstant(
                            baseTy.ElementCount, Exir::Type::MakeUnsigned(64)),
                        false };
                }
                if (member.Children[0]->GetType() == NodeType::VariableCall)
                {
                    const std::string& varName =
                        static_cast<const VariableCallNode&>(*member.Children[0]).Name.Text;
                    auto it = ctx.vlaLengthSlots.find(varName);
                    if (it == ctx.vlaLengthSlots.end())
                    {
                        const auto sep = varName.rfind("::");
                        if (sep != std::string::npos)
                        {
                            it = ctx.vlaLengthSlots.find(varName.substr(sep + 2));
                        }
                    }
                    if (it != ctx.vlaLengthSlots.end())
                    {
                        const Exir::Type lenTy = Exir::Type::MakeUnsigned(64);
                        const Exir::Type lenPtrTy = Exir::Type::MakePointer(lenTy, ctx.pointerBits);
                        const std::uint32_t addrId = ctx.NewTempId();
                        Exir::Instruction addrInst;
                        addrInst.Op = Exir::OpCode::Addr;
                        addrInst.ResultTy = lenPtrTy;
                        addrInst.DstId = addrId;
                        addrInst.Operands[0] = Exir::Value::MakeLocal(it->second, lenTy);
                        ctx.Emit(std::move(addrInst));

                        const std::uint32_t loadId = ctx.NewTempId();
                        Exir::Instruction loadInst;
                        loadInst.Op = Exir::OpCode::Load;
                        loadInst.ResultTy = lenTy;
                        loadInst.DstId = loadId;
                        loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, lenPtrTy);
                        ctx.Emit(std::move(loadInst));

                        return ExprResult{ Exir::Value::MakeTemp(loadId, lenTy), false };
                    }
                }
            }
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

        case NodeType::IR:
        {
            // 'asm { ... }' ou 'exir { ... }': bloco de assembly inline. O texto
            // fica no Extra->Text da instrucao Exir::OpCode::Asm. Por enquanto
            // nao produz valor (void); o backend emite o texto literalmente.
            auto& irNode = static_cast<IRNode&>(node);
            const std::uint32_t dstId = ctx.NewTempId();
            Exir::Instruction inst;
            inst.Op = Exir::OpCode::Asm;
            inst.ResultTy = Exir::Type::MakeVoid();
            inst.DstId = dstId;
            inst.Extra = std::make_unique<Exir::InstructionExtra>();
            inst.Extra->Text = irNode.Code.Text;
            ctx.Emit(std::move(inst));
            return ExprResult{ Exir::Value::MakeNone(), false };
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

    if (node.GetType() == NodeType::Unary)
    {
        auto& unary = static_cast<UnaryNode&>(node);
        // O endereco de '*p' e o proprio valor do ponteiro p. Sem isto um
        // receptor de metodo atomico como '(*mtx).cas(...)' acabaria a usar
        // o valor carregado como endereco.
        if (unary.Operation == UnaryOperation::Deref &&
            !unary.Children.empty() && unary.Children[0])
        {
            return GetValue(*unary.Children[0], ctx);
        }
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

    if (node.GetType() == NodeType::Index)
    {
        auto& indexNode = static_cast<IndexNode&>(node);
        if (indexNode.Children.size() >= 2 && indexNode.Children[0] && indexNode.Children[1])
        {
            const Type& baseType = indexNode.Children[0]->EvaluatedType;
            ExprResult baseAddr = (baseType.IsPointer() && !baseType.IsArray())
                ? GetValue(*indexNode.Children[0], ctx)
                : GetAddress(*indexNode.Children[0], ctx);
            ExprResult idxVal = GetValue(*indexNode.Children[1], ctx);
            const Type addrType = Type::MakeUnsigned(ctx.pointerBits);
            idxVal = Coerce(idxVal, addrType, ctx);

            const Type elemType = indexNode.EvaluatedType.IsValid()
                ? indexNode.EvaluatedType
                : Type::MakeUnsigned(8);
            const std::uint32_t scale = baseType.IsBuffer()
                ? 1u
                : std::max<std::uint32_t>(elemType.Representation().GetByteSize(), 1u);
            return EmitGep(
                baseAddr,
                idxVal,
                scale,
                Type::MakePointer(elemType, ctx.pointerBits),
                ctx);
        }
    }

    // Fallback: avalia a expressao normalmente
    return GetValue(node, ctx);
}

} // namespace ExpressionLowering

} // namespace Emux
