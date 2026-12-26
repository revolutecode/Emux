#include "Emux/Exir/ExirOptimizer.hpp"
#include "Emux/Compiler/Module.hpp"
#include "Emux/Exir/ExirPrinter.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux::Exir
{

namespace
{

constexpr int kMaxOptPasses = 4;
constexpr std::size_t kInlineMaxInstructions = 16;
constexpr std::size_t kAlwaysInlineMaxInstructions = 128;

// Rotinas do runtime injetado que nao sejam helpers minusculos continuam como
// chamadas (__emux_wdiv, __emux_f_add). So se abre excecao quando ha contexto
// que o justifique sem multiplicar codigo:
//   - uma unica chamada no modulo: inlinar nao duplica o corpo;
//   - argumentos constantes: a inlining expoe o valor em ponto fixo e permite
//     dobrar as condicoes que dependem dele (n, bytes, sign).
constexpr std::size_t kSingleUseInlineMaxInstructions = 64;
constexpr std::size_t kConstantArgInlineMaxInstructions = 32;

bool ProducesTemp(const Instruction& inst)
{
    return inst.ResultTy.IsValid() &&
           inst.Op != OpCode::Store &&
           inst.Op != OpCode::AtomicStore &&
           inst.Op != OpCode::Memcpy &&
           inst.Op != OpCode::Memset &&
           !inst.IsTerminator();
}

std::uint64_t MaskForBits(std::uint64_t val, std::uint32_t bits)
{
    if (bits == 0 || bits >= 64) return val;
    return val & ((1ULL << bits) - 1ULL);
}

std::int64_t SignExtend(std::uint64_t val, std::uint32_t bits)
{
    val = MaskForBits(val, bits);
    if (bits == 0 || bits >= 64) return static_cast<std::int64_t>(val);
    const std::uint64_t signBit = 1ULL << (bits - 1);
    if (val & signBit) val |= (~0ULL << bits);
    return static_cast<std::int64_t>(val);
}

bool IsFoldableIntType(const Type& ty)
{
    return ty.IsValid() && ty.IsInteger() && ty.Bits <= 64;
}

bool IsVolatileOp(const Instruction& inst)
{
    return inst.Extra && inst.Extra->IsVolatile;
}

bool HasSideEffects(const Instruction& inst)
{
    switch (inst.Op)
    {
        case OpCode::Store:
        case OpCode::Memcpy:
        case OpCode::Memset:
        case OpCode::AtomicLoad:
        case OpCode::AtomicStore:
        case OpCode::AtomicExchange:
        case OpCode::AtomicCas:
        case OpCode::Fence:
        case OpCode::Call:
        case OpCode::CallPtr:
        case OpCode::Asm:
        case OpCode::Trap:
        case OpCode::Alloca:
            return true;
        case OpCode::Load:
            return IsVolatileOp(inst);
        case OpCode::UDiv:
        case OpCode::SDiv:
        case OpCode::URem:
        case OpCode::SRem:
            // Divisao/resto por zero ou runtime pode gerar trap ud2; so remove se divisor for constante != 0.
            return inst.Operands[1].Kind != ValueKind::Constant || inst.Operands[1].Imm == 0;
        default:
            return false;
    }
}

template <typename Fn>
void VisitOperandValues(Instruction& inst, Fn&& fn)
{
    for (Value& op : inst.Operands)
    {
        if (op.Kind != ValueKind::None) fn(op);
    }
    if (inst.Extra)
    {
        for (Value& arg : inst.Extra->Arguments) fn(arg);
    }
}

template <typename Fn>
void VisitOperandValuesConst(const Instruction& inst, Fn&& fn)
{
    for (const Value& op : inst.Operands)
    {
        if (op.Kind != ValueKind::None) fn(op);
    }
    if (inst.Extra)
    {
        for (const Value& arg : inst.Extra->Arguments) fn(arg);
    }
}

void RewriteValue(Value& v, const std::unordered_map<std::uint32_t, Value>& replacements)
{
    if (v.Kind != ValueKind::Temp) return;
    auto it = replacements.find(v.Id);
    if (it == replacements.end()) return;

    // Preserva o tipo esperado pelo operando caso seja compativel/nao nulo.
    const Type origTy = v.Ty;
    v = it->second;
    if (origTy.IsValid() && v.Kind == ValueKind::Constant && origTy.IsInteger() && v.Ty.IsInteger())
    {
        v.Ty = origTy;
    }
}

void ApplyTempReplacements(Instruction& inst, const std::unordered_map<std::uint32_t, Value>& replacements)
{
    VisitOperandValues(inst, [&](Value& op) { RewriteValue(op, replacements); });
}

// Resolve uma substituicao do inlining ate ao valor final. Uma cadeia aparece
// quando o valor devolvido por uma rotina e ele proprio o resultado de outra
// chamada ja inlinada; os valores apontam sempre para temporarios definidos
// antes, por isso a resolucao termina.
Value ResolveInlinedValue(
    Value v,
    const std::unordered_map<std::uint32_t, Value>& replacements,
    int depth = 0
)
{
    if (v.Kind != ValueKind::Temp || depth >= 32) return v;
    auto it = replacements.find(v.Id);
    if (it == replacements.end()) return v;

    const Type operandTy = v.Ty;
    Value resolved = ResolveInlinedValue(it->second, replacements, depth + 1);
    if (operandTy.IsValid() && resolved.Kind == ValueKind::Constant &&
        operandTy.IsInteger() && resolved.Ty.IsInteger())
    {
        resolved.Ty = operandTy;
    }
    return resolved;
}

// O resultado de uma chamada inlinada pode ser usado em blocos seguintes (a
// rotina de origem tinha um unico bloco, mas o chamador nao). A substituicao
// aplicada a medida que o bloco e reconstruido nao chega a esses usos, por isso
// no fim da funcao todas as referencias sao resolvidas de uma vez.
void ApplyInlinedValueReplacements(
    Function& fn,
    const std::unordered_map<std::uint32_t, Value>& replacements
)
{
    if (replacements.empty()) return;
    for (auto& block : fn.Blocks)
    {
        if (!block) continue;
        for (Instruction& inst : block->Instructions)
            VisitOperandValues(inst, [&](Value& op) { op = ResolveInlinedValue(op, replacements); });
        VisitOperandValues(block->Terminator, [&](Value& op) { op = ResolveInlinedValue(op, replacements); });
    }
}

std::optional<std::uint64_t> EvalBinaryConst(OpCode op, std::uint64_t lhs, std::uint64_t rhs, const Type& opTy)
{
    const std::uint32_t bits = opTy.Bits;
    const bool isSigned = opTy.IsSigned();
    const std::uint64_t uL = MaskForBits(lhs, bits);
    const std::uint64_t uR = MaskForBits(rhs, bits);
    const std::int64_t sL = SignExtend(uL, bits);
    const std::int64_t sR = SignExtend(uR, bits);

    switch (op)
    {
        case OpCode::Add: return MaskForBits(uL + uR, bits);
        case OpCode::Sub: return MaskForBits(uL - uR, bits);
        case OpCode::Mul: return MaskForBits(uL * uR, bits);
        case OpCode::And: return MaskForBits(uL & uR, bits);
        case OpCode::Or:  return MaskForBits(uL | uR, bits);
        case OpCode::Xor: return MaskForBits(uL ^ uR, bits);
        case OpCode::Shl: return uR < bits ? MaskForBits(uL << uR, bits) : std::optional<std::uint64_t>(0);
        case OpCode::LShr: return uR < bits ? MaskForBits(uL >> uR, bits) : std::optional<std::uint64_t>(0);
        case OpCode::AShr: return uR < bits ? std::optional<std::uint64_t>(MaskForBits(static_cast<std::uint64_t>(sL >> uR), bits)) : std::nullopt;
        case OpCode::UDiv: return uR != 0 ? std::optional<std::uint64_t>(MaskForBits(uL / uR, bits)) : std::nullopt;
        case OpCode::URem: return uR != 0 ? std::optional<std::uint64_t>(MaskForBits(uL % uR, bits)) : std::nullopt;
        case OpCode::SDiv:
            if (sR == 0 || (bits < 64 && sL == -(1LL << (bits - 1)) && sR == -1)) return std::nullopt;
            if (bits == 64 && sL == INT64_MIN && sR == -1) return std::nullopt;
            return MaskForBits(static_cast<std::uint64_t>(sL / sR), bits);
        case OpCode::SRem:
            if (sR == 0 || (bits == 64 && sL == INT64_MIN && sR == -1)) return std::nullopt;
            return MaskForBits(static_cast<std::uint64_t>(sL % sR), bits);
        case OpCode::CmpEq:  return uL == uR ? 1 : 0;
        case OpCode::CmpNe:  return uL != uR ? 1 : 0;
        case OpCode::CmpUlt: return uL < uR ? 1 : 0;
        case OpCode::CmpUle: return uL <= uR ? 1 : 0;
        case OpCode::CmpUgt: return uL > uR ? 1 : 0;
        case OpCode::CmpUge: return uL >= uR ? 1 : 0;
        case OpCode::CmpSlt: return (isSigned ? (sL < sR) : (uL < uR)) ? 1 : 0;
        case OpCode::CmpSle: return (isSigned ? (sL <= sR) : (uL <= uR)) ? 1 : 0;
        case OpCode::CmpSgt: return (isSigned ? (sL > sR) : (uL > uR)) ? 1 : 0;
        case OpCode::CmpSge: return (isSigned ? (sL >= sR) : (uL >= uR)) ? 1 : 0;
        default: return std::nullopt;
    }
}

std::optional<Value> TryFoldInstruction(const Instruction& inst)
{
    if (!ProducesTemp(inst) || !IsFoldableIntType(inst.ResultTy)) return std::nullopt;

    const Value& op0 = inst.Operands[0];
    const Value& op1 = inst.Operands[1];

    if (inst.Op == OpCode::Neg && op0.Kind == ValueKind::Constant)
        return Value::MakeConstant(MaskForBits(0ULL - op0.Imm, inst.ResultTy.Bits), inst.ResultTy);
    if (inst.Op == OpCode::Not && op0.Kind == ValueKind::Constant)
        return Value::MakeConstant(MaskForBits(~op0.Imm, inst.ResultTy.Bits), inst.ResultTy);

    if ((inst.Op == OpCode::Trunc || inst.Op == OpCode::ZExt || inst.Op == OpCode::SExt || inst.Op == OpCode::BitCast) &&
        op0.Kind == ValueKind::Constant && IsFoldableIntType(op0.Ty))
    {
        const std::uint64_t raw = inst.Op == OpCode::SExt
            ? static_cast<std::uint64_t>(SignExtend(op0.Imm, op0.Ty.Bits))
            : MaskForBits(op0.Imm, op0.Ty.Bits);
        return Value::MakeConstant(MaskForBits(raw, inst.ResultTy.Bits), inst.ResultTy);
    }

    if (inst.Op == OpCode::Select && op0.Kind == ValueKind::Constant)
        return op0.Imm != 0 ? op1 : inst.Operands[2];

    if (op0.Kind == ValueKind::Constant && op1.Kind == ValueKind::Constant && IsFoldableIntType(op0.Ty))
    {
        if (auto folded = EvalBinaryConst(inst.Op, op0.Imm, op1.Imm, op0.Ty))
            return Value::MakeConstant(*folded, inst.ResultTy);
    }

    // Identidades algebricas seguras (quando ambos operandos sao o mesmo Temp).
    if (op0.Kind == ValueKind::Temp && op1.Kind == ValueKind::Temp && op0.Id == op1.Id &&
        op0.Ty == op1.Ty)
    {
        if (inst.Op == OpCode::Sub || inst.Op == OpCode::Xor)
            return Value::MakeConstant(0, inst.ResultTy);
        if (inst.Op == OpCode::And || inst.Op == OpCode::Or)
            return op0;
        if (inst.Op == OpCode::CmpEq || inst.Op == OpCode::CmpUle ||
            inst.Op == OpCode::CmpSle || inst.Op == OpCode::CmpUge ||
            inst.Op == OpCode::CmpSge)
            return Value::MakeConstant(1, inst.ResultTy);
        if (inst.Op == OpCode::CmpNe || inst.Op == OpCode::CmpUlt ||
            inst.Op == OpCode::CmpSlt || inst.Op == OpCode::CmpUgt ||
            inst.Op == OpCode::CmpSgt)
            return Value::MakeConstant(0, inst.ResultTy);
    }

    // Select com ambos os ramos identicos.
    if (inst.Op == OpCode::Select &&
        op1.Kind == ValueKind::Temp && inst.Operands[2].Kind == ValueKind::Temp &&
        op1.Id == inst.Operands[2].Id && op1.Ty == inst.Operands[2].Ty)
    {
        return op1;
    }

    // Cast redundante para o mesmo tipo.
    if ((inst.Op == OpCode::Trunc || inst.Op == OpCode::ZExt ||
         inst.Op == OpCode::SExt || inst.Op == OpCode::BitCast) &&
        op0.Kind == ValueKind::Temp && op0.Ty == inst.ResultTy)
    {
        return op0;
    }

    // Identidades algebricas seguras (quando apenas um lado e constante).
    if (op1.Kind == ValueKind::Constant && op0.Ty == inst.ResultTy)
    {
        if ((inst.Op == OpCode::Add || inst.Op == OpCode::Sub || inst.Op == OpCode::Or ||
             inst.Op == OpCode::Xor || inst.Op == OpCode::Shl || inst.Op == OpCode::LShr ||
             inst.Op == OpCode::AShr) && op1.Imm == 0)
            return op0;
        if ((inst.Op == OpCode::Mul || inst.Op == OpCode::UDiv || inst.Op == OpCode::SDiv) && op1.Imm == 1)
            return op0;
        if ((inst.Op == OpCode::URem || inst.Op == OpCode::SRem) && op1.Imm == 1)
            return Value::MakeConstant(0, inst.ResultTy);
        if ((inst.Op == OpCode::Mul || inst.Op == OpCode::And) && op1.Imm == 0)
            return Value::MakeConstant(0, inst.ResultTy);
    }
    if (op0.Kind == ValueKind::Constant && op1.Ty == inst.ResultTy)
    {
        if ((inst.Op == OpCode::Add || inst.Op == OpCode::Or || inst.Op == OpCode::Xor) && op0.Imm == 0) return op1;
        if (inst.Op == OpCode::Mul && op0.Imm == 1) return op1;
        if ((inst.Op == OpCode::Mul || inst.Op == OpCode::And) && op0.Imm == 0)
            return Value::MakeConstant(0, inst.ResultTy);
    }
    return std::nullopt;
}

bool TryStrengthReduce(Instruction& inst)
{
    if (!ProducesTemp(inst) || !IsFoldableIntType(inst.ResultTy)) return false;
    const Value& op1 = inst.Operands[1];
    if (op1.Kind != ValueKind::Constant || op1.Imm <= 1) return false;

    const std::uint64_t val = MaskForBits(op1.Imm, inst.ResultTy.Bits);
    if (val <= 1 || (val & (val - 1)) != 0) return false;

    unsigned shift = 0;
    std::uint64_t tmp = val;
    while ((tmp & 1ULL) == 0ULL)
    {
        tmp >>= 1;
        ++shift;
    }

    if (inst.Op == OpCode::Mul)
    {
        inst.Op = OpCode::Shl;
        inst.Operands[1] = Value::MakeConstant(shift, op1.Ty);
        return true;
    }
    if (inst.Op == OpCode::UDiv && inst.ResultTy.IsUnsigned())
    {
        inst.Op = OpCode::LShr;
        inst.Operands[1] = Value::MakeConstant(shift, op1.Ty);
        return true;
    }
    if (inst.Op == OpCode::URem && inst.ResultTy.IsUnsigned())
    {
        inst.Op = OpCode::And;
        inst.Operands[1] = Value::MakeConstant(val - 1, op1.Ty);
        return true;
    }
    return false;
}

bool FoldAndPropagateConstants(Function& fn)
{
    bool changed = false;
    std::unordered_map<std::uint32_t, Value> knownValues;

    for (auto& block : fn.Blocks)
    {
        for (Instruction& inst : block->Instructions)
        {
            ApplyTempReplacements(inst, knownValues);
            if (auto folded = TryFoldInstruction(inst))
            {
                knownValues[inst.DstId] = *folded;
                changed = true;
            }
            else if (TryStrengthReduce(inst))
            {
                changed = true;
            }
        }
        ApplyTempReplacements(block->Terminator, knownValues);
    }
    return changed;
}

std::unordered_set<std::uint32_t> FindEscapedOrProtectedLocals(const Function& fn)
{
    std::unordered_set<std::uint32_t> protectedLocals;
    std::unordered_map<std::uint32_t, std::uint32_t> addrTempToLocal;

    for (const LocalSlot& slot : fn.Locals)
    {
        if (slot.IsFramePinned || slot.IsVolatile) protectedLocals.insert(slot.Id);
    }

    for (const auto& block : fn.Blocks)
    {
        for (const Instruction& inst : block->Instructions)
        {
            if (inst.Op == OpCode::Addr && inst.Operands[0].Kind == ValueKind::LocalSlot)
            {
                addrTempToLocal[inst.DstId] = inst.Operands[0].Id;
                continue;
            }
            VisitOperandValuesConst(inst, [&](const Value& v)
            {
                if (v.Kind == ValueKind::LocalSlot) protectedLocals.insert(v.Id);
                if (v.Kind == ValueKind::Temp)
                {
                    auto it = addrTempToLocal.find(v.Id);
                    if (it == addrTempToLocal.end()) return;
                    const bool isSimpleLoad = (inst.Op == OpCode::Load && &v == &inst.Operands[0]);
                    const bool isSimpleStore = (inst.Op == OpCode::Store && &v == &inst.Operands[1]);
                    if (!isSimpleLoad && !isSimpleStore) protectedLocals.insert(it->second);
                }
            });
        }
        VisitOperandValuesConst(block->Terminator, [&](const Value& v)
        {
            if (v.Kind == ValueKind::LocalSlot) protectedLocals.insert(v.Id);
            if (v.Kind == ValueKind::Temp && addrTempToLocal.contains(v.Id))
                protectedLocals.insert(addrTempToLocal[v.Id]);
        });
    }
    return protectedLocals;
}

// Valor escrito por um store, com a normalizacao de constantes que o backend
// aplica ao guardar num tipo inteiro.
Value StoredValue(const Instruction& store)
{
    Value stored = store.Operands[0];
    if (stored.Kind == ValueKind::Constant && IsFoldableIntType(stored.Ty) && IsFoldableIntType(store.ResultTy))
    {
        stored.Ty = store.ResultTy;
        stored.Imm = MaskForBits(stored.Imm, store.ResultTy.Bits);
    }
    return stored;
}

// Conjunto de dominadores por bloco (fixpoint classico). Preciso para aceitar
// o valor de um store unico numa leitura que nao esta no mesmo bloco nem tem um
// unico predecessor, como as condicoes de um ciclo inlined.
std::unordered_map<const BasicBlock*, std::unordered_set<const BasicBlock*>> ComputeDominators(const Function& fn)
{
    std::unordered_set<const BasicBlock*> all;
    for (const auto& block : fn.Blocks) all.insert(block.get());

    std::unordered_map<const BasicBlock*, std::unordered_set<const BasicBlock*>> doms;
    for (const auto& block : fn.Blocks)
    {
        if (block->Predecessors.empty()) doms[block.get()] = { block.get() };
        else doms[block.get()] = all;
    }

    bool changed = true;
    while (changed)
    {
        changed = false;
        for (const auto& block : fn.Blocks)
        {
            if (block->Predecessors.empty()) continue;

            std::unordered_set<const BasicBlock*> next = doms[block->Predecessors[0]];
            for (std::size_t p = 1; p < block->Predecessors.size(); ++p)
            {
                const auto& predDoms = doms[block->Predecessors[p]];
                for (auto it = next.begin(); it != next.end();)
                {
                    if (predDoms.contains(*it)) ++it;
                    else it = next.erase(it);
                }
            }
            next.insert(block.get());

            if (next != doms[block.get()])
            {
                doms[block.get()] = std::move(next);
                changed = true;
            }
        }
    }
    return doms;
}

bool ForwardLocalSlots(Function& fn)
{
    bool changed = false;
    const auto protectedLocals = FindEscapedOrProtectedLocals(fn);

    // O endereco de um local e o mesmo em todo o CFG, por isso o mapa e global:
    // um bloco inlined le locais cujo 'addr' foi emitido antes da chamada.
    std::unordered_map<std::uint32_t, std::uint32_t> addrTempToLocal;
    for (const auto& block : fn.Blocks)
    {
        for (const Instruction& inst : block->Instructions)
        {
            if (inst.Op == OpCode::Addr && inst.Operands[0].Kind == ValueKind::LocalSlot)
                addrTempToLocal[inst.DstId] = inst.Operands[0].Id;
        }
    }

    // Stores mortos: um local que nunca e lido nao precisa de ser escrito. Os
    // loads ja substituidos foram removidos pelo DCE na passagem anterior; os
    // stores restantes seriam mantidos pelo DCE generico por terem efeito
    // colateral.
    {
        std::unordered_set<std::uint32_t> loaded;
        for (const auto& block : fn.Blocks)
        {
            for (const Instruction& inst : block->Instructions)
            {
                if (inst.Op != OpCode::Load || inst.Operands[0].Kind != ValueKind::Temp) continue;
                auto it = addrTempToLocal.find(inst.Operands[0].Id);
                if (it != addrTempToLocal.end()) loaded.insert(it->second);
            }
        }

        for (auto& block : fn.Blocks)
        {
            auto& insts = block->Instructions;
            const std::size_t before = insts.size();
            insts.erase(std::remove_if(insts.begin(), insts.end(), [&](const Instruction& inst)
            {
                if (inst.Op != OpCode::Store || inst.Operands[1].Kind != ValueKind::Temp) return false;
                auto it = addrTempToLocal.find(inst.Operands[1].Id);
                return it != addrTempToLocal.end() &&
                    !protectedLocals.contains(it->second) &&
                    !loaded.contains(it->second);
            }), insts.end());
            if (insts.size() != before) changed = true;
        }
    }

    // Local com um unico store no modulo. Se esse store domina a leitura, o
    // valor lido e sempre o mesmo, mesmo que o bloco da leitura junte varios
    // predecessores (ex.: cabecalho de um ciclo inlined).
    struct StoreSite
    {
        std::size_t Block = 0;
        std::size_t Index = 0;
        Value Stored;
    };
    std::unordered_map<std::uint32_t, StoreSite> singleStore;
    std::unordered_set<std::uint32_t> multiStore;
    for (std::size_t bi = 0; bi < fn.Blocks.size(); ++bi)
    {
        const auto& insts = fn.Blocks[bi]->Instructions;
        for (std::size_t ii = 0; ii < insts.size(); ++ii)
        {
            const Instruction& inst = insts[ii];
            if (inst.Op != OpCode::Store || inst.Operands[1].Kind != ValueKind::Temp) continue;

            auto it = addrTempToLocal.find(inst.Operands[1].Id);
            if (it == addrTempToLocal.end() || protectedLocals.contains(it->second)) continue;

            const std::uint32_t local = it->second;
            if (singleStore.contains(local))
            {
                multiStore.insert(local);
                continue;
            }
            singleStore.emplace(local, StoreSite{ bi, ii, StoredValue(inst) });
        }
    }
    for (const std::uint32_t local : multiStore) singleStore.erase(local);

    const auto doms = singleStore.empty()
        ? std::unordered_map<const BasicBlock*, std::unordered_set<const BasicBlock*>>{}
        : ComputeDominators(fn);

    auto storedValueDominates = [&](const StoreSite& site, std::size_t loadBlock, std::size_t loadIndex)
    {
        if (site.Block == loadBlock) return site.Index < loadIndex;
        auto it = doms.find(fn.Blocks[loadBlock].get());
        return it != doms.end() && it->second.contains(fn.Blocks[site.Block].get());
    };

    std::unordered_map<const BasicBlock*, std::unordered_map<std::uint32_t, Value>> blockEndLocals;

    for (std::size_t bi = 0; bi < fn.Blocks.size(); ++bi)
    {
        auto& block = fn.Blocks[bi];
        std::unordered_map<std::uint32_t, Value> localValues;
        if (block->Predecessors.size() == 1)
        {
            auto predIt = blockEndLocals.find(block->Predecessors[0]);
            if (predIt != blockEndLocals.end()) localValues = predIt->second;
        }
        std::unordered_map<std::uint32_t, Value> tempReplacements;

        for (std::size_t ii = 0; ii < block->Instructions.size(); ++ii)
        {
            Instruction& inst = block->Instructions[ii];
            ApplyTempReplacements(inst, tempReplacements);

            if (inst.Op == OpCode::Store && inst.Operands[1].Kind == ValueKind::Temp)
            {
                auto it = addrTempToLocal.find(inst.Operands[1].Id);
                if (it != addrTempToLocal.end() && !protectedLocals.contains(it->second))
                {
                    localValues[it->second] = StoredValue(inst);
                }
                else
                {
                    localValues.clear();
                }
            }
            else if (inst.Op == OpCode::Load && !IsVolatileOp(inst) && inst.Operands[0].Kind == ValueKind::Temp)
            {
                auto addrIt = addrTempToLocal.find(inst.Operands[0].Id);
                if (addrIt != addrTempToLocal.end() && !protectedLocals.contains(addrIt->second))
                {
                    const std::uint32_t local = addrIt->second;

                    auto valIt = localValues.find(local);
                    if (valIt != localValues.end() && valIt->second.Ty == inst.ResultTy)
                    {
                        tempReplacements[inst.DstId] = valIt->second;
                        changed = true;
                    }
                    else
                    {
                        auto storeIt = singleStore.find(local);
                        if (storeIt != singleStore.end() &&
                            storeIt->second.Stored.Ty == inst.ResultTy &&
                            storedValueDominates(storeIt->second, bi, ii))
                        {
                            tempReplacements[inst.DstId] = storeIt->second.Stored;
                            changed = true;
                        }
                    }
                }
            }
            else if (inst.Op == OpCode::Call || inst.Op == OpCode::CallPtr || inst.Op == OpCode::Asm ||
                     inst.Op == OpCode::Memcpy || inst.Op == OpCode::Memset ||
                     inst.Op == OpCode::AtomicStore || inst.Op == OpCode::AtomicExchange ||
                     inst.Op == OpCode::AtomicCas || inst.Op == OpCode::Fence)
            {
                localValues.clear();
            }
        }
        ApplyTempReplacements(block->Terminator, tempReplacements);
        blockEndLocals[block.get()] = std::move(localValues);
    }
    return changed;
}

void RebuildCfgEdges(Function& fn)
{
    std::unordered_map<std::uint32_t, BasicBlock*> blockById;
    for (auto& b : fn.Blocks)
    {
        b->Predecessors.clear();
        b->Successors.clear();
        blockById[b->Id] = b.get();
    }

    auto addEdge = [&](BasicBlock* from, std::uint32_t targetId)
    {
        auto it = blockById.find(targetId);
        if (it == blockById.end()) return;
        from->Successors.push_back(it->second);
        it->second->Predecessors.push_back(from);
    };

    for (auto& b : fn.Blocks)
    {
        const Instruction& term = b->Terminator;
        if (term.Op == OpCode::Br && term.Operands[0].Kind == ValueKind::BlockRef)
            addEdge(b.get(), term.Operands[0].Id);
        else if (term.Op == OpCode::CBr)
        {
            if (term.Operands[1].Kind == ValueKind::BlockRef) addEdge(b.get(), term.Operands[1].Id);
            if (term.Operands[2].Kind == ValueKind::BlockRef) addEdge(b.get(), term.Operands[2].Id);
        }
        else if (term.Op == OpCode::Switch && term.Extra)
        {
            if (term.Operands[1].Kind == ValueKind::BlockRef) addEdge(b.get(), term.Operands[1].Id);
            for (const Value& c : term.Extra->Arguments)
                if (c.Kind == ValueKind::BlockRef) addEdge(b.get(), c.Id);
        }
    }
}

void RewriteBlockTargets(Function& fn, std::uint32_t fromBlockId, std::uint32_t toBlockId)
{
    for (auto& b : fn.Blocks)
    {
        VisitOperandValues(b->Terminator, [&](Value& v)
        {
            if (v.Kind == ValueKind::BlockRef && v.Id == fromBlockId) v.Id = toBlockId;
        });
    }
}

bool SimplifyBranchesAndCFG(Function& fn)
{
    bool changed = false;
    for (auto& block : fn.Blocks)
    {
        Instruction& term = block->Terminator;
        if (term.Op == OpCode::CBr && term.Operands[0].Kind == ValueKind::Constant)
        {
            const Value target = term.Operands[0].Imm != 0 ? term.Operands[1] : term.Operands[2];
            term.Op = OpCode::Br;
            term.Operands[0] = target;
            term.Operands[1] = Value::MakeNone();
            term.Operands[2] = Value::MakeNone();
            changed = true;
        }
    }

    // Jump-threading: blocos vazios com salto incondicional sao contornados.
    for (std::size_t i = 1; i < fn.Blocks.size(); ++i)
    {
        const BasicBlock& b = *fn.Blocks[i];
        if (b.Instructions.empty() && b.Terminator.Op == OpCode::Br &&
            b.Terminator.Operands[0].Kind == ValueKind::BlockRef &&
            b.Terminator.Operands[0].Id != b.Id)
        {
            RewriteBlockTargets(fn, b.Id, b.Terminator.Operands[0].Id);
            changed = true;
        }
    }

    RebuildCfgEdges(fn);
    if (fn.Blocks.empty()) return changed;

    std::unordered_set<BasicBlock*> reachable;
    std::queue<BasicBlock*> work;
    reachable.insert(fn.Blocks[0].get());
    work.push(fn.Blocks[0].get());
    while (!work.empty())
    {
        BasicBlock* cur = work.front();
        work.pop();
        for (BasicBlock* succ : cur->Successors)
        {
            if (reachable.insert(succ).second) work.push(succ);
        }
    }

    const std::size_t before = fn.Blocks.size();
    fn.Blocks.erase(
        std::remove_if(fn.Blocks.begin(), fn.Blocks.end(),
            [&](const std::unique_ptr<BasicBlock>& b) { return !reachable.contains(b.get()); }),
        fn.Blocks.end()
    );
    if (fn.Blocks.size() != before)
    {
        RebuildCfgEdges(fn);
        changed = true;
    }
    return changed;
}

std::unordered_map<std::uint32_t, std::size_t> CountTempUses(const Function& fn)
{
    std::unordered_map<std::uint32_t, std::size_t> uses;
    for (const auto& block : fn.Blocks)
    {
        for (const Instruction& inst : block->Instructions)
        {
            VisitOperandValuesConst(inst, [&](const Value& v)
            {
                if (v.Kind == ValueKind::Temp) ++uses[v.Id];
            });
        }
        VisitOperandValuesConst(block->Terminator, [&](const Value& v)
        {
            if (v.Kind == ValueKind::Temp) ++uses[v.Id];
        });
    }
    return uses;
}

bool EliminateDeadInstructions(Function& fn)
{
    bool anyChanged = false;
    bool localChanged = true;
    while (localChanged)
    {
        localChanged = false;
        const auto uses = CountTempUses(fn);
        for (auto& block : fn.Blocks)
        {
            auto it = std::remove_if(block->Instructions.begin(), block->Instructions.end(),
                [&](const Instruction& inst)
                {
                    if (!ProducesTemp(inst)) return false;
                    // Alloca nunca usada: remocao segura (espaco de pilha morto).
                    if (inst.Op == OpCode::Alloca) return !uses.contains(inst.DstId);
                    // Outras instrucoes com efeitos colaterais nao sao removiveis.
                    if (HasSideEffects(inst)) return false;
                    return !uses.contains(inst.DstId);
                });
            if (it != block->Instructions.end())
            {
                block->Instructions.erase(it, block->Instructions.end());
                localChanged = true;
                anyChanged = true;
            }
        }
    }
    return anyChanged;
}

bool EliminateDeadLocals(Function& fn)
{
    const auto protectedLocals = FindEscapedOrProtectedLocals(fn);
    std::unordered_set<std::uint32_t> readLocals;
    std::unordered_map<std::uint32_t, std::uint32_t> addrToLocal;

    for (const auto& block : fn.Blocks)
    {
        for (const Instruction& inst : block->Instructions)
        {
            if (inst.Op == OpCode::Addr && inst.Operands[0].Kind == ValueKind::LocalSlot)
                addrToLocal[inst.DstId] = inst.Operands[0].Id;
            else if (inst.Op == OpCode::Load && inst.Operands[0].Kind == ValueKind::Temp)
            {
                auto it = addrToLocal.find(inst.Operands[0].Id);
                if (it != addrToLocal.end()) readLocals.insert(it->second);
            }
        }
    }

    bool changed = false;
    for (auto& block : fn.Blocks)
    {
        auto it = std::remove_if(block->Instructions.begin(), block->Instructions.end(),
            [&](const Instruction& inst)
            {
                if (inst.Op != OpCode::Store || inst.Operands[1].Kind != ValueKind::Temp) return false;
                auto addrIt = addrToLocal.find(inst.Operands[1].Id);
                if (addrIt == addrToLocal.end()) return false;
                const std::uint32_t lid = addrIt->second;
                return !protectedLocals.contains(lid) && !readLocals.contains(lid);
            });
        if (it != block->Instructions.end())
        {
            block->Instructions.erase(it, block->Instructions.end());
            changed = true;
        }
    }

    if (changed) EliminateDeadInstructions(fn);

    std::unordered_set<std::uint32_t> liveLocals;
    for (std::size_t i = 0; i < fn.Parameters.size() && i < fn.Locals.size(); ++i)
        liveLocals.insert(fn.Locals[i].Id);
    for (const auto& block : fn.Blocks)
    {
        for (const Instruction& inst : block->Instructions)
        {
            VisitOperandValuesConst(inst, [&](const Value& v)
            {
                if (v.Kind == ValueKind::LocalSlot) liveLocals.insert(v.Id);
            });
        }
    }

    const std::size_t before = fn.Locals.size();
    fn.Locals.erase(
        std::remove_if(fn.Locals.begin(), fn.Locals.end(),
            [&](const LocalSlot& slot) { return !liveLocals.contains(slot.Id); }),
        fn.Locals.end()
    );
    return changed || fn.Locals.size() != before;
}

std::uint32_t NextTempId(const Function& fn)
{
    std::uint32_t maxId = 0;
    for (const auto& b : fn.Blocks)
        for (const Instruction& inst : b->Instructions)
            if (ProducesTemp(inst)) maxId = std::max(maxId, inst.DstId + 1);
    return maxId;
}

std::uint32_t NextLocalId(const Function& fn)
{
    std::uint32_t maxId = 0;
    for (const LocalSlot& slot : fn.Locals) maxId = std::max(maxId, slot.Id + 1);
    return maxId;
}

std::uint32_t NextBlockId(const Function& fn)
{
    std::uint32_t maxId = 0;
    for (const auto& b : fn.Blocks)
        if (b) maxId = std::max(maxId, b->Id + 1);
    return maxId;
}

// Contexto de uma chamada concreta, para o limite de inlining nao ser apenas
// o tamanho da rotina.
struct InlineContext
{
    bool SingleUse = false;    // callee chamado uma unica vez no modulo
    bool ConstantArgs = false; // pelo menos um argumento e constante
};

bool HasConstantArgument(const Instruction& call)
{
    if (!call.Extra) return false;
    for (const Value& arg : call.Extra->Arguments)
    {
        if (arg.Kind == ValueKind::Constant) return true;
    }
    return false;
}

bool IsInlineCandidate(const Function& caller, const Function& callee, const InlineContext& ctx)
{
    if (&caller == &callee || callee.Inline == Exir::Function::InlineMode::Never) return false;
    if (callee.Blocks.empty() || callee.Locals.size() < callee.Parameters.size()) return false;

    for (const LocalSlot& slot : callee.Locals)
        if (slot.IsFramePinned || slot.IsVolatile) return false;

    std::size_t limit = kInlineMaxInstructions;
    if (callee.Inline == Exir::Function::InlineMode::Always)
    {
        limit = kAlwaysInlineMaxInstructions;
    }
    else
    {
        if (ctx.SingleUse) limit = std::max(limit, kSingleUseInlineMaxInstructions);
        if (ctx.ConstantArgs) limit = std::max(limit, kConstantArgInlineMaxInstructions);
    }
    std::size_t totalInsts = 0;
    for (const auto& b : callee.Blocks)
    {
        if (!b) return false;
        totalInsts += b->Instructions.size();
        if (totalInsts > limit) return false;
        if (b->Terminator.Op == OpCode::Switch) return false;
        for (const Instruction& inst : b->Instructions)
        {
            if (inst.Op == OpCode::Asm || inst.Op == OpCode::Trap ||
                inst.Op == OpCode::CallPtr || inst.Op == OpCode::Alloca) return false;
            if (inst.Op == OpCode::Call && inst.Extra && inst.Extra->Text == callee.Name) return false;
        }
    }
    return true;
}

Value RemapValue(
    Value v,
    const std::unordered_map<std::uint32_t, std::uint32_t>& tempMap,
    const std::unordered_map<std::uint32_t, std::uint32_t>& localMap,
    const std::unordered_map<std::uint32_t, std::uint32_t>* blockMap = nullptr
)
{
    if (v.Kind == ValueKind::Temp)
    {
        auto it = tempMap.find(v.Id);
        if (it != tempMap.end()) v.Id = it->second;
    }
    else if (v.Kind == ValueKind::LocalSlot)
    {
        auto it = localMap.find(v.Id);
        if (it != localMap.end()) v.Id = it->second;
    }
    else if (v.Kind == ValueKind::BlockRef && blockMap)
    {
        auto it = blockMap->find(v.Id);
        if (it != blockMap->end()) v.Id = it->second;
    }
    return v;
}

Instruction CloneInstruction(
    const Instruction& src,
    std::uint32_t& nextTemp,
    std::unordered_map<std::uint32_t, std::uint32_t>& tempMap,
    const std::unordered_map<std::uint32_t, std::uint32_t>& localMap,
    std::uint32_t callLine,
    std::uint32_t callCol,
    const std::unordered_map<std::uint32_t, std::uint32_t>* blockMap = nullptr
)
{
    Instruction dst;
    dst.Op = src.Op;
    dst.ResultTy = src.ResultTy;
    dst.SourceLine = src.SourceLine > 0 ? src.SourceLine : callLine;
    dst.SourceCol = src.SourceCol > 0 ? src.SourceCol : callCol;

    for (int i = 0; i < 3; ++i)
        dst.Operands[i] = RemapValue(src.Operands[i], tempMap, localMap, blockMap);

    if (src.Extra)
    {
        dst.Extra = std::make_unique<InstructionExtra>(*src.Extra);
        for (Value& arg : dst.Extra->Arguments)
            arg = RemapValue(arg, tempMap, localMap, blockMap);
    }

    if (ProducesTemp(src))
    {
        const std::uint32_t newId = nextTemp++;
        tempMap[src.DstId] = newId;
        dst.DstId = newId;
    }
    return dst;
}

void EmitInlinedParamStores(
    const Instruction& callInst,
    const Function& callee,
    const std::unordered_map<std::uint32_t, std::uint32_t>& localMap,
    std::uint32_t& nextTemp,
    std::uint32_t ptrBits,
    std::vector<Instruction>& out
)
{
    const Type ptrTy = Type(TypeKind::Pointer, ptrBits, Type::MakeUnsigned(8));
    for (std::size_t p = 0; p < callee.Parameters.size(); ++p)
    {
        const std::uint32_t addrId = nextTemp++;
        Instruction addrInst;
        addrInst.Op = OpCode::Addr;
        addrInst.ResultTy = ptrTy;
        addrInst.DstId = addrId;
        addrInst.Operands[0] = Value::MakeLocal(localMap.at(callee.Locals[p].Id), callee.Locals[p].Ty);
        addrInst.SourceLine = callInst.SourceLine;
        addrInst.SourceCol = callInst.SourceCol;
        out.push_back(std::move(addrInst));

        Instruction storeInst;
        storeInst.Op = OpCode::Store;
        storeInst.ResultTy = callee.Locals[p].Ty;
        storeInst.Operands[0] = callInst.Extra->Arguments[p];
        storeInst.Operands[1] = Value::MakeTemp(addrId, ptrTy);
        storeInst.SourceLine = callInst.SourceLine;
        storeInst.SourceCol = callInst.SourceCol;
        out.push_back(std::move(storeInst));
    }
}

void CloneCalleeLocals(
    Function& caller,
    const Function& callee,
    std::uint32_t& nextLocal,
    std::unordered_map<std::uint32_t, std::uint32_t>& localMap
)
{
    for (const LocalSlot& slot : callee.Locals)
    {
        LocalSlot copy = slot;
        copy.Id = nextLocal++;
        copy.Name = callee.Name + "." + slot.Name;
        localMap[slot.Id] = copy.Id;
        caller.Locals.push_back(std::move(copy));
    }
}

void InlineMultiBlockCall(
    Function& caller,
    std::size_t blockIdx,
    std::size_t callIdx,
    const Function& callee,
    std::uint32_t& nextTemp,
    std::uint32_t& nextLocal,
    std::uint32_t ptrBits
)
{
    BasicBlock& callerBlock = *caller.Blocks[blockIdx];
    const Instruction callInst = std::move(callerBlock.Instructions[callIdx]);

    std::unordered_map<std::uint32_t, std::uint32_t> localMap;
    std::unordered_map<std::uint32_t, std::uint32_t> tempMap;
    std::unordered_map<std::uint32_t, std::uint32_t> blockMap;
    CloneCalleeLocals(caller, callee, nextLocal, localMap);

    std::uint32_t nextBlock = NextBlockId(caller);
    for (const auto& cb : callee.Blocks) blockMap[cb->Id] = nextBlock++;

    const std::uint32_t contId = nextBlock++;
    auto contBlock = std::make_unique<BasicBlock>();
    contBlock->Id = contId;
    contBlock->Name = "inline.cont";
    contBlock->Terminator = std::move(callerBlock.Terminator);

    const bool hasRetVal = ProducesTemp(callInst);
    std::uint32_t retSlotId = 0;
    const Type ptrTy = Type(TypeKind::Pointer, ptrBits, Type::MakeUnsigned(8));
    if (hasRetVal)
    {
        retSlotId = nextLocal++;
        caller.Locals.push_back(LocalSlot{ retSlotId, "__inline_ret", callInst.ResultTy, 0, false, false });
        const std::uint32_t addrId = nextTemp++;
        Instruction addrInst{ OpCode::Addr, ptrTy, addrId, { Value::MakeLocal(retSlotId, callInst.ResultTy) }, nullptr, callInst.SourceLine, callInst.SourceCol };
        contBlock->Instructions.push_back(std::move(addrInst));
        Instruction loadInst{ OpCode::Load, callInst.ResultTy, callInst.DstId, { Value::MakeTemp(addrId, ptrTy) }, nullptr, callInst.SourceLine, callInst.SourceCol };
        contBlock->Instructions.push_back(std::move(loadInst));
    }

    for (std::size_t k = callIdx + 1; k < callerBlock.Instructions.size(); ++k)
        contBlock->Instructions.push_back(std::move(callerBlock.Instructions[k]));

    callerBlock.Instructions.resize(callIdx);
    EmitInlinedParamStores(callInst, callee, localMap, nextTemp, ptrBits, callerBlock.Instructions);
    callerBlock.Terminator = Instruction{ OpCode::Br, Type{}, 0, { Value::MakeBlock(blockMap.at(callee.Blocks[0]->Id)) }, nullptr, callInst.SourceLine, callInst.SourceCol };

    std::vector<std::unique_ptr<BasicBlock>> insertedBlocks;
    insertedBlocks.reserve(callee.Blocks.size() + 1);
    for (const auto& cb : callee.Blocks)
    {
        auto cloned = std::make_unique<BasicBlock>();
        cloned->Id = blockMap.at(cb->Id);
        cloned->Name = callee.Name + "." + cb->Name;
        for (const Instruction& cInst : cb->Instructions)
            cloned->Instructions.push_back(CloneInstruction(cInst, nextTemp, tempMap, localMap, callInst.SourceLine, callInst.SourceCol, &blockMap));

        if (cb->Terminator.Op == OpCode::Ret)
        {
            if (hasRetVal && cb->Terminator.Operands[0].Kind != ValueKind::None)
            {
                const std::uint32_t addrId = nextTemp++;
                cloned->Instructions.push_back(Instruction{ OpCode::Addr, ptrTy, addrId, { Value::MakeLocal(retSlotId, callInst.ResultTy) }, nullptr, callInst.SourceLine, callInst.SourceCol });
                Value retVal = RemapValue(cb->Terminator.Operands[0], tempMap, localMap, &blockMap);
                cloned->Instructions.push_back(Instruction{ OpCode::Store, callInst.ResultTy, 0, { retVal, Value::MakeTemp(addrId, ptrTy) }, nullptr, callInst.SourceLine, callInst.SourceCol });
            }
            cloned->Terminator = Instruction{ OpCode::Br, Type{}, 0, { Value::MakeBlock(contId) }, nullptr, callInst.SourceLine, callInst.SourceCol };
        }
        else
        {
            cloned->Terminator = CloneInstruction(cb->Terminator, nextTemp, tempMap, localMap, callInst.SourceLine, callInst.SourceCol, &blockMap);
        }
        insertedBlocks.push_back(std::move(cloned));
    }
    insertedBlocks.push_back(std::move(contBlock));
    caller.Blocks.insert(
        caller.Blocks.begin() + static_cast<std::ptrdiff_t>(blockIdx + 1),
        std::make_move_iterator(insertedBlocks.begin()),
        std::make_move_iterator(insertedBlocks.end())
    );
    RebuildCfgEdges(caller);
}

bool InlineCallsInFunction(
    Function& caller,
    const std::unordered_map<std::string, Function*>& funcsByName,
    const std::unordered_map<std::string, std::size_t>& callSites,
    std::uint32_t ptrBits
)
{
    bool changed = false;
    std::uint32_t nextTemp = NextTempId(caller);
    std::uint32_t nextLocal = NextLocalId(caller);

    // Resultado das chamadas de bloco unico ja inlinadas, por id de temporario
    // da chamada. E da funcao inteira porque o valor pode ser usado num bloco
    // posterior ao da chamada.
    std::unordered_map<std::uint32_t, Value> retReplacements;

    for (std::size_t bIdx = 0; bIdx < caller.Blocks.size(); ++bIdx)
    {
        std::vector<Instruction> rebuilt;
        auto& block = caller.Blocks[bIdx];
        rebuilt.reserve(block->Instructions.size());

        bool splitTriggered = false;
        for (std::size_t i = 0; i < block->Instructions.size(); ++i)
        {
            Instruction& inst = block->Instructions[i];
            ApplyTempReplacements(inst, retReplacements);
            if (inst.Op != OpCode::Call || !inst.Extra)
            {
                rebuilt.push_back(std::move(inst));
                continue;
            }

            auto fit = funcsByName.find(inst.Extra->Text);
            if (fit == funcsByName.end())
            {
                rebuilt.push_back(std::move(inst));
                continue;
            }

            InlineContext ctx;
            const auto countIt = callSites.find(fit->second->Name);
            ctx.SingleUse = countIt != callSites.end() && countIt->second == 1;
            ctx.ConstantArgs = HasConstantArgument(inst);

            if (!IsInlineCandidate(caller, *fit->second, ctx) ||
                inst.Extra->Arguments.size() != fit->second->Parameters.size())
            {
                rebuilt.push_back(std::move(inst));
                continue;
            }

            const Function& callee = *fit->second;
            if (callee.Blocks.size() == 1 && callee.Blocks[0]->Terminator.Op == OpCode::Ret)
            {
                std::unordered_map<std::uint32_t, std::uint32_t> localMap;
                std::unordered_map<std::uint32_t, std::uint32_t> tempMap;
                CloneCalleeLocals(caller, callee, nextLocal, localMap);
                EmitInlinedParamStores(inst, callee, localMap, nextTemp, ptrBits, rebuilt);

                const BasicBlock& calleeEntry = *callee.Blocks[0];
                for (const Instruction& cInst : calleeEntry.Instructions)
                    rebuilt.push_back(CloneInstruction(cInst, nextTemp, tempMap, localMap, inst.SourceLine, inst.SourceCol));

                if (ProducesTemp(inst) && calleeEntry.Terminator.Operands[0].Kind != ValueKind::None)
                    retReplacements[inst.DstId] = RemapValue(calleeEntry.Terminator.Operands[0], tempMap, localMap);
                changed = true;
            }
            else
            {
                const std::size_t callPos = rebuilt.size();
                rebuilt.push_back(std::move(inst));
                for (std::size_t k = i + 1; k < block->Instructions.size(); ++k)
                {
                    ApplyTempReplacements(block->Instructions[k], retReplacements);
                    rebuilt.push_back(std::move(block->Instructions[k]));
                }
                ApplyTempReplacements(block->Terminator, retReplacements);
                block->Instructions = std::move(rebuilt);
                InlineMultiBlockCall(caller, bIdx, callPos, callee, nextTemp, nextLocal, ptrBits);
                changed = true;
                splitTriggered = true;
                break;
            }
        }

        if (!splitTriggered)
        {
            ApplyTempReplacements(block->Terminator, retReplacements);
            block->Instructions = std::move(rebuilt);
        }
    }

    // Usos em blocos seguintes ao da chamada: a reconstrucao bloco a bloco nao
    // os ve. Resolve as cadeias de substituicoes de uma vez.
    ApplyInlinedValueReplacements(caller, retReplacements);
    return changed;
}

// Substitui todas as referencias a um temp ID por outro
void ReplaceTempUses(std::uint32_t oldId, std::uint32_t newId, Function& fn)
{
    for (auto& block : fn.Blocks)
    {
        for (Instruction& inst : block->Instructions)
        {
            for (Value& op : inst.Operands)
            {
                if (op.Kind == ValueKind::Temp && op.Id == oldId)
                    op.Id = newId;
            }
        }
        // Também substitui no terminador
        for (Value& op : block->Terminator.Operands)
        {
            if (op.Kind == ValueKind::Temp && op.Id == oldId)
                op.Id = newId;
        }
    }
}

// Otimiza Alloca baseado em tamanho conhecido:
// - Elimina Alloca(0): substitui por ponteiro nulo
// - Remove Alloca cujo ponteiro nunca e usado (complemento a EliminateDeadInstructions)
bool OptimizeAllocaBySize(Function& fn)
{
    bool changed = false;
    std::uint32_t nextTemp = NextTempId(fn);
    std::unordered_map<std::uint32_t, std::uint64_t> allocaSizes;
    
    // Primeira passagem: registrar tamanhos de Alloca
    for (const auto& block : fn.Blocks)
    {
        for (const Instruction& inst : block->Instructions)
        {
            if (inst.Op == OpCode::Alloca && inst.Operands[0].Kind == ValueKind::Constant)
            {
                allocaSizes[inst.DstId] = inst.Operands[0].Imm;
            }
        }
    }
    
    // Segunda passagem: otimizar Alloca(0)
    for (auto& block : fn.Blocks)
    {
        auto it = block->Instructions.begin();
        while (it != block->Instructions.end())
        {
            Instruction& inst = *it;
            if (inst.Op == OpCode::Alloca)
            {
                auto sizeIt = allocaSizes.find(inst.DstId);
                if (sizeIt != allocaSizes.end())
                {
                    const std::uint64_t size = sizeIt->second;
                    
                    // Caso 1: Alloca(0) - substitui por ponteiro nulo
                    if (size == 0)
                    {
                        // Cria ponteiro nulo do mesmo tipo usando BitCast(0 -> ptr).
                        // Copia DstId e ResultTy antes de insert(), que invalida
                        // 'it' e 'inst' caso o vector realoque.
                        const std::uint32_t oldDstId = inst.DstId;
                        const Exir::Type ptrTy = inst.ResultTy;
                        const std::uint32_t nullId = nextTemp++;
                        const std::uint32_t ptrBits =
                            (ptrTy.IsValid() && ptrTy.Bits == 32) ? 32u : 64u;

                        Instruction nullInst;
                        nullInst.Op = OpCode::BitCast;
                        nullInst.ResultTy = ptrTy;
                        nullInst.DstId = nullId;
                        nullInst.Operands[0] = Value::MakeConstant(0, Type::MakeUnsigned(ptrBits));

                        it = block->Instructions.insert(it, std::move(nullInst));
                        ++it; // Aponta agora para a instrucao Alloca original.
                        it = block->Instructions.erase(it);

                        // Substitui todas as referencias a este Alloca pelo ponteiro nulo.
                        ReplaceTempUses(oldDstId, nullId, fn);

                        changed = true;
                        continue;
                    }

                    // Caso 2: Alloca(N) com N constante positivo razoavel ->
                    // promove para um LocalSlot fixo na frame. Elimina sub rsp
                    // dinamico, permite manter [[frame(off)]] e evita leak em loops.
                    constexpr std::uint64_t kMaxPromotedAllocaBytes = 65536;
                    if (size <= kMaxPromotedAllocaBytes)
                    {
                        std::uint32_t nextLocalId = 0;
                        for (const LocalSlot& loc : fn.Locals)
                        {
                            if (loc.Id >= nextLocalId) nextLocalId = loc.Id + 1;
                        }

                        const Type bufTy = Type::MakeUnsigned(8);
                        LocalSlot slot;
                        slot.Id = nextLocalId;
                        slot.Name = "__alloca_" + std::to_string(nextLocalId);
                        slot.Ty = bufTy;
                        slot.ByteSize = static_cast<std::uint32_t>(size);
                        fn.Locals.push_back(std::move(slot));

                        Instruction addrInst;
                        addrInst.Op = OpCode::Addr;
                        addrInst.ResultTy = inst.ResultTy;
                        addrInst.DstId = inst.DstId;
                        addrInst.SourceLine = inst.SourceLine;
                        addrInst.SourceCol = inst.SourceCol;
                        addrInst.Operands[0] = Value::MakeLocal(nextLocalId, bufTy);
                        inst = std::move(addrInst);

                        changed = true;
                        ++it;
                        continue;
                    }
                }
            }
            ++it;
        }
    }

    // Recalcula HasDynamicAlloca caso todas as Alloca tenham sido eliminadas
    // ou promovidas a slots fixos.
    if (fn.HasDynamicAlloca)
    {
        bool stillDynamic = false;
        for (const auto& block : fn.Blocks)
        {
            if (!block) continue;
            for (const Instruction& inst : block->Instructions)
            {
                if (inst.Op == OpCode::Alloca)
                {
                    stillDynamic = true;
                    break;
                }
            }
            if (stillDynamic) break;
        }
        if (!stillDynamic)
        {
            fn.HasDynamicAlloca = false;
            changed = true;
        }
    }

    return changed;
}

// Remove temporarios criados mas nunca usados (reduz uso de pilha)
// So remove instrucoes puras (sem efeitos colaterais) cujo resultado nunca e lido
bool EliminateUnusedTemps(Function& fn)
{
    bool changed = false;
    
    // Primeiro, encontrar todos os temporarios que sao lidos
    std::unordered_set<std::uint32_t> readTemps;
    for (const auto& block : fn.Blocks)
    {
        for (const Instruction& inst : block->Instructions)
        {
            for (const Value& op : inst.Operands)
            {
                if (op.Kind == ValueKind::Temp) 
                    readTemps.insert(op.Id);
            }
            // Também verificar em Extra->Arguments para calls
            if (inst.Extra)
            {
                for (const Value& arg : inst.Extra->Arguments)
                {
                    if (arg.Kind == ValueKind::Temp) 
                        readTemps.insert(arg.Id);
                }
            }
        }
        // Também verificar no terminador (incluindo Extra->Arguments para Switch/Call)
        for (const Value& op : block->Terminator.Operands)
        {
            if (op.Kind == ValueKind::Temp) 
                readTemps.insert(op.Id);
        }
        if (block->Terminator.Extra)
        {
            for (const Value& arg : block->Terminator.Extra->Arguments)
            {
                if (arg.Kind == ValueKind::Temp)
                    readTemps.insert(arg.Id);
            }
        }
    }
    
    // Remover instrucoes que criam temporarios nunca lidos
    for (auto& block : fn.Blocks)
    {
        auto it = block->Instructions.begin();
        while (it != block->Instructions.end())
        {
            const Instruction& inst = *it;
            
            // So remover se:
            // 1. Produz um temp
            // 2. O temp nunca e lido (nem em operands, nem em Extra->Arguments)
            // 3. Nao tem efeitos colaterais (Load nao-volatil, Addr e Gep sao puros)
            if (inst.ResultTy.IsValid() && !inst.ResultTy.IsVoid() &&
                !readTemps.contains(inst.DstId) &&
                !HasSideEffects(inst) &&
                inst.Op != OpCode::Store &&
                inst.Op != OpCode::Memcpy &&
                inst.Op != OpCode::Memset &&
                inst.Op != OpCode::Memcmp &&
                inst.Op != OpCode::Call &&
                inst.Op != OpCode::CallPtr &&
                inst.Op != OpCode::Alloca)
            {
                it = block->Instructions.erase(it);
                changed = true;
            }
            else
            {
                ++it;
            }
        }
    }
    
    return changed;
}

void OptimizeFunction(Function& fn)
{
    for (int pass = 0; pass < kMaxOptPasses; ++pass)
    {
        bool changed = false;
        changed |= FoldAndPropagateConstants(fn);
        changed |= ForwardLocalSlots(fn);
        changed |= SimplifyBranchesAndCFG(fn);
        changed |= EliminateDeadInstructions(fn);
        changed |= EliminateDeadLocals(fn);
        changed |= OptimizeAllocaBySize(fn);
        changed |= EliminateUnusedTemps(fn);
        if (!changed) break;
    }
}

bool IsEntryFunctionName(const std::string& name)
{
    // A entrada vive no modulo [Main] (grafia preservada, papel case-insensitive),
    // logo o nome Exir termina em _Start ou __Start. A poda e conservadora:
    // manter viva uma funcao com esse sufixo nunca remove codigo alcancavel.
    return name == "Start" || name == "_Start" ||
        (name.size() >= 6 && name.compare(name.size() - 6, 6, "_Start") == 0);
}

void PruneDeadFunctions(Ir& ir)
{
    std::unordered_map<std::string, Function*> funcsByName;
    for (auto& fn : ir.Functions)
        if (fn) funcsByName[fn->Name] = fn.get();

    std::unordered_set<std::string> exportAliases;
    for (const Export& ex : ir.Exports) exportAliases.insert(ex.Name);

    std::unordered_set<Function*> live;
    std::queue<Function*> work;
    for (auto& fn : ir.Functions)
    {
        if (!fn) continue;
        if (fn->IsExported || IsEntryFunctionName(fn->Name) || exportAliases.contains(fn->Name))
        {
            live.insert(fn.get());
            work.push(fn.get());
        }
    }

    std::unordered_map<std::uint32_t, std::string> globalNames;
    for (const Global& g : ir.Globals) globalNames[g.Id] = g.Name;
    std::unordered_map<std::uint32_t, std::string> extGlobalNames;
    for (const Global& g : ir.ExternalGlobals) extGlobalNames[g.Id] = g.Name;

    auto markName = [&](const std::string& name)
    {
        auto it = funcsByName.find(name);
        if (it != funcsByName.end() && live.insert(it->second).second) work.push(it->second);
    };

    while (!work.empty())
    {
        Function* cur = work.front();
        work.pop();
        for (const auto& block : cur->Blocks)
        {
            for (const Instruction& inst : block->Instructions)
            {
                if (inst.Op == OpCode::Call && inst.Extra)
                {
                    markName(inst.Extra->Text);
                }
                else if (inst.Op == OpCode::Addr)
                {
                    if (inst.Extra && !inst.Extra->Text.empty())
                    {
                        markName(inst.Extra->Text);
                    }
                    const Value& base = inst.Operands[0];
                    if (base.Kind == ValueKind::GlobalRef)
                    {
                        if (auto git = globalNames.find(base.Id); git != globalNames.end())
                            markName(git->second);
                    }
                    else if (base.Kind == ValueKind::External)
                    {
                        if (auto eit = extGlobalNames.find(base.Id); eit != extGlobalNames.end())
                            markName(eit->second);
                    }
                }
            }
        }
    }

    ir.Functions.erase(
        std::remove_if(ir.Functions.begin(), ir.Functions.end(),
            [&](const std::unique_ptr<Function>& fn) { return !live.contains(fn.get()); }),
        ir.Functions.end()
    );
}

void PruneUnusedImportsAndExterns(Ir& ir)
{
    std::unordered_map<std::uint32_t, std::string> globalNames;
    for (const Global& g : ir.Globals) globalNames[g.Id] = g.Name;
    std::unordered_map<std::uint32_t, std::string> extGlobalNames;
    for (const Global& g : ir.ExternalGlobals) extGlobalNames[g.Id] = g.Name;

    std::unordered_set<std::string> called;
    for (const auto& fn : ir.Functions)
    {
        if (!fn) continue;
        for (const auto& block : fn->Blocks)
        {
            for (const Instruction& inst : block->Instructions)
            {
                if (inst.Op == OpCode::Call && inst.Extra)
                    called.insert(inst.Extra->Text);
                // Endereco de funcao (@simbolo) tambem mantem o simbolo vivo.
                if (inst.Op == OpCode::Addr)
                {
                    if (inst.Extra && !inst.Extra->Text.empty())
                        called.insert(inst.Extra->Text);
                    const Value& base = inst.Operands[0];
                    if (base.Kind == ValueKind::GlobalRef)
                    {
                        if (auto git = globalNames.find(base.Id); git != globalNames.end())
                            called.insert(git->second);
                    }
                    else if (base.Kind == ValueKind::External)
                    {
                        if (auto eit = extGlobalNames.find(base.Id); eit != extGlobalNames.end())
                            called.insert(eit->second);
                    }
                }
            }
        }
    }

    ir.Imports.erase(
        std::remove_if(ir.Imports.begin(), ir.Imports.end(),
            [&](const Import& imp) { return !called.contains(imp.Symbol) && !called.contains(imp.Name); }),
        ir.Imports.end()
    );
    ir.ExternalFunctions.erase(
        std::remove_if(ir.ExternalFunctions.begin(), ir.ExternalFunctions.end(),
            [&](const std::string& sym) { return !called.contains(sym); }),
        ir.ExternalFunctions.end()
    );
}

// Conta as chamadas de cada funcao no modulo inteiro. O inlining por contexto
// usa esta contagem para distinguir uma rotina usada uma vez de uma partilhada
// por varios call sites.
std::unordered_map<std::string, std::size_t> CountCallSites(const Ir& ir)
{
    std::unordered_map<std::string, std::size_t> counts;
    for (const auto& fn : ir.Functions)
    {
        if (!fn) continue;
        for (const auto& block : fn->Blocks)
        {
            if (!block) continue;
            for (const Instruction& inst : block->Instructions)
            {
                if (inst.Op == OpCode::Call && inst.Extra) ++counts[inst.Extra->Text];
                // Endereco de funcao tambem conta como uso do simbolo.
                if (inst.Op == OpCode::Addr && inst.Extra && !inst.Extra->Text.empty())
                    ++counts[inst.Extra->Text];
            }
            if (block->Terminator.Op == OpCode::Call && block->Terminator.Extra)
                ++counts[block->Terminator.Extra->Text];
        }
    }
    return counts;
}

} // namespace

void ExirOptimizer::Optimize(Ir& ir, int optLevel)
{
    if (optLevel <= 0) return;

    std::unordered_map<std::string, Function*> funcsByName;
    for (auto& fn : ir.Functions)
        if (fn) funcsByName[fn->Name] = fn.get();

    const std::unordered_map<std::string, std::size_t> callSites = CountCallSites(ir);

    for (auto& fn : ir.Functions)
    {
        if (!fn) continue;
        OptimizeFunction(*fn);
        for (int inlineRound = 0; inlineRound < 2; ++inlineRound)
        {
            if (!InlineCallsInFunction(*fn, funcsByName, callSites, ir.TargetPointerBits)) break;
            OptimizeFunction(*fn);
        }
    }

    PruneDeadFunctions(ir);
    PruneUnusedImportsAndExterns(ir);
}

void ExirOptimizer::Optimize(std::vector<Emux::Module>& modules, int optLevel)
{
    if (optLevel <= 0) return;

    for (Emux::Module& module : modules)
    {
        if (module.FromCache) continue;
        Optimize(module.Ir, optLevel);
        module.IrText = Printer::ToString(module.Ir);
    }
}

} // namespace Emux::Exir
