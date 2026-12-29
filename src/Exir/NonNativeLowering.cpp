#include "Emux/Exir/NonNativeLowering.hpp"

#include "Emux/Exir/ExirType.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Emux::Exir
{

namespace
{

// ---------------------------------------------------------------------------
// Classificacao de tipos e codificacao de argumentos
// ---------------------------------------------------------------------------

// Mesma nocao de tamanho usada pelos geradores: um tipo invalido ocupa um
// registo e nada ocupa zero bytes.
std::uint32_t StorageBytes(const Type& type)
{
    if (!type.IsValid())
    {
        return 8;
    }

    return std::max<std::uint32_t>(type.GetByteSize(), 1);
}

// Regiao: o valor nao cabe num registo, logo circula sempre por endereco.
bool IsRegion(const Type& type)
{
    return StorageBytes(type) > 8;
}

// Ponto fixo partilha o comportamento inteiro com sinal; float e um padrao de
// bits que nao se estende.
bool SignedLike(const Type& type)
{
    return type.IsSigned() || type.IsFixed();
}

// Formato do float empacotado: bits | (exponent_bits << 20). E o mesmo valor
// que os helpers __emux_f_* descodificam em runtime.emx.
std::uint64_t FloatSpec(const Type& type)
{
    return static_cast<std::uint64_t>(type.Bits) |
        (static_cast<std::uint64_t>(type.FloatExponentBits()) << 20);
}

// IEEE-754 f32/f64 sao suportados nativamente via SSE2 nos geradores x64.
bool IsNativeSseFloat(const Type& type)
{
    if (!type.IsFloat())
    {
        return false;
    }

    const std::uint32_t expBits = type.FloatExponentBits();
    return (type.Bits == 32 && expBits == 8) ||
        (type.Bits == 64 && expBits == 11);
}

bool IsNativeFloatIntSrc(const Type& type)
{
    return !type.IsFloat() && !type.IsFixed() && type.IsValid() &&
        (type.IsSigned() ? type.Bits <= 64 : type.Bits < 64);
}

bool IsNativeFloatIntDst(const Type& type)
{
    return !type.IsFloat() && !type.IsFixed() && type.IsValid() &&
        (type.IsSigned() ? type.Bits <= 64 : type.Bits <= 32);
}

bool IsCompareOp(OpCode op)
{
    switch (op)
    {
        case OpCode::CmpEq:
        case OpCode::CmpNe:
        case OpCode::CmpUlt:
        case OpCode::CmpSlt:
        case OpCode::CmpUle:
        case OpCode::CmpSle:
        case OpCode::CmpUgt:
        case OpCode::CmpSgt:
        case OpCode::CmpUge:
        case OpCode::CmpSge:
            return true;
        default:
            return false;
    }
}

// Os helpers de comparacao devolvem -1/0/+1, por isso a decisao final e sempre
// feita com a variante com sinal do predicado, tal como no gerador x64.
OpCode SignedCompareOp(OpCode op)
{
    switch (op)
    {
        case OpCode::CmpUlt:
        case OpCode::CmpSlt:
            return OpCode::CmpSlt;
        case OpCode::CmpUle:
        case OpCode::CmpSle:
            return OpCode::CmpSle;
        case OpCode::CmpUgt:
        case OpCode::CmpSgt:
            return OpCode::CmpSgt;
        case OpCode::CmpUge:
        case OpCode::CmpSge:
            return OpCode::CmpSge;
        case OpCode::CmpNe:
            return OpCode::CmpNe;
        default:
            return OpCode::CmpEq;
    }
}

// Nome do helper de inteiros largos para cada operacao suportada.
const char* WideBinaryHelper(OpCode op)
{
    switch (op)
    {
        case OpCode::Add: return "__emux_wadd";
        case OpCode::Sub: return "__emux_wsub";
        case OpCode::Mul: return "__emux_wmul";
        case OpCode::UDiv: return "__emux_wudiv";
        case OpCode::SDiv: return "__emux_wsdiv";
        case OpCode::URem: return "__emux_wurem";
        case OpCode::SRem: return "__emux_wsrem";
        case OpCode::And: return "__emux_wand";
        case OpCode::Or: return "__emux_wor";
        case OpCode::Xor: return "__emux_wxor";
        case OpCode::Shl: return "__emux_wshl";
        case OpCode::LShr: return "__emux_wshr";
        case OpCode::AShr: return "__emux_wsar";
        default: return nullptr;
    }
}

bool IsRuntimeFunctionName(std::string_view name)
{
    // As rotinas do runtime injetado perdem o prefixo Runtime_ mas mantem
    // __emux_/rt_. Nunca se reescrevem a si proprias, para nao criarem
    // chamadas recursivas acidentais.
    return name.starts_with("__emux_") || name.starts_with("rt_");
}

// ---------------------------------------------------------------------------
// Reescrita de uma funcao
// ---------------------------------------------------------------------------

class FunctionRewriter
{
public:
    FunctionRewriter(Function& function, const Ir& ir,
                     const HelperSet& available, HelperSet& used)
        : m_Fn(function)
        , m_Available(available)
        , m_Used(used)
        , m_AddrTy(Type::MakePointer(Type::MakeUnsigned(8), ir.TargetPointerBits))
    {
        for (const auto& block : m_Fn.Blocks)
        {
            if (!block) continue;
            for (const Instruction& inst : block->Instructions)
            {
                m_NextTemp = std::max(m_NextTemp, inst.DstId + 1);
            }
        }

        for (const LocalSlot& slot : m_Fn.Locals)
        {
            m_NextLocal = std::max(m_NextLocal, slot.Id + 1);
        }
    }

    bool Run()
    {
        bool changed = false;

        for (auto& block : m_Fn.Blocks)
        {
            if (!block) continue;

            std::vector<Instruction> rebuilt;
            rebuilt.reserve(block->Instructions.size());

            for (Instruction& inst : block->Instructions)
            {
                if (Rewrite(inst, rebuilt))
                {
                    changed = true;
                    continue;
                }

                rebuilt.push_back(std::move(inst));
            }

            block->Instructions = std::move(rebuilt);
        }

        return changed;
    }

private:
    // -----------------------------------------------------------------------
    // Emissao de fragmentos
    // -----------------------------------------------------------------------

    std::uint32_t NewTemp() { return m_NextTemp++; }

    // Procura o helper no conjunto de rotinas que o runtime carregado oferece.
    // O nome devolvido e o nome base: a injecao acrescenta depois o sufixo do
    // modulo a todas as chamadas.
    std::string ResolveHelper(std::string_view base) const
    {
        if (!m_Available.contains(std::string(base)))
        {
            return {};
        }

        return std::string(base);
    }

    // Endereco de um local de rascunho com pelo menos 'bytes' uteis.
    std::uint32_t ScratchFor(std::uint32_t bytes, const Type& type)
    {
        auto it = m_Scratch.find(bytes);
        if (it != m_Scratch.end())
        {
            return it->second;
        }

        LocalSlot slot;
        slot.Id = m_NextLocal++;
        slot.Name = "__emux_scratch" + std::to_string(bytes);
        slot.Ty = type;
        slot.ByteSize = std::max<std::uint32_t>(bytes, 8);
        m_Fn.Locals.push_back(slot);

        m_Scratch[bytes] = slot.Id;
        return slot.Id;
    }

    // Slot de 8 bytes usado para materializar constantes como operandos.
    std::uint32_t ConstScratchFor(std::size_t index, const Type& type)
    {
        if (index < 2 && m_ConstScratch[index] != 0)
        {
            return m_ConstScratch[index];
        }

        LocalSlot slot;
        slot.Id = m_NextLocal++;
        slot.Name = "__emux_const" + std::to_string(index);
        slot.Ty = type;
        slot.ByteSize = 8;
        m_Fn.Locals.push_back(slot);

        if (index < 2)
        {
            m_ConstScratch[index] = slot.Id;
        }

        return slot.Id;
    }

    static Value ConstU32(std::uint32_t value)
    {
        return Value::MakeConstant(value, Type::MakeUnsigned(32));
    }

    static Value ConstU64(std::uint64_t value)
    {
        return Value::MakeConstant(value, Type::MakeUnsigned(64));
    }

    static Value ConstI32(std::int32_t value)
    {
        return Value::MakeConstant(
            static_cast<std::uint64_t>(static_cast<std::int64_t>(value)),
            Type::MakeSigned(32));
    }

    void AppendAddr(std::vector<Instruction>& seq, const Instruction& src,
                    const Value& place, Value& addr)
    {
        Instruction inst;
        inst.Op = OpCode::Addr;
        inst.ResultTy = m_AddrTy;
        inst.DstId = NewTemp();
        inst.Operands[0] = place;
        inst.SourceLine = src.SourceLine;
        inst.SourceCol = src.SourceCol;
        seq.push_back(std::move(inst));

        addr = Value::MakeTemp(seq.back().DstId, m_AddrTy);
    }

    // Endereco de um operando.
    //
    // So se endereca diretamente o que tem storage estavel: um local, um global
    // ou o slot de uma regiao. Constantes e valores escalares passam por um
    // rascunho de 8 bytes. Isto nao e so por causa das constantes: o otimizador
    // substitui temporarios escalares por constantes (propagacao) e por valores
    // do corpo ao inlinar chamadas, e um 'addr' de uma constante nao tem
    // storage. O rascunho e um local enderecado, por isso fica protegido.
    void AppendOperandAddress(std::vector<Instruction>& seq, const Instruction& src,
                              const Value& operand, std::size_t slotIndex, Value& addr)
    {
        const bool stable =
            operand.Kind == ValueKind::LocalSlot ||
            operand.Kind == ValueKind::GlobalRef ||
            operand.Kind == ValueKind::External ||
            (operand.Kind == ValueKind::Temp && IsRegion(operand.Ty));

        if (!stable)
        {
            const std::uint32_t localId = ConstScratchFor(slotIndex, operand.Ty);
            const Value place = Value::MakeLocal(localId, operand.Ty);

            AppendAddr(seq, src, place, addr);

            Instruction store;
            store.Op = OpCode::Store;
            store.ResultTy = operand.Ty;
            store.Operands[0] = operand;
            store.Operands[1] = addr;
            store.SourceLine = src.SourceLine;
            store.SourceCol = src.SourceCol;
            seq.push_back(std::move(store));
            return;
        }

        AppendAddr(seq, src, operand, addr);
    }

    void AppendCall(std::vector<Instruction>& seq, const Instruction& src,
                    const std::string& symbol, const Type& returnType,
                    std::vector<Value> arguments, Value* result = nullptr)
    {
        // Toda a chamada sai daqui, logo e aqui que os helpers efetivamente
        // usados ficam registados para a injecao seletiva.
        m_Used.insert(symbol);

        Instruction call;
        call.Op = OpCode::Call;
        call.ResultTy = returnType;
        call.Extra = std::make_unique<InstructionExtra>();
        call.Extra->Text = symbol;
        call.Extra->Arguments = std::move(arguments);
        call.SourceLine = src.SourceLine;
        call.SourceCol = src.SourceCol;

        if (returnType.IsValid() && !returnType.IsVoid())
        {
            call.DstId = NewTemp();
        }

        seq.push_back(std::move(call));

        if (result)
        {
            *result = Value::MakeTemp(seq.back().DstId, returnType);
        }
    }

    // O backend x64 mascara o ultimo byte de uma regiao quando a largura util
    // nao e multipla de 8 bits; a partir daqui a mascara e um helper.
    void AppendWideMask(std::vector<Instruction>& seq, const Instruction& src,
                        const Type& type, const Value& dstAddr, const std::string& helper)
    {
        if (helper.empty() || type.Bits == 0 || (type.Bits % 8) == 0)
        {
            return;
        }

        AppendCall(seq, src, helper, Type::MakeVoid(),
            { dstAddr, ConstU32(StorageBytes(type)), ConstU32(type.Bits),
              ConstU32(SignedLike(type) ? 1u : 0u) });
    }

    void AppendLoad(std::vector<Instruction>& seq, const Instruction& src,
                    const Type& type, const Value& addr, std::uint32_t dstId)
    {
        Instruction load;
        load.Op = OpCode::Load;
        load.ResultTy = type;
        load.DstId = dstId;
        load.Operands[0] = addr;
        load.SourceLine = src.SourceLine;
        load.SourceCol = src.SourceCol;
        seq.push_back(std::move(load));
    }

    // -----------------------------------------------------------------------
    // Aritmetica binaria, unarios, comparacoes, conversoes e casts
    // -----------------------------------------------------------------------

    bool RewriteArithmetic(const Instruction& inst, std::vector<Instruction>& out)
    {
        const Type type = inst.ResultTy;
        if (!type.IsValid() || type.IsVoid() || type.IsPointer())
        {
            return false;
        }

        const std::uint32_t bytes = StorageBytes(type);

        // Float: f32/f64 IEEE-754 seguem pelo caminho nativo SSE2 no gerador x64;
        // larguras/expoentes nao nativos passam pelo runtime.
        if (type.IsFloat())
        {
            if (IsNativeSseFloat(type))
            {
                return false;
            }

            const char* base = nullptr;
            switch (inst.Op)
            {
                case OpCode::Add: base = "__emux_f_add"; break;
                case OpCode::Sub: base = "__emux_f_sub"; break;
                case OpCode::Mul: base = "__emux_f_mul"; break;
                case OpCode::UDiv:
                case OpCode::SDiv: base = "__emux_f_div"; break;
                default: return false;
            }

            const std::string helper = ResolveHelper(base);
            if (helper.empty())
            {
                return false;
            }

            std::vector<Instruction> seq;
            Value pd, pa, pb;
            AppendAddr(seq, inst, Value::MakeLocal(ScratchFor(bytes, type), type), pd);
            AppendOperandAddress(seq, inst, inst.Operands[0], 0, pa);
            AppendOperandAddress(seq, inst, inst.Operands[1], 1, pb);
            AppendCall(seq, inst, helper, Type::MakeVoid(),
                { pd, pa, pb, ConstU64(FloatSpec(type)) });
            AppendLoad(seq, inst, type, pd, inst.DstId);

            out.insert(out.end(), std::make_move_iterator(seq.begin()),
                std::make_move_iterator(seq.end()));
            return true;
        }

        // Ponto fixo: add/sub escalar e comparacao sao nativos; a multiplicacao,
        // a divisao e o resto perdem a escala no runtime.
        if (type.IsFixed())
        {
            const char* base = nullptr;
            std::uint64_t packed = 0;

            switch (inst.Op)
            {
                case OpCode::Add:
                case OpCode::Sub:
                    if (!IsRegion(type))
                    {
                        return false;
                    }
                    base = inst.Op == OpCode::Sub ? "__emux_wsub" : "__emux_wadd";
                    packed = bytes;
                    break;
                case OpCode::Mul:
                    base = "__emux_q_mul";
                    packed = static_cast<std::uint64_t>(bytes) |
                        (static_cast<std::uint64_t>(type.Scale) << 32);
                    break;
                case OpCode::UDiv:
                case OpCode::SDiv:
                    base = "__emux_q_div";
                    packed = static_cast<std::uint64_t>(bytes) |
                        (static_cast<std::uint64_t>(type.Scale) << 32);
                    break;
                case OpCode::URem:
                case OpCode::SRem:
                    base = "__emux_wsrem";
                    packed = bytes;
                    break;
                default:
                    return false;
            }

            const std::string helper = ResolveHelper(base);
            const std::string mask = ResolveHelper("__emux_wnorm");
            if (helper.empty() || (IsRegion(type) && (type.Bits % 8) != 0 && mask.empty()))
            {
                return false;
            }

            std::vector<Instruction> seq;
            Value pd, pa, pb;
            AppendAddr(seq, inst, Value::MakeLocal(ScratchFor(bytes, type), type), pd);
            AppendOperandAddress(seq, inst, inst.Operands[0], 0, pa);
            AppendOperandAddress(seq, inst, inst.Operands[1], 1, pb);

            const bool usesPacked = inst.Op == OpCode::Mul ||
                inst.Op == OpCode::UDiv || inst.Op == OpCode::SDiv;
            AppendCall(seq, inst, helper, Type::MakeVoid(),
                { pd, pa, pb, usesPacked ? ConstU64(packed) : ConstU32(bytes) });
            AppendWideMask(seq, inst, type, pd, mask);
            AppendLoad(seq, inst, type, pd, inst.DstId);

            out.insert(out.end(), std::make_move_iterator(seq.begin()),
                std::make_move_iterator(seq.end()));
            return true;
        }

        // Inteiros/ponteiros: ate 64 bits e tudo nativo.
        if (!IsRegion(type))
        {
            return false;
        }

        const char* base = WideBinaryHelper(inst.Op);
        if (base == nullptr)
        {
            return false;
        }

        const bool isShift = inst.Op == OpCode::Shl || inst.Op == OpCode::LShr ||
            inst.Op == OpCode::AShr;

        const std::string helper = ResolveHelper(base);
        const std::string mask = ResolveHelper("__emux_wnorm");
        const std::string countHelper = isShift ? ResolveHelper("__emux_wcount") : std::string();
        if (helper.empty() || ((type.Bits % 8) != 0 && mask.empty()) ||
            (isShift && countHelper.empty()))
        {
            return false;
        }

        std::vector<Instruction> seq;
        Value pd, pa;
        AppendAddr(seq, inst, Value::MakeLocal(ScratchFor(bytes, type), type), pd);
        AppendOperandAddress(seq, inst, inst.Operands[0], 0, pa);

        if (isShift)
        {
            // A contagem e sempre um inteiro: o helper satura-a na largura total
            // (os helpers de shift preenchem quando a contagem excede os bits).
            const Type countTy = inst.Operands[1].Ty;
            Value count;
            if (inst.Operands[1].Kind == ValueKind::Constant)
            {
                count = ConstU32(SaturatedShiftCount(inst.Operands[1], countTy,
                    static_cast<std::uint32_t>(bytes) * 8));
            }
            else
            {
                Value pc;
                AppendOperandAddress(seq, inst, inst.Operands[1], 1, pc);
                AppendCall(seq, inst, countHelper, Type::MakeUnsigned(32),
                    { pc, ConstU32(StorageBytes(countTy)), ConstU32(bytes * 8) }, &count);
            }

            AppendCall(seq, inst, helper, Type::MakeVoid(), { pd, pa, count, ConstU32(bytes) });
        }
        else
        {
            Value pb;
            AppendOperandAddress(seq, inst, inst.Operands[1], 1, pb);
            AppendCall(seq, inst, helper, Type::MakeVoid(), { pd, pa, pb, ConstU32(bytes) });
        }

        AppendWideMask(seq, inst, type, pd, mask);
        AppendLoad(seq, inst, type, pd, inst.DstId);

        out.insert(out.end(), std::make_move_iterator(seq.begin()),
            std::make_move_iterator(seq.end()));
        return true;
    }

    // Contagem de shift constante, calculada em compile time.
    static std::uint32_t SaturatedShiftCount(const Value& value, const Type& type,
                                             std::uint32_t bits)
    {
        const std::uint32_t width = type.IsValid() ? std::max<std::uint32_t>(type.Bits, 1) : 64;
        std::uint64_t raw = value.Imm;

        if (width < 64)
        {
            const std::uint64_t mask = (1ull << width) - 1;
            raw &= mask;

            if (SignedLike(type) && ((raw >> (width - 1)) & 1) != 0)
            {
                return 0xFFFFFFFFu;
            }
        }

        if (raw >= bits)
        {
            return 0xFFFFFFFFu;
        }

        return static_cast<std::uint32_t>(raw);
    }

    bool RewriteCompare(const Instruction& inst, std::vector<Instruction>& out)
    {
        if (inst.Operands[0].Kind == ValueKind::None || inst.Operands[1].Kind == ValueKind::None)
        {
            return false;
        }

        // O tipo mais largo decide sinal e numero de bytes, como no gerador.
        Type valueType = inst.Operands[0].Ty;
        if (!valueType.IsValid() || valueType.IsVoid())
        {
            valueType = inst.Operands[1].Ty;
        }
        if (!valueType.IsValid() || valueType.IsVoid())
        {
            valueType = inst.ResultTy;
        }
        if (inst.Operands[1].Ty.IsValid() &&
            StorageBytes(inst.Operands[1].Ty) > StorageBytes(valueType))
        {
            valueType = inst.Operands[1].Ty;
        }

        if (valueType.IsFloat())
        {
            if (IsNativeSseFloat(valueType))
            {
                return false;
            }

            return RewriteFloatCompare(inst, valueType, out);
        }

        if (!IsRegion(valueType))
        {
            return false;
        }

        const std::string helper = ResolveHelper("__emux_wcmp");
        if (helper.empty())
        {
            return false;
        }

        std::vector<Instruction> seq;
        Value pa, pb, result;
        AppendOperandAddress(seq, inst, inst.Operands[0], 0, pa);
        AppendOperandAddress(seq, inst, inst.Operands[1], 1, pb);
        AppendCall(seq, inst, helper, Type::MakeSigned(32),
            { pa, pb, ConstU32(StorageBytes(valueType)),
              ConstU32(SignedLike(valueType) ? 1u : 0u) }, &result);

        AppendCompareZero(seq, inst, result, SignedCompareOp(inst.Op));

        out.insert(out.end(), std::make_move_iterator(seq.begin()),
            std::make_move_iterator(seq.end()));
        return true;
    }

    bool RewriteFloatCompare(const Instruction& inst, const Type& valueType,
                             std::vector<Instruction>& out)
    {
        const std::string helper = ResolveHelper("__emux_f_cmp");
        if (helper.empty())
        {
            return false;
        }

        std::vector<Instruction> seq;
        Value pa, pb, result;
        AppendOperandAddress(seq, inst, inst.Operands[0], 0, pa);
        AppendOperandAddress(seq, inst, inst.Operands[1], 1, pb);
        AppendCall(seq, inst, helper, Type::MakeSigned(32),
            { pa, pb, ConstU64(FloatSpec(valueType)) }, &result);

        // 127 significa NaN: eq=false, ne=true e as ordens sao todas falsas.
        const OpCode pred = SignedCompareOp(inst.Op);
        if (pred == OpCode::CmpSgt || pred == OpCode::CmpSge)
        {
            Value ordered, compare;
            AppendCompareConstant(seq, inst, result, OpCode::CmpNe, 127, ordered);
            AppendCompareConstant(seq, inst, result, pred, 0, compare);

            Instruction combine;
            combine.Op = OpCode::And;
            combine.ResultTy = inst.ResultTy;
            combine.DstId = inst.DstId;
            combine.Operands[0] = ordered;
            combine.Operands[1] = compare;
            combine.SourceLine = inst.SourceLine;
            combine.SourceCol = inst.SourceCol;
            seq.push_back(std::move(combine));
        }
        else
        {
            AppendCompareZero(seq, inst, result, pred);
        }

        out.insert(out.end(), std::make_move_iterator(seq.begin()),
            std::make_move_iterator(seq.end()));
        return true;
    }

    // %dst = cmp <pred> <resultTy> %value, <limit>
    void AppendCompareConstant(std::vector<Instruction>& seq, const Instruction& src,
                               const Value& value, OpCode pred, std::uint64_t limit,
                               Value& result)
    {
        Instruction cmp;
        cmp.Op = pred;
        cmp.ResultTy = src.ResultTy;
        cmp.DstId = NewTemp();
        cmp.Operands[0] = value;
        cmp.Operands[1] = Value::MakeConstant(limit, Type::MakeSigned(32));
        cmp.SourceLine = src.SourceLine;
        cmp.SourceCol = src.SourceCol;
        seq.push_back(std::move(cmp));

        result = Value::MakeTemp(seq.back().DstId, src.ResultTy);
    }

    void AppendCompareZero(std::vector<Instruction>& seq, const Instruction& src,
                           const Value& value, OpCode pred)
    {
        Instruction cmp;
        cmp.Op = pred;
        cmp.ResultTy = src.ResultTy;
        cmp.DstId = src.DstId;
        cmp.Operands[0] = value;
        cmp.Operands[1] = Value::MakeConstant(0, Type::MakeSigned(32));
        cmp.SourceLine = src.SourceLine;
        cmp.SourceCol = src.SourceCol;
        seq.push_back(std::move(cmp));
    }

    bool RewriteUnary(const Instruction& inst, std::vector<Instruction>& out)
    {
        const Type type = inst.ResultTy;
        if (!type.IsValid() || type.IsVoid() || type.IsPointer())
        {
            return false;
        }

        const std::uint32_t bytes = StorageBytes(type);

        if (type.IsFloat())
        {
            if (inst.Op != OpCode::Neg || IsNativeSseFloat(type))
            {
                return false;
            }

            const std::string helper = ResolveHelper("__emux_f_neg");
            if (helper.empty())
            {
                return false;
            }

            std::vector<Instruction> seq;
            Value pd, pa;
            AppendAddr(seq, inst, Value::MakeLocal(ScratchFor(bytes, type), type), pd);
            AppendOperandAddress(seq, inst, inst.Operands[0], 0, pa);
            AppendCall(seq, inst, helper, Type::MakeVoid(),
                { pd, pa, ConstU64(FloatSpec(type)) });
            AppendLoad(seq, inst, type, pd, inst.DstId);

            out.insert(out.end(), std::make_move_iterator(seq.begin()),
                std::make_move_iterator(seq.end()));
            return true;
        }

        if (!IsRegion(type) || (inst.Op != OpCode::Neg && inst.Op != OpCode::Not))
        {
            return false;
        }

        const std::string helper = ResolveHelper(
            inst.Op == OpCode::Neg ? "__emux_wneg" : "__emux_wnot");
        const std::string mask = ResolveHelper("__emux_wnorm");
        if (helper.empty() || ((type.Bits % 8) != 0 && mask.empty()))
        {
            return false;
        }

        std::vector<Instruction> seq;
        Value pd, pa;
        AppendAddr(seq, inst, Value::MakeLocal(ScratchFor(bytes, type), type), pd);
        AppendOperandAddress(seq, inst, inst.Operands[0], 0, pa);
        AppendCall(seq, inst, helper, Type::MakeVoid(), { pd, pa, ConstU32(bytes) });
        AppendWideMask(seq, inst, type, pd, mask);
        AppendLoad(seq, inst, type, pd, inst.DstId);

        out.insert(out.end(), std::make_move_iterator(seq.begin()),
            std::make_move_iterator(seq.end()));
        return true;
    }

    bool RewriteConv(const Instruction& inst, std::vector<Instruction>& out)
    {
        const Type dst = inst.ResultTy;
        const Type src = inst.Operands[0].Ty.IsValid() ? inst.Operands[0].Ty : dst;

        if (!dst.IsValid() || dst.IsVoid())
        {
            return false;
        }

        // Inteiro <-> inteiro e uma mudanca de largura, nao de padrao: fica no
        // gerador (casts escalares e extend-fill para regioes).
        if (!dst.IsFloat() && !dst.IsFixed() && !src.IsFloat() && !src.IsFixed())
        {
            return false;
        }

        // Conversoes nativas SSE2 (f32<->f64, int<->f32/f64 dentro da faixa
        // coberta por cvtsi2s*/cvtts*2si) seguem direto para o gerador x64.
        if ((IsNativeSseFloat(dst) && IsNativeSseFloat(src)) ||
            (IsNativeSseFloat(dst) && IsNativeFloatIntSrc(src)) ||
            (IsNativeSseFloat(src) && IsNativeFloatIntDst(dst)))
        {
            return false;
        }

        const std::uint32_t dstBytes = StorageBytes(dst);
        const std::uint32_t srcBytes = StorageBytes(src);

        // Assinatura de cada helper, na ordem exata de runtime.emx:
        // (dst, [middle], src, [trailing]).
        std::string helper;
        std::vector<Value> middle;
        std::vector<Value> trailing;

        if (dst.IsFloat())
        {
            if (src.IsFloat())
            {
                helper = ResolveHelper("__emux_f_convert");
                trailing = { ConstU64(FloatSpec(dst)), ConstU64(FloatSpec(src)) };
            }
            else if (src.IsFixed())
            {
                helper = ResolveHelper("__emux_f_from_fixed");
                trailing = {
                    ConstU64(static_cast<std::uint64_t>(srcBytes) |
                        (static_cast<std::uint64_t>(src.Scale) << 16)),
                    ConstU64(FloatSpec(dst))
                };
            }
            else
            {
                helper = ResolveHelper("__emux_f_from_int");
                trailing = {
                    ConstU64(static_cast<std::uint64_t>(srcBytes) |
                        (SignedLike(src) ? (1ull << 16) : 0ull)),
                    ConstU64(FloatSpec(dst))
                };
            }
        }
        else if (dst.IsFixed())
        {
            if (src.IsFloat())
            {
                helper = ResolveHelper("__emux_f_to_fixed");
                trailing = {
                    ConstU64(static_cast<std::uint64_t>(dstBytes) |
                        (static_cast<std::uint64_t>(dst.Scale) << 16)),
                    ConstU64(FloatSpec(src))
                };
            }
            else
            {
                helper = ResolveHelper("__emux_q_rescale");
                trailing = {
                    ConstU64(static_cast<std::uint64_t>(dstBytes) |
                        (static_cast<std::uint64_t>(srcBytes) << 16) |
                        (SignedLike(src) ? (1ull << 32) : 0ull)),
                    ConstI32(static_cast<std::int32_t>(dst.Scale) -
                        static_cast<std::int32_t>(src.Scale))
                };
            }
        }
        else if (src.IsFloat())
        {
            // __emux_f_to_int(dst, dst_bytes, src, spec): o tamanho do destino
            // entra entre o destino e a origem.
            helper = ResolveHelper("__emux_f_to_int");
            middle = { ConstU32(dstBytes) };
            trailing = { ConstU64(FloatSpec(src)) };
        }
        else
        {
            helper = ResolveHelper("__emux_q_rescale");
            trailing = {
                ConstU64(static_cast<std::uint64_t>(dstBytes) |
                    (static_cast<std::uint64_t>(srcBytes) << 16) | (1ull << 32)),
                ConstI32(-static_cast<std::int32_t>(src.Scale))
            };
        }

        const std::string mask = ResolveHelper("__emux_wnorm");
        if (helper.empty() || ((dst.Bits % 8) != 0 && mask.empty()))
        {
            return false;
        }

        std::vector<Instruction> seq;
        Value pd, ps;
        AppendAddr(seq, inst, Value::MakeLocal(ScratchFor(dstBytes, dst), dst), pd);
        AppendOperandAddress(seq, inst, inst.Operands[0], 0, ps);

        std::vector<Value> arguments;
        arguments.push_back(pd);
        for (Value& extra : middle)
        {
            arguments.push_back(extra);
        }

        arguments.push_back(ps);

        for (Value& extra : trailing)
        {
            arguments.push_back(extra);
        }

        AppendCall(seq, inst, helper, Type::MakeVoid(), std::move(arguments));
        AppendWideMask(seq, inst, dst, pd, mask);
        AppendLoad(seq, inst, dst, pd, inst.DstId);

        out.insert(out.end(), std::make_move_iterator(seq.begin()),
            std::make_move_iterator(seq.end()));
        return true;
    }

    bool RewriteCast(const Instruction& inst, std::vector<Instruction>& out)
    {
        const Type dst = inst.ResultTy;
        const Type src = inst.Operands[0].Ty.IsValid() ? inst.Operands[0].Ty : dst;

        // Cast escalar le os bytes baixos e isola na leitura: caminho nativo.
        if (!dst.IsValid() || dst.IsVoid() || !IsRegion(dst))
        {
            return false;
        }

        const std::string helper = ResolveHelper("__emux_wext");
        const std::string mask = ResolveHelper("__emux_wnorm");
        if (helper.empty() || ((dst.Bits % 8) != 0 && mask.empty()))
        {
            return false;
        }

        const std::uint32_t dstBytes = StorageBytes(dst);
        const std::uint32_t srcBytes = StorageBytes(src);
        const bool sign = inst.Op != OpCode::ZExt && SignedLike(src);

        std::vector<Instruction> seq;
        Value pd, ps;
        AppendAddr(seq, inst, Value::MakeLocal(ScratchFor(dstBytes, dst), dst), pd);
        AppendOperandAddress(seq, inst, inst.Operands[0], 0, ps);
        AppendCall(seq, inst, helper, Type::MakeVoid(),
            { pd, ConstU32(dstBytes), ps, ConstU32(srcBytes),
              ConstU32(sign ? 1u : 0u) });
        AppendWideMask(seq, inst, dst, pd, mask);
        AppendLoad(seq, inst, dst, pd, inst.DstId);

        out.insert(out.end(), std::make_move_iterator(seq.begin()),
            std::make_move_iterator(seq.end()));
        return true;
    }

    bool Rewrite(const Instruction& inst, std::vector<Instruction>& out)
    {
        if (IsCompareOp(inst.Op))
        {
            return RewriteCompare(inst, out);
        }

        switch (inst.Op)
        {
            case OpCode::Add:
            case OpCode::Sub:
            case OpCode::Mul:
            case OpCode::UDiv:
            case OpCode::SDiv:
            case OpCode::URem:
            case OpCode::SRem:
            case OpCode::And:
            case OpCode::Or:
            case OpCode::Xor:
            case OpCode::Shl:
            case OpCode::LShr:
            case OpCode::AShr:
                return RewriteArithmetic(inst, out);

            case OpCode::Neg:
            case OpCode::Not:
                return RewriteUnary(inst, out);

            case OpCode::Conv:
                return RewriteConv(inst, out);

            case OpCode::Trunc:
            case OpCode::ZExt:
            case OpCode::SExt:
            case OpCode::BitCast:
                return RewriteCast(inst, out);

            default:
                return false;
        }
    }

    Function& m_Fn;
    const HelperSet& m_Available;
    HelperSet& m_Used;
    Type m_AddrTy;

    std::uint32_t m_NextTemp = 0;
    std::uint32_t m_NextLocal = 0;

    std::unordered_map<std::uint32_t, std::uint32_t> m_Scratch;
    std::uint32_t m_ConstScratch[2] = { 0, 0 };
};

} // namespace

void RewriteNonNativeOps(Ir& ir, const HelperSet& available, HelperSet& used)
{
    for (auto& fn : ir.Functions)
    {
        if (!fn) continue;

        // Nunca reescrever as proprias rotinas do runtime: uma operacao larga
        // la dentro viraria uma chamada recursiva.
        if (IsRuntimeFunctionName(fn->Name)) continue;

        FunctionRewriter rewriter(*fn, ir, available, used);
        rewriter.Run();
    }
}

} // namespace Emux::Exir

