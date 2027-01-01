#include "Emux/Generator/AsmJitX86Generator.hpp"

#include "Emux/Core/Abi.hpp"
#include "Emux/Core/ObjectFormat.hpp"
#include "Emux/Core/SymbolMangling.hpp"
#include "Emux/Generator/CoffWriter.hpp"
#include "Emux/Lowering/LoweringContext.hpp"

#include <asmjit/x86.h>

#include <algorithm>
#include <cstring>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

namespace
{

using namespace asmjit;

#define EMUX_ASM(expr)                                                              \
    do                                                                              \
    {                                                                               \
        ::asmjit::Error _emuxErr = (expr);                                          \
        if (_emuxErr != ::asmjit::Error::kOk)                                       \
        {                                                                           \
            throw std::runtime_error(                                               \
                "asmjit x86 emit failed with error " +                              \
                std::to_string(static_cast<int>(_emuxErr)));                        \
        }                                                                           \
    } while (0)

std::string MangleSymbol(std::string_view name, Abi cc, ObjectFormat fmt)
{
    // x86 PE (COFF): cdecl `_name`, stdcall `_name@N`, fastcall `@name@N`.
    // x86 ELF: nomes cru (sem decoracao de convencao).
    if (fmt == ObjectFormat::Elf)
    {
        return std::string(name);
    }
    return MangleSymbolName(name, cc, Architecture::X86, fmt, 0);
}

constexpr std::uint32_t kScratchRight = 0xFFFFFFFFu;
constexpr std::uint32_t kScratchCarry = 0xFFFFFFFEu;
constexpr std::uint32_t kScratchLow   = 0xFFFFFFFDu;

std::uint32_t CalleeStackBytes(const Exir::Function& function);
std::string FunctionSymbol(const Exir::Function& function, ObjectFormat fmt);

bool SignedLike(const Exir::Type& type)
{
    const Exir::Type repr = type.Representation();
    return repr.IsSigned() || repr.IsFixed();
}

std::uint32_t WidthOf(const Exir::Type& type)
{
    return type.IsValid() && type.Bits > 0 ? type.Bits : 32;
}

std::uint32_t BytesOf(const Exir::Type& type)
{
    if (!type.IsValid())
    {
        return 4;
    }
    return std::max<std::uint32_t>(type.GetByteSize(), 1);
}

std::uint32_t SlotBytes(const Exir::Type& type)
{
    return BytesOf(type) > 4 ? 8 : 4;
}

bool IsWide(const Exir::Type& type)
{
    return WidthOf(type) > 32;
}

std::uint32_t AtomicBytes(const Exir::Type& type)
{
    if (!type.IsValid())
    {
        throw std::runtime_error("asmjit x86: invalid atomic type.");
    }

    const std::uint32_t bytes = BytesOf(type);
    if (bytes != 1 && bytes != 2 && bytes != 4 && bytes != 8)
    {
        throw std::runtime_error(
            "asmjit x86: unsupported atomic width (" + std::to_string(bytes) +
            " bytes; expected 1, 2, 4 or 8).");
    }

    return bytes;
}

Exir::Type AtomicValueType(const Exir::Instruction& inst)
{
    if (inst.Operands[1].Ty.IsValid())
    {
        return inst.Operands[1].Ty;
    }
    if (inst.Operands[2].Ty.IsValid())
    {
        return inst.Operands[2].Ty;
    }
    if (const auto pointee = inst.Operands[0].Ty.Pointee())
    {
        return *pointee;
    }

    throw std::runtime_error("asmjit x86: unknown atomic value type.");
}

std::uint64_t LowMask(std::uint32_t bits)
{
    if (bits == 0 || bits >= 64)
    {
        return 0xFFFFFFFFFFFFFFFFull;
    }
    return (1ull << bits) - 1ull;
}

std::uint64_t Canonicalize(std::uint64_t imm, const Exir::Type& type)
{
    const std::uint32_t bits = WidthOf(type);
    if (bits >= 64)
    {
        return imm;
    }

    const std::uint64_t mask = (1ull << bits) - 1ull;
    imm &= mask;

    if (!SignedLike(type))
    {
        return imm;
    }

    const std::uint64_t signBit = 1ull << (bits - 1);
    return (imm ^ signBit) - signBit;
}

std::uint32_t PushedBytes(const std::vector<std::uint32_t>& sizes, Abi abi)
{
    std::uint32_t total = 0;
    int registerUsed = 0;
    for (std::uint32_t size : sizes)
    {
        if (abi == Abi::Fastcall && registerUsed < 2 && size <= 4)
        {
            ++registerUsed;
            continue;
        }
        total += size;
    }
    return total;
}

const char* OpName(Exir::OpCode op)
{
    switch (op)
    {
        case Exir::OpCode::Addr: return "addr";
        case Exir::OpCode::Alloca: return "alloca";
        case Exir::OpCode::Load: return "load";
        case Exir::OpCode::Store: return "store";
        case Exir::OpCode::Gep: return "gep";
        case Exir::OpCode::Memcpy: return "memcpy";
        case Exir::OpCode::Memset: return "memset";
        case Exir::OpCode::Memcmp: return "memcmp";
        case Exir::OpCode::Add: return "add";
        case Exir::OpCode::Sub: return "sub";
        case Exir::OpCode::Mul: return "mul";
        case Exir::OpCode::UDiv: return "udiv";
        case Exir::OpCode::SDiv: return "sdiv";
        case Exir::OpCode::URem: return "urem";
        case Exir::OpCode::SRem: return "srem";
        case Exir::OpCode::And: return "and";
        case Exir::OpCode::Or: return "or";
        case Exir::OpCode::Xor: return "xor";
        case Exir::OpCode::Shl: return "shl";
        case Exir::OpCode::LShr: return "lshr";
        case Exir::OpCode::AShr: return "ashr";
        case Exir::OpCode::Neg: return "neg";
        case Exir::OpCode::Not: return "not";
        case Exir::OpCode::CmpEq: return "cmp_eq";
        case Exir::OpCode::CmpNe: return "cmp_ne";
        case Exir::OpCode::CmpUlt: return "cmp_ult";
        case Exir::OpCode::CmpSlt: return "cmp_slt";
        case Exir::OpCode::CmpUle: return "cmp_ule";
        case Exir::OpCode::CmpSle: return "cmp_sle";
        case Exir::OpCode::CmpUgt: return "cmp_ugt";
        case Exir::OpCode::CmpSgt: return "cmp_sgt";
        case Exir::OpCode::CmpUge: return "cmp_uge";
        case Exir::OpCode::CmpSge: return "cmp_sge";
        case Exir::OpCode::Trunc: return "trunc";
        case Exir::OpCode::ZExt: return "zext";
        case Exir::OpCode::SExt: return "sext";
        case Exir::OpCode::BitCast: return "bitcast";
        case Exir::OpCode::Conv: return "conv";
        case Exir::OpCode::Select: return "select";
        case Exir::OpCode::Call: return "call";
        case Exir::OpCode::CallPtr: return "callptr";
        case Exir::OpCode::AtomicLoad: return "atomicload";
        case Exir::OpCode::AtomicStore: return "atomicstore";
        case Exir::OpCode::AtomicExchange: return "atomicexchange";
        case Exir::OpCode::AtomicCas: return "atomiccas";
        case Exir::OpCode::Fence: return "fence";
        case Exir::OpCode::Trap: return "trap";
        default: return "unsupported";
    }
}

// ---------------------------------------------------------------------------
// Contexto de emissao
// ---------------------------------------------------------------------------

struct IrNames
{
    std::unordered_map<std::uint32_t, std::string> Globals;
    std::unordered_map<std::uint32_t, std::string> Externals;
    std::unordered_map<std::string, std::vector<std::string>> Aliases;
};

struct Emitter
{
    const Exir::Ir* Ir = nullptr;
    CodeHolder* Code = nullptr;
    x86::Assembler* Asm = nullptr;
    Section* Text = nullptr;
    Section* Data = nullptr;
    Section* RData = nullptr;
    Section* Bss = nullptr;
    IrNames* Names = nullptr;

    std::unordered_map<std::string, Label> Externals;
    std::unordered_set<std::string> DefinedInternal;
    std::unordered_set<std::uint32_t> CallFixupOffsets;
    bool NeedsUdiv64 = false;
    bool NeedsIdiv64 = false;
};

Label GetExternal(Emitter& e, const std::string& name)
{
    auto it = e.Externals.find(name);
    if (it != e.Externals.end())
    {
        return it->second;
    }

    Label label = e.Asm->new_label();
    e.Externals.emplace(name, label);
    return label;
}

void EmitCallLabel(Emitter& e, const std::string& symbol)
{
    e.CallFixupOffsets.insert(static_cast<std::uint32_t>(e.Text->buffer_size()) + 1u);
    EMUX_ASM(e.Asm->call(GetExternal(e, symbol)));
}

const std::string& GlobalName(const Emitter& e, const Exir::Value& value)
{
    const auto& map = value.Kind == Exir::ValueKind::GlobalRef
        ? e.Names->Globals
        : e.Names->Externals;

    const auto it = map.find(value.Id);
    if (it == map.end())
    {
        throw std::runtime_error("unknown global/external id in asmjit x86 backend.");
    }
    return it->second;
}

const Exir::Function* FindFunction(const Emitter& e, std::string_view name)
{
    if (!e.Ir) return nullptr;
    for (const auto& fn : e.Ir->Functions)
    {
        if (fn && fn->Name == name) return fn.get();
    }
    return nullptr;
}

const Exir::Import* FindImport(const Emitter& e, std::string_view name)
{
    if (!e.Ir) return nullptr;
    for (const Exir::Import& imp : e.Ir->Imports)
    {
        if (imp.Symbol == name) return &imp;
    }
    return nullptr;
}

struct StackSlots
{
    std::unordered_map<std::uint32_t, std::int32_t> Locals;
    std::unordered_map<std::uint32_t, std::int32_t> Temps;
    std::int32_t Used = 0;

    std::int32_t Allocate(std::uint32_t bytes)
    {
        const std::uint32_t rounded = ((std::max<std::uint32_t>(bytes, 1) + 3u) & ~3u);
        Used += static_cast<std::int32_t>(rounded);
        return -Used;
    }

    std::int32_t Local(std::uint32_t id, std::uint32_t bytes)
    {
        auto [it, inserted] = Locals.emplace(id, 0);
        if (inserted) it->second = Allocate(bytes);
        return it->second;
    }

    std::int32_t Temp(std::uint32_t id, std::uint32_t bytes = 8)
    {
        auto [it, inserted] = Temps.emplace(id, 0);
        if (inserted) it->second = Allocate(bytes);
        return it->second;
    }
};

struct Address
{
    bool IsFrame = true;
    std::int32_t Offset = 0;
    std::string Symbol;

    x86::Mem Mem(std::int32_t extra = 0) const
    {
        if (IsFrame)
        {
            return x86::ptr(x86::ebp, Offset + extra);
        }
        return x86::ptr(Label()); // unused directly; handled by AddrMem
    }
};

x86::Mem AddrMem(Emitter& e, const Address& addr, std::int32_t extra = 0)
{
    if (addr.IsFrame)
    {
        return x86::ptr(x86::ebp, addr.Offset + extra);
    }
    return x86::ptr(GetExternal(e, addr.Symbol), extra);
}

struct FunctionState
{
    StackSlots Slots;
    std::unordered_map<std::uint32_t, Label> Blocks;
    std::unordered_map<std::uint32_t, Address> Addrs;
};

Label BlockLabel(Emitter& e, FunctionState& state, std::uint32_t blockId)
{
    auto it = state.Blocks.find(blockId);
    if (it != state.Blocks.end())
    {
        return it->second;
    }
    Label label = e.Asm->new_label();
    state.Blocks.emplace(blockId, label);
    return label;
}

Address ValueAddress(const Emitter& e, const Exir::Value& value, FunctionState& state)
{
    switch (value.Kind)
    {
        case Exir::ValueKind::GlobalRef:
        case Exir::ValueKind::External:
            return Address{ false, 0, GlobalName(e, value) };

        case Exir::ValueKind::LocalSlot:
            return Address{ true, state.Slots.Local(value.Id, BytesOf(value.Ty)), {} };

        case Exir::ValueKind::Temp:
            return Address{ true, state.Slots.Temp(value.Id, 8), {} };

        default:
            throw std::runtime_error("value has no memory address in asmjit x86 backend.");
    }
}

bool TryStaticPointer(const Emitter& e, const Exir::Value& value, FunctionState& state, Address& out)
{
    if (value.Kind == Exir::ValueKind::GlobalRef || value.Kind == Exir::ValueKind::External)
    {
        out = Address{ false, 0, GlobalName(e, value) };
        return true;
    }

    if (value.Kind == Exir::ValueKind::Temp)
    {
        const auto it = state.Addrs.find(value.Id);
        if (it != state.Addrs.end())
        {
            out = it->second;
            return true;
        }
    }

    return false;
}

// ---------------------------------------------------------------------------
// Carga, escrita e isolamento (<= 32 bits e 64 bits)
// ---------------------------------------------------------------------------

void IsolateScalar(Emitter& e, std::uint32_t bits, bool signedLike, const x86::Gp& reg)
{
    if (bits >= 32)
    {
        return;
    }

    if (signedLike)
    {
        const std::uint32_t shift = 32 - bits;
        EMUX_ASM(e.Asm->shl(reg, shift));
        EMUX_ASM(e.Asm->sar(reg, shift));
        return;
    }

    if (bits == 8)
    {
        EMUX_ASM(e.Asm->movzx(reg, reg.r8_lo()));
        return;
    }
    if (bits == 16)
    {
        EMUX_ASM(e.Asm->movzx(reg, reg.r16()));
        return;
    }

    EMUX_ASM(e.Asm->and_(reg, static_cast<std::uint32_t>((1ull << bits) - 1ull)));
}

void IsolateWideIn(Emitter& e, std::uint32_t bits, bool signedLike, const x86::Gp& highReg)
{
    if (bits <= 32 || bits >= 64)
    {
        return;
    }

    const std::uint32_t highBits = bits - 32;
    if (signedLike)
    {
        const std::uint32_t shift = 32 - highBits;
        EMUX_ASM(e.Asm->shl(highReg, shift));
        EMUX_ASM(e.Asm->sar(highReg, shift));
        return;
    }

    EMUX_ASM(e.Asm->and_(highReg, static_cast<std::uint32_t>((1ull << highBits) - 1ull)));
}

void LoadScalarFrom(Emitter& e, const x86::Mem& mem, const Exir::Type& type, const x86::Gp& dst,
                    const x86::Gp& scratch)
{
    const std::uint32_t bytes = BytesOf(type);
    const std::uint32_t bits = WidthOf(type);

    if (bytes == 1)
    {
        x86::Mem m = mem;
        m.set_size(1);
        if (SignedLike(type) && bits == 8)
        {
            EMUX_ASM(e.Asm->movsx(dst, m));
        }
        else
        {
            EMUX_ASM(e.Asm->movzx(dst, m));
            IsolateScalar(e, bits, SignedLike(type), dst);
        }
        return;
    }

    if (bytes == 2)
    {
        x86::Mem m = mem;
        m.set_size(2);
        if (SignedLike(type) && bits == 16)
        {
            EMUX_ASM(e.Asm->movsx(dst, m));
        }
        else
        {
            EMUX_ASM(e.Asm->movzx(dst, m));
            IsolateScalar(e, bits, SignedLike(type), dst);
        }
        return;
    }

    if (bytes == 3)
    {
        x86::Mem m0 = mem;
        m0.set_size(2);
        x86::Mem m2 = mem;
        m2.add_offset(2);
        m2.set_size(1);
        EMUX_ASM(e.Asm->movzx(dst, m0));
        EMUX_ASM(e.Asm->movzx(scratch, m2));
        EMUX_ASM(e.Asm->shl(scratch, 16));
        EMUX_ASM(e.Asm->or_(dst, scratch));
        IsolateScalar(e, bits, SignedLike(type), dst);
        return;
    }

    x86::Mem m = mem;
    m.set_size(4);
    EMUX_ASM(e.Asm->mov(dst, m));
    IsolateScalar(e, bits, SignedLike(type), dst);
}

void LoadScalar(Emitter& e, const Exir::Value& value, const x86::Gp& dst, FunctionState& state)
{
    if (value.Kind == Exir::ValueKind::Constant)
    {
        const std::uint32_t imm = static_cast<std::uint32_t>(Canonicalize(value.Imm, value.Ty));
        if (imm == 0)
        {
            EMUX_ASM(e.Asm->xor_(dst, dst));
        }
        else
        {
            EMUX_ASM(e.Asm->mov(dst, imm));
        }
        return;
    }

    const Address addr = ValueAddress(e, value, state);
    const x86::Gp scratch = (dst == x86::edx) ? x86::ecx : x86::edx;
    if (!addr.IsFrame && BytesOf(value.Ty) == 3)
    {
        EMUX_ASM(e.Asm->lea(dst, AddrMem(e, addr)));
        LoadScalarFrom(e, x86::ptr(dst), value.Ty, dst, scratch);
        return;
    }
    LoadScalarFrom(e, AddrMem(e, addr), value.Ty, dst, scratch);
}

void LoadWide(Emitter& e, const Exir::Value& value, const x86::Gp& low, const x86::Gp& high,
              FunctionState& state)
{
    if (value.Kind == Exir::ValueKind::Constant)
    {
        const std::uint64_t imm = Canonicalize(value.Imm, value.Ty);
        const std::uint32_t lo = static_cast<std::uint32_t>(imm & 0xFFFFFFFFull);
        const std::uint32_t hi = static_cast<std::uint32_t>((imm >> 32) & 0xFFFFFFFFull);
        if (lo == 0) EMUX_ASM(e.Asm->xor_(low, low));
        else EMUX_ASM(e.Asm->mov(low, lo));
        if (hi == 0) EMUX_ASM(e.Asm->xor_(high, high));
        else EMUX_ASM(e.Asm->mov(high, hi));
        return;
    }

    if (!IsWide(value.Ty))
    {
        LoadScalar(e, value, low, state);
        if (SignedLike(value.Ty))
        {
            if (low == x86::eax && high == x86::edx)
            {
                EMUX_ASM(e.Asm->cdq());
            }
            else
            {
                EMUX_ASM(e.Asm->mov(high, low));
                EMUX_ASM(e.Asm->sar(high, 31));
            }
        }
        else
        {
            EMUX_ASM(e.Asm->xor_(high, high));
        }
        return;
    }

    const Address addr = ValueAddress(e, value, state);
    const std::uint32_t bytes = BytesOf(value.Ty);

    if (!addr.IsFrame)
    {
        const x86::Gp baseReg = (low != x86::ecx && high != x86::ecx) ? x86::ecx : high;
        EMUX_ASM(e.Asm->lea(baseReg, AddrMem(e, addr, 0)));
        x86::Mem mLo = x86::ptr(baseReg, 0);
        mLo.set_size(4);
        EMUX_ASM(e.Asm->mov(low, mLo));

        if (bytes == 5)
        {
            x86::Mem mHi = x86::ptr(baseReg, 4);
            mHi.set_size(1);
            EMUX_ASM(e.Asm->movzx(high, mHi));
        }
        else if (bytes == 6)
        {
            x86::Mem mHi = x86::ptr(baseReg, 4);
            mHi.set_size(2);
            EMUX_ASM(e.Asm->movzx(high, mHi));
        }
        else if (bytes == 7)
        {
            x86::Mem m4 = x86::ptr(baseReg, 4);
            m4.set_size(2);
            x86::Mem m6 = x86::ptr(baseReg, 6);
            m6.set_size(1);
            if (baseReg == high)
            {
                const x86::Gp tmp = (low == x86::eax) ? x86::edx : x86::eax;
                EMUX_ASM(e.Asm->push(tmp));
                EMUX_ASM(e.Asm->movzx(tmp, m6));
                EMUX_ASM(e.Asm->shl(tmp, 16));
                EMUX_ASM(e.Asm->movzx(high, m4));
                EMUX_ASM(e.Asm->or_(high, tmp));
                EMUX_ASM(e.Asm->pop(tmp));
            }
            else
            {
                EMUX_ASM(e.Asm->movzx(high, m4));
                EMUX_ASM(e.Asm->movzx(baseReg, m6));
                EMUX_ASM(e.Asm->shl(baseReg, 16));
                EMUX_ASM(e.Asm->or_(high, baseReg));
            }
        }
        else
        {
            x86::Mem mHi = x86::ptr(baseReg, 4);
            mHi.set_size(4);
            EMUX_ASM(e.Asm->mov(high, mHi));
        }

        IsolateWideIn(e, WidthOf(value.Ty), SignedLike(value.Ty), high);
        return;
    }

    x86::Mem mLo = AddrMem(e, addr, 0);
    mLo.set_size(4);
    EMUX_ASM(e.Asm->mov(low, mLo));

    if (bytes == 5)
    {
        x86::Mem mHi = AddrMem(e, addr, 4);
        mHi.set_size(1);
        EMUX_ASM(e.Asm->movzx(high, mHi));
    }
    else if (bytes == 6)
    {
        x86::Mem mHi = AddrMem(e, addr, 4);
        mHi.set_size(2);
        EMUX_ASM(e.Asm->movzx(high, mHi));
    }
    else if (bytes == 7)
    {
        x86::Mem m4 = AddrMem(e, addr, 4);
        m4.set_size(2);
        x86::Mem m6 = AddrMem(e, addr, 6);
        m6.set_size(1);
        EMUX_ASM(e.Asm->movzx(high, m4));
        const x86::Gp scratch = (low != x86::ecx && high != x86::ecx) ? x86::ecx : x86::eax;
        EMUX_ASM(e.Asm->push(scratch));
        EMUX_ASM(e.Asm->movzx(scratch, m6));
        EMUX_ASM(e.Asm->shl(scratch, 16));
        EMUX_ASM(e.Asm->or_(high, scratch));
        EMUX_ASM(e.Asm->pop(scratch));
    }
    else
    {
        x86::Mem mHi = AddrMem(e, addr, 4);
        mHi.set_size(4);
        EMUX_ASM(e.Asm->mov(high, mHi));
    }

    IsolateWideIn(e, WidthOf(value.Ty), SignedLike(value.Ty), high);
}

void StoreScalarAt(Emitter& e, const x86::Mem& mem, std::uint32_t bytes, const x86::Gp& src)
{
    if (bytes == 1)
    {
        x86::Mem m = mem;
        m.set_size(1);
        EMUX_ASM(e.Asm->mov(m, src.r8_lo()));
        return;
    }

    if (bytes == 2)
    {
        x86::Mem m = mem;
        m.set_size(2);
        EMUX_ASM(e.Asm->mov(m, src.r16()));
        return;
    }

    if (bytes == 3)
    {
        x86::Mem m0 = mem;
        m0.set_size(2);
        x86::Mem m2 = mem;
        m2.add_offset(2);
        m2.set_size(1);
        EMUX_ASM(e.Asm->mov(m0, src.r16()));
        EMUX_ASM(e.Asm->shr(src, 16));
        EMUX_ASM(e.Asm->mov(m2, src.r8_lo()));
        return;
    }

    x86::Mem m = mem;
    m.set_size(4);
    EMUX_ASM(e.Asm->mov(m, src));
}

void StoreWideAt(Emitter& e, const x86::Mem& mem, std::uint32_t bytes)
{
    x86::Mem m0 = mem;
    m0.set_size(4);
    EMUX_ASM(e.Asm->mov(m0, x86::eax));

    x86::Mem m4 = mem;
    m4.add_offset(4);
    if (bytes == 5)
    {
        m4.set_size(1);
        EMUX_ASM(e.Asm->mov(m4, x86::dl));
    }
    else if (bytes == 6)
    {
        m4.set_size(2);
        EMUX_ASM(e.Asm->mov(m4, x86::dx));
    }
    else if (bytes == 7)
    {
        m4.set_size(2);
        EMUX_ASM(e.Asm->mov(m4, x86::dx));
        EMUX_ASM(e.Asm->shr(x86::edx, 16));
        x86::Mem m6 = mem;
        m6.add_offset(6);
        m6.set_size(1);
        EMUX_ASM(e.Asm->mov(m6, x86::dl));
    }
    else
    {
        m4.set_size(4);
        EMUX_ASM(e.Asm->mov(m4, x86::edx));
    }
}

void StoreResult(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    if (!inst.ResultTy.IsValid() || inst.ResultTy.IsVoid())
    {
        return;
    }

    const x86::Mem dst = x86::ptr(x86::ebp, state.Slots.Temp(inst.DstId, 8));
    if (IsWide(inst.ResultTy))
    {
        StoreWideAt(e, dst, 8);
        return;
    }

    StoreScalarAt(e, dst, 4, x86::eax);
}

void LoadPointerInto(Emitter& e, const x86::Gp& reg, const Exir::Value& pointer,
                     FunctionState& state)
{
    Address addr;
    if (TryStaticPointer(e, pointer, state, addr))
    {
        EMUX_ASM(e.Asm->lea(reg, AddrMem(e, addr)));
        return;
    }

    LoadScalar(e, pointer, reg, state);
}

// ---------------------------------------------------------------------------
// Helpers 64 bits (__emux_udiv64 / __emux_idiv64)
// ---------------------------------------------------------------------------

void EmitUdiv64Helper(Emitter& e)
{
    if (e.DefinedInternal.contains("__emux_udiv64")) return;
    e.DefinedInternal.insert("__emux_udiv64");

    Label udivNz = e.Asm->new_label();
    Label loop = e.Asm->new_label();
    Label noSub = e.Asm->new_label();
    Label next = e.Asm->new_label();
    Label storeZero = e.Asm->new_label();
    Label done = e.Asm->new_label();

    EMUX_ASM(e.Asm->push(x86::ebp));
    EMUX_ASM(e.Asm->mov(x86::ebp, x86::esp));
    EMUX_ASM(e.Asm->push(x86::eax));
    EMUX_ASM(e.Asm->push(x86::ebx));
    EMUX_ASM(e.Asm->push(x86::ecx));
    EMUX_ASM(e.Asm->push(x86::edx));
    EMUX_ASM(e.Asm->push(x86::esi));
    EMUX_ASM(e.Asm->push(x86::edi));
    EMUX_ASM(e.Asm->sub(x86::esp, 32));

    // Divisor zero -> trap (ud2).
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 20)));
    EMUX_ASM(e.Asm->or_(x86::eax, x86::dword_ptr(x86::ebp, 24)));
    EMUX_ASM(e.Asm->jnz(udivNz));
    EMUX_ASM(e.Asm->ud2());
    EMUX_ASM(e.Asm->bind(udivNz));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 12)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -8), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 16)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -4), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 20)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -16), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 24)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -12), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -24), 0));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -20), 0));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -32), 0));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -28), 0));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -16)));
    EMUX_ASM(e.Asm->or_(x86::eax, x86::dword_ptr(x86::ebp, -12)));
    EMUX_ASM(e.Asm->jz(storeZero));

    EMUX_ASM(e.Asm->mov(x86::ecx, 64));
    EMUX_ASM(e.Asm->bind(loop));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -32)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -28)));
    EMUX_ASM(e.Asm->shld(x86::edx, x86::eax, 1));
    EMUX_ASM(e.Asm->shl(x86::eax, 1));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -32), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -28), x86::edx));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -8)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -4)));
    EMUX_ASM(e.Asm->shl(x86::eax, 1));
    EMUX_ASM(e.Asm->rcl(x86::edx, 1));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -8), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -4), x86::edx));
    EMUX_ASM(e.Asm->adc(x86::dword_ptr(x86::ebp, -32), 0));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -32)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -28)));
    EMUX_ASM(e.Asm->sub(x86::eax, x86::dword_ptr(x86::ebp, -16)));
    EMUX_ASM(e.Asm->sbb(x86::edx, x86::dword_ptr(x86::ebp, -12)));
    EMUX_ASM(e.Asm->jc(noSub));

    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -32), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -28), x86::edx));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -24)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -20)));
    EMUX_ASM(e.Asm->shld(x86::edx, x86::eax, 1));
    EMUX_ASM(e.Asm->shl(x86::eax, 1));
    EMUX_ASM(e.Asm->or_(x86::eax, 1));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -24), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -20), x86::edx));
    EMUX_ASM(e.Asm->jmp(next));

    EMUX_ASM(e.Asm->bind(noSub));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -24)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -20)));
    EMUX_ASM(e.Asm->shld(x86::edx, x86::eax, 1));
    EMUX_ASM(e.Asm->shl(x86::eax, 1));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -24), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -20), x86::edx));

    EMUX_ASM(e.Asm->bind(next));
    EMUX_ASM(e.Asm->dec(x86::ecx));
    EMUX_ASM(e.Asm->jnz(loop));

    EMUX_ASM(e.Asm->mov(x86::edi, x86::dword_ptr(x86::ebp, 8)));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -24)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -20)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi, 4), x86::edx));

    const Label remLabel = GetExternal(e, "__emux_rem64");
    EMUX_ASM(e.Asm->lea(x86::edi, x86::ptr(remLabel)));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -32)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -28)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi, 4), x86::edx));
    EMUX_ASM(e.Asm->jmp(done));

    EMUX_ASM(e.Asm->bind(storeZero));
    EMUX_ASM(e.Asm->mov(x86::edi, x86::dword_ptr(x86::ebp, 8)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi), 0));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi, 4), 0));
    EMUX_ASM(e.Asm->lea(x86::edi, x86::ptr(remLabel)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi), 0));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi, 4), 0));

    EMUX_ASM(e.Asm->bind(done));
    EMUX_ASM(e.Asm->add(x86::esp, 32));
    EMUX_ASM(e.Asm->pop(x86::edi));
    EMUX_ASM(e.Asm->pop(x86::esi));
    EMUX_ASM(e.Asm->pop(x86::edx));
    EMUX_ASM(e.Asm->pop(x86::ecx));
    EMUX_ASM(e.Asm->pop(x86::ebx));
    EMUX_ASM(e.Asm->pop(x86::eax));
    EMUX_ASM(e.Asm->pop(x86::ebp));
    EMUX_ASM(e.Asm->ret());
}

void EmitIdiv64Helper(Emitter& e)
{
    if (e.DefinedInternal.contains("__emux_idiv64")) return;
    e.DefinedInternal.insert("__emux_idiv64");

    Label ovDone = e.Asm->new_label();
    Label aPos = e.Asm->new_label();
    Label bPos = e.Asm->new_label();
    Label store = e.Asm->new_label();
    Label remDone = e.Asm->new_label();

    EMUX_ASM(e.Asm->push(x86::ebp));
    EMUX_ASM(e.Asm->mov(x86::ebp, x86::esp));
    EMUX_ASM(e.Asm->push(x86::eax));
    EMUX_ASM(e.Asm->push(x86::ebx));
    EMUX_ASM(e.Asm->push(x86::ecx));
    EMUX_ASM(e.Asm->push(x86::edx));
    EMUX_ASM(e.Asm->push(x86::esi));
    EMUX_ASM(e.Asm->push(x86::edi));
    EMUX_ASM(e.Asm->sub(x86::esp, 32));

    // MIN / -1 -> trap (ud2).
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 20)));
    EMUX_ASM(e.Asm->and_(x86::eax, x86::dword_ptr(x86::ebp, 24)));
    EMUX_ASM(e.Asm->cmp(x86::eax, -1));
    EMUX_ASM(e.Asm->jne(ovDone));
    EMUX_ASM(e.Asm->cmp(x86::dword_ptr(x86::ebp, 16), 0x80000000u));
    EMUX_ASM(e.Asm->jne(ovDone));
    EMUX_ASM(e.Asm->cmp(x86::dword_ptr(x86::ebp, 12), 0));
    EMUX_ASM(e.Asm->jne(ovDone));
    EMUX_ASM(e.Asm->ud2());
    EMUX_ASM(e.Asm->bind(ovDone));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 16)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, 24)));
    EMUX_ASM(e.Asm->xor_(x86::eax, x86::edx));
    EMUX_ASM(e.Asm->sar(x86::eax, 31));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -4), x86::eax));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 16)));
    EMUX_ASM(e.Asm->sar(x86::eax, 31));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -8), x86::eax));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 12)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, 16)));
    EMUX_ASM(e.Asm->test(x86::edx, x86::edx));
    EMUX_ASM(e.Asm->jns(aPos));
    EMUX_ASM(e.Asm->not_(x86::edx));
    EMUX_ASM(e.Asm->neg(x86::eax));
    EMUX_ASM(e.Asm->sbb(x86::edx, -1));
    EMUX_ASM(e.Asm->bind(aPos));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -16), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -12), x86::edx));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, 20)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, 24)));
    EMUX_ASM(e.Asm->test(x86::edx, x86::edx));
    EMUX_ASM(e.Asm->jns(bPos));
    EMUX_ASM(e.Asm->not_(x86::edx));
    EMUX_ASM(e.Asm->neg(x86::eax));
    EMUX_ASM(e.Asm->sbb(x86::edx, -1));
    EMUX_ASM(e.Asm->bind(bPos));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -24), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, -20), x86::edx));

    EMUX_ASM(e.Asm->push(x86::dword_ptr(x86::ebp, -20)));
    EMUX_ASM(e.Asm->push(x86::dword_ptr(x86::ebp, -24)));
    EMUX_ASM(e.Asm->push(x86::dword_ptr(x86::ebp, -12)));
    EMUX_ASM(e.Asm->push(x86::dword_ptr(x86::ebp, -16)));
    EMUX_ASM(e.Asm->lea(x86::eax, x86::ptr(x86::ebp, -32)));
    EMUX_ASM(e.Asm->push(x86::eax));
    EmitCallLabel(e, "__emux_udiv64");
    EMUX_ASM(e.Asm->add(x86::esp, 20));

    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, -32)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, -28)));
    EMUX_ASM(e.Asm->mov(x86::ecx, x86::dword_ptr(x86::ebp, -4)));
    EMUX_ASM(e.Asm->test(x86::ecx, x86::ecx));
    EMUX_ASM(e.Asm->jz(store));
    EMUX_ASM(e.Asm->not_(x86::edx));
    EMUX_ASM(e.Asm->neg(x86::eax));
    EMUX_ASM(e.Asm->sbb(x86::edx, -1));

    EMUX_ASM(e.Asm->bind(store));
    EMUX_ASM(e.Asm->mov(x86::edi, x86::dword_ptr(x86::ebp, 8)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi, 4), x86::edx));

    const Label remLabel = GetExternal(e, "__emux_rem64");
    EMUX_ASM(e.Asm->lea(x86::edi, x86::ptr(remLabel)));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::edi)));
    EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::edi, 4)));
    EMUX_ASM(e.Asm->mov(x86::ecx, x86::dword_ptr(x86::ebp, -8)));
    EMUX_ASM(e.Asm->test(x86::ecx, x86::ecx));
    EMUX_ASM(e.Asm->jz(remDone));
    EMUX_ASM(e.Asm->not_(x86::edx));
    EMUX_ASM(e.Asm->neg(x86::eax));
    EMUX_ASM(e.Asm->sbb(x86::edx, -1));

    EMUX_ASM(e.Asm->bind(remDone));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::edi, 4), x86::edx));

    EMUX_ASM(e.Asm->add(x86::esp, 32));
    EMUX_ASM(e.Asm->pop(x86::edi));
    EMUX_ASM(e.Asm->pop(x86::esi));
    EMUX_ASM(e.Asm->pop(x86::edx));
    EMUX_ASM(e.Asm->pop(x86::ecx));
    EMUX_ASM(e.Asm->pop(x86::ebx));
    EMUX_ASM(e.Asm->pop(x86::eax));
    EMUX_ASM(e.Asm->pop(x86::ebp));
    EMUX_ASM(e.Asm->ret());
}

// ---------------------------------------------------------------------------
// Memoria e blocos
// ---------------------------------------------------------------------------

void EmitAddr(Emitter& e, const Exir::Instruction& inst, FunctionState& state, ObjectFormat fmt)
{
    const Exir::Value& target = inst.Operands[0];

    // Endereco de funcao por simbolo: lea eax, [simbolo].
    if (target.Kind == Exir::ValueKind::None &&
        inst.Extra && !inst.Extra->Text.empty())
    {
        std::string symbol =
            LoweringContext::ReplaceDoublePoints(inst.Extra->Text);
        // Simbolos de funcoes definidas no modulo usam a decoracao da
        // assinatura (stdcall/cdecl), tal como na definicao emitida.
        if (const Exir::Function* function = FindFunction(e, inst.Extra->Text))
        {
            symbol = FunctionSymbol(*function, fmt);
        }
        else if (const Exir::Function* alt = FindFunction(e, symbol))
        {
            symbol = FunctionSymbol(*alt, fmt);
        }
        EMUX_ASM(e.Asm->lea(x86::eax, x86::ptr(GetExternal(e, symbol))));
        StoreScalarAt(e, x86::ptr(x86::ebp, state.Slots.Temp(inst.DstId, 8)), 4, x86::eax);
        return;
    }

    if (target.Kind != Exir::ValueKind::GlobalRef &&
        target.Kind != Exir::ValueKind::External &&
        target.Kind != Exir::ValueKind::LocalSlot &&
        target.Kind != Exir::ValueKind::Temp)
    {
        throw std::runtime_error("addr of non-addressable operand in asmjit x86.");
    }

    const Address addr = ValueAddress(e, target, state);
    state.Addrs[inst.DstId] = addr;

    EMUX_ASM(e.Asm->lea(x86::eax, AddrMem(e, addr)));
    StoreScalarAt(e, x86::ptr(x86::ebp, state.Slots.Temp(inst.DstId, 8)), 4, x86::eax);
}

void EmitGep(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    LoadPointerInto(e, x86::eax, inst.Operands[0], state);
    LoadScalar(e, inst.Operands[1], x86::ecx, state);

    if (inst.Operands[2].Kind == Exir::ValueKind::Constant)
    {
        const std::uint32_t scale = static_cast<std::uint32_t>(inst.Operands[2].Imm);
        if (scale != 1)
        {
            EMUX_ASM(e.Asm->imul(x86::ecx, x86::ecx, static_cast<std::int32_t>(scale)));
        }
    }
    else
    {
        LoadScalar(e, inst.Operands[2], x86::edx, state);
        EMUX_ASM(e.Asm->imul(x86::ecx, x86::edx));
    }
    EMUX_ASM(e.Asm->add(x86::eax, x86::ecx));
    StoreScalarAt(e, x86::ptr(x86::ebp, state.Slots.Temp(inst.DstId, 8)), 4, x86::eax);
}

void EmitLoad(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    const Exir::Value& pointer = inst.Operands[0];

    Address base;
    const std::uint32_t bytes = BytesOf(type);
    const bool direct = TryStaticPointer(e, pointer, state, base) &&
                        (base.IsFrame || (bytes != 3 && bytes <= 4));
    if (!direct)
    {
        LoadPointerInto(e, x86::ecx, pointer, state);
    }

    const x86::Mem mem = direct ? AddrMem(e, base) : x86::ptr(x86::ecx);

    if (IsWide(type))
    {
        x86::Mem lo = mem;
        lo.set_size(4);
        x86::Mem hi = mem;
        hi.add_offset(4);
        hi.set_size(4);
        EMUX_ASM(e.Asm->mov(x86::eax, lo));
        EMUX_ASM(e.Asm->mov(x86::edx, hi));
        IsolateWideIn(e, WidthOf(type), SignedLike(type), x86::edx);
    }
    else
    {
        LoadScalarFrom(e, mem, type, x86::eax, x86::edx);
    }

    StoreResult(e, inst, state);
}

void EmitStore(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    const Exir::Value& value = inst.Operands[0];
    const Exir::Value& pointer = inst.Operands[1];

    Address base;
    const std::uint32_t bytes = BytesOf(type);
    const bool dynamic = !TryStaticPointer(e, pointer, state, base) ||
                         (!base.IsFrame && (bytes == 3 || bytes > 4));
    const bool stashed = dynamic && IsWide(type);
    const std::int32_t stashOffset = state.Slots.Temp(kScratchRight, 8);

    if (dynamic)
    {
        LoadPointerInto(e, x86::ecx, pointer, state);
        if (stashed)
        {
            EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, stashOffset), x86::ecx));
        }
    }

    if (IsWide(type))
    {
        LoadWide(e, value, x86::eax, x86::edx, state);
    }
    else
    {
        LoadScalar(e, value, x86::eax, state);
    }

    if (stashed)
    {
        EMUX_ASM(e.Asm->mov(x86::ecx, x86::dword_ptr(x86::ebp, stashOffset)));
    }

    const x86::Mem target = dynamic ? x86::ptr(x86::ecx) : AddrMem(e, base);
    if (IsWide(type))
    {
        StoreWideAt(e, target, BytesOf(type));
        return;
    }

    StoreScalarAt(e, target, BytesOf(type), x86::eax);
}

void EmitAtomicLoad(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    const std::uint32_t bytes = AtomicBytes(type);
    const Exir::Value& pointer = inst.Operands[0];

    if (bytes == 8)
    {
        // i386 nao tem carga atomica de 64 bits. CMPXCHG8B com desejado igual
        // ao esperado devolve o valor da memoria sem o alterar.
        EMUX_ASM(e.Asm->push(x86::ebx));
        EMUX_ASM(e.Asm->push(x86::esi));
        LoadPointerInto(e, x86::esi, pointer, state);
        EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
        EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
        const Label loop = e.Asm->new_label();
        EMUX_ASM(e.Asm->bind(loop));
        EMUX_ASM(e.Asm->mov(x86::ebx, x86::eax));
        EMUX_ASM(e.Asm->mov(x86::ecx, x86::edx));
        x86::Mem m = x86::ptr(x86::esi);
        m.set_size(8);
        EMUX_ASM(e.Asm->lock().cmpxchg8b(m));
        EMUX_ASM(e.Asm->jne(loop));
        EMUX_ASM(e.Asm->pop(x86::esi));
        EMUX_ASM(e.Asm->pop(x86::ebx));
        IsolateWideIn(e, WidthOf(type), SignedLike(type), x86::edx);
        StoreResult(e, inst, state);
        return;
    }

    Address base;
    const bool direct = TryStaticPointer(e, pointer, state, base);
    if (!direct)
    {
        LoadPointerInto(e, x86::ecx, pointer, state);
    }
    const x86::Mem mem = direct ? AddrMem(e, base) : x86::ptr(x86::ecx);
    LoadScalarFrom(e, mem, type, x86::eax, x86::edx);
    StoreResult(e, inst, state);
}

void EmitAtomicStore(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    const std::uint32_t bytes = AtomicBytes(type);
    const Exir::Value& value = inst.Operands[0];
    const Exir::Value& pointer = inst.Operands[1];

    if (bytes == 8)
    {
        // Ciclo CMPXCHG8B: a primeira falha carrega o valor actual em
        // EDX:EAX e a tentativa seguinte grava o desejado em ECX:EBX.
        EMUX_ASM(e.Asm->push(x86::ebx));
        EMUX_ASM(e.Asm->push(x86::esi));
        LoadPointerInto(e, x86::esi, pointer, state);
        LoadWide(e, value, x86::eax, x86::edx, state);
        EMUX_ASM(e.Asm->mov(x86::ebx, x86::eax));
        EMUX_ASM(e.Asm->mov(x86::ecx, x86::edx));
        EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
        EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
        const Label loop = e.Asm->new_label();
        EMUX_ASM(e.Asm->bind(loop));
        x86::Mem m = x86::ptr(x86::esi);
        m.set_size(8);
        EMUX_ASM(e.Asm->lock().cmpxchg8b(m));
        EMUX_ASM(e.Asm->jne(loop));
        EMUX_ASM(e.Asm->pop(x86::esi));
        EMUX_ASM(e.Asm->pop(x86::ebx));
        return;
    }

    Address base;
    const bool dynamic = !TryStaticPointer(e, pointer, state, base);
    if (dynamic)
    {
        LoadPointerInto(e, x86::ecx, pointer, state);
    }
    LoadScalar(e, value, x86::eax, state);
    const x86::Mem target = dynamic ? x86::ptr(x86::ecx) : AddrMem(e, base);
    StoreScalarAt(e, target, bytes, x86::eax);
}

void EmitAtomicExchange(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    const std::uint32_t bytes = AtomicBytes(type);
    const Exir::Value& pointer = inst.Operands[0];
    const Exir::Value& value = inst.Operands[1];

    if (bytes == 8)
    {
        // Ciclo CMPXCHG8B: ECX:EBX = novo valor, EDX:EAX = esperado (zero
        // inicial); no sucesso EDX:EAX contem o valor antigo da memoria.
        EMUX_ASM(e.Asm->push(x86::ebx));
        EMUX_ASM(e.Asm->push(x86::esi));
        LoadPointerInto(e, x86::esi, pointer, state);
        LoadWide(e, value, x86::eax, x86::edx, state);
        EMUX_ASM(e.Asm->mov(x86::ebx, x86::eax));
        EMUX_ASM(e.Asm->mov(x86::ecx, x86::edx));
        EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
        EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
        const Label loop = e.Asm->new_label();
        EMUX_ASM(e.Asm->bind(loop));
        x86::Mem m = x86::ptr(x86::esi);
        m.set_size(8);
        EMUX_ASM(e.Asm->lock().cmpxchg8b(m));
        EMUX_ASM(e.Asm->jne(loop));
        EMUX_ASM(e.Asm->pop(x86::esi));
        EMUX_ASM(e.Asm->pop(x86::ebx));
        IsolateWideIn(e, WidthOf(type), SignedLike(type), x86::edx);
        StoreResult(e, inst, state);
        return;
    }

    // XCHG mem, reg e implicitamente atomico; EAX recebe o valor antigo.
    LoadPointerInto(e, x86::ecx, pointer, state);
    LoadScalar(e, value, x86::eax, state);
    const x86::Gp swapReg = bytes == 1 ? x86::al : bytes == 2 ? x86::ax : x86::eax;
    x86::Mem mem = x86::ptr(x86::ecx);
    mem.set_size(bytes);
    EMUX_ASM(e.Asm->xchg(mem, swapReg));
    IsolateScalar(e, WidthOf(type), SignedLike(type), x86::eax);
    StoreResult(e, inst, state);
}

void EmitAtomicCas(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type valueType = AtomicValueType(inst);
    const std::uint32_t bytes = AtomicBytes(valueType);
    const Exir::Value& pointer = inst.Operands[0];
    const Exir::Value& expected = inst.Operands[1];
    const Exir::Value& desired = inst.Operands[2];

    if (bytes == 8)
    {
        EMUX_ASM(e.Asm->push(x86::ebx));
        EMUX_ASM(e.Asm->push(x86::esi));
        LoadPointerInto(e, x86::esi, pointer, state);

        // Guarda o desejado num slot para o carregar so depois do esperado,
        // sem o IsolateWideIn (que usa ECX como scratch) o estragar.
        const std::int32_t scratch = state.Slots.Temp(kScratchRight, 8);
        LoadWide(e, desired, x86::eax, x86::edx, state);
        EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, scratch), x86::eax));
        EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, scratch + 4), x86::edx));
        LoadWide(e, expected, x86::eax, x86::edx, state);
        EMUX_ASM(e.Asm->mov(x86::ebx, x86::dword_ptr(x86::ebp, scratch)));
        EMUX_ASM(e.Asm->mov(x86::ecx, x86::dword_ptr(x86::ebp, scratch + 4)));

        x86::Mem m = x86::ptr(x86::esi);
        m.set_size(8);
        EMUX_ASM(e.Asm->lock().cmpxchg8b(m));
        EMUX_ASM(e.Asm->setz(x86::al));
        EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
        EMUX_ASM(e.Asm->pop(x86::esi));
        EMUX_ASM(e.Asm->pop(x86::ebx));
        StoreResult(e, inst, state);
        return;
    }

    // ECX = ponteiro, EAX = esperado, EDX = desejado. As cargas de 1/2/4
    // bytes nao usam o registo de scratch, por isso ECX sobrevive.
    LoadPointerInto(e, x86::ecx, pointer, state);
    LoadScalar(e, expected, x86::eax, state);
    LoadScalar(e, desired, x86::edx, state);

    const x86::Gp desiredReg = bytes == 1 ? x86::dl : bytes == 2 ? x86::dx : x86::edx;
    x86::Mem mem = x86::ptr(x86::ecx);
    mem.set_size(bytes);
    EMUX_ASM(e.Asm->lock().cmpxchg(mem, desiredReg));
    EMUX_ASM(e.Asm->setz(x86::al));
    EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
    StoreResult(e, inst, state);
}

void EmitBlockOperation(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Value& count = inst.Operands[2];

    if (inst.Op == Exir::OpCode::Memcpy)
    {
        EMUX_ASM(e.Asm->push(x86::esi));
        EMUX_ASM(e.Asm->push(x86::edi));
        LoadPointerInto(e, x86::edi, inst.Operands[0], state);
        LoadPointerInto(e, x86::esi, inst.Operands[1], state);
        if (count.Kind == Exir::ValueKind::Constant)
        {
            EMUX_ASM(e.Asm->mov(x86::ecx, static_cast<std::uint32_t>(count.Imm)));
        }
        else
        {
            LoadScalar(e, count, x86::ecx, state);
        }
        EMUX_ASM(e.Asm->rep().movsb());
        EMUX_ASM(e.Asm->pop(x86::edi));
        EMUX_ASM(e.Asm->pop(x86::esi));
        return;
    }

    EMUX_ASM(e.Asm->push(x86::edi));
    LoadPointerInto(e, x86::edi, inst.Operands[0], state);
    LoadScalar(e, inst.Operands[1], x86::eax, state);
    if (count.Kind == Exir::ValueKind::Constant)
    {
        EMUX_ASM(e.Asm->mov(x86::ecx, static_cast<std::uint32_t>(count.Imm)));
    }
    else
    {
        LoadScalar(e, count, x86::ecx, state);
    }
    EMUX_ASM(e.Asm->rep().stosb());
    EMUX_ASM(e.Asm->pop(x86::edi));
}

void EmitMemcmp(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Value& count = inst.Operands[2];

    Label equal = e.Asm->new_label();
    Label end = e.Asm->new_label();

    EMUX_ASM(e.Asm->push(x86::esi));
    EMUX_ASM(e.Asm->push(x86::edi));
    LoadPointerInto(e, x86::esi, inst.Operands[0], state);
    LoadPointerInto(e, x86::edi, inst.Operands[1], state);
    if (count.Kind == Exir::ValueKind::Constant)
    {
        EMUX_ASM(e.Asm->mov(x86::ecx, static_cast<std::uint32_t>(count.Imm)));
    }
    else
    {
        LoadScalar(e, count, x86::ecx, state);
    }
    EMUX_ASM(e.Asm->test(x86::ecx, x86::ecx));
    EMUX_ASM(e.Asm->je(equal));
    EMUX_ASM(e.Asm->repe().cmpsb());
    EMUX_ASM(e.Asm->je(equal));
    EMUX_ASM(e.Asm->mov(x86::eax, 1));
    EMUX_ASM(e.Asm->mov(x86::edx, -1));
    EMUX_ASM(e.Asm->cmovc(x86::eax, x86::edx));
    EMUX_ASM(e.Asm->jmp(end));
    EMUX_ASM(e.Asm->bind(equal));
    EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
    EMUX_ASM(e.Asm->bind(end));
    EMUX_ASM(e.Asm->pop(x86::edi));
    EMUX_ASM(e.Asm->pop(x86::esi));

    StoreResult(e, inst, state);
}

// ---------------------------------------------------------------------------
// Aritmetica, shifts, unarios e comparacoes
// ---------------------------------------------------------------------------

Address MaterializeWide(Emitter& e, const Exir::Value& value, std::uint32_t scratchId,
                        FunctionState& state)
{
    if (value.Kind != Exir::ValueKind::Constant &&
        value.Kind != Exir::ValueKind::GlobalRef &&
        value.Kind != Exir::ValueKind::External &&
        IsWide(value.Ty))
    {
        return ValueAddress(e, value, state);
    }

    const std::int32_t offset = state.Slots.Temp(scratchId, 8);
    LoadWide(e, value, x86::eax, x86::edx, state);
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, offset), x86::eax));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, offset + 4), x86::edx));
    return Address{ true, offset, {} };
}

void EmitWideMultiply(Emitter& e, const Address& a, const Address& b, FunctionState& state)
{
    const std::int32_t carry = state.Slots.Temp(kScratchCarry, 8);
    const std::int32_t low = state.Slots.Temp(kScratchLow, 8);

    EMUX_ASM(e.Asm->mov(x86::eax, AddrMem(e, a, 0)));
    EMUX_ASM(e.Asm->mov(x86::ecx, AddrMem(e, b, 0)));
    EMUX_ASM(e.Asm->mul(x86::ecx));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, carry), x86::edx));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, low), x86::eax));

    EMUX_ASM(e.Asm->mov(x86::eax, AddrMem(e, a, 4)));
    EMUX_ASM(e.Asm->mul(x86::ecx));
    EMUX_ASM(e.Asm->add(x86::eax, x86::dword_ptr(x86::ebp, carry)));
    EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, carry), x86::eax));

    EMUX_ASM(e.Asm->mov(x86::eax, AddrMem(e, a, 0)));
    EMUX_ASM(e.Asm->mov(x86::ecx, AddrMem(e, b, 4)));
    EMUX_ASM(e.Asm->mul(x86::ecx));
    EMUX_ASM(e.Asm->add(x86::eax, x86::dword_ptr(x86::ebp, carry)));

    EMUX_ASM(e.Asm->mov(x86::edx, x86::eax));
    EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, low)));
}

void EmitWideDivRem(Emitter& e, const Exir::Instruction& inst, const Address& a, const Address& b,
                    bool isSigned, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    const bool wantsRemainder = inst.Op == Exir::OpCode::URem || inst.Op == Exir::OpCode::SRem;
    const std::int32_t dstOffset = state.Slots.Temp(inst.DstId, 8);

    x86::Mem bHi = AddrMem(e, b, 4); bHi.set_size(4);
    x86::Mem bLo = AddrMem(e, b, 0); bLo.set_size(4);
    x86::Mem aHi = AddrMem(e, a, 4); aHi.set_size(4);
    x86::Mem aLo = AddrMem(e, a, 0); aLo.set_size(4);

    EMUX_ASM(e.Asm->push(bHi));
    EMUX_ASM(e.Asm->push(bLo));
    EMUX_ASM(e.Asm->push(aHi));
    EMUX_ASM(e.Asm->push(aLo));
    EMUX_ASM(e.Asm->lea(x86::eax, x86::ptr(x86::ebp, dstOffset)));
    EMUX_ASM(e.Asm->push(x86::eax));

    e.NeedsUdiv64 = true;
    if (isSigned)
    {
        e.NeedsIdiv64 = true;
        EmitCallLabel(e, "__emux_idiv64");
    }
    else
    {
        EmitCallLabel(e, "__emux_udiv64");
    }
    EMUX_ASM(e.Asm->add(x86::esp, 20));

    if (wantsRemainder)
    {
        const Label remLabel = GetExternal(e, "__emux_rem64");
        EMUX_ASM(e.Asm->lea(x86::ecx, x86::ptr(remLabel)));
        EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ecx)));
        EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ecx, 4)));
    }
    else
    {
        EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, dstOffset)));
        EMUX_ASM(e.Asm->mov(x86::edx, x86::dword_ptr(x86::ebp, dstOffset + 4)));
    }

    if (IsWide(type))
    {
        IsolateWideIn(e, WidthOf(type), SignedLike(type), x86::edx);
    }

    StoreResult(e, inst, state);
}

void EmitBinary(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;

    if (IsWide(type))
    {
        const Address a = MaterializeWide(e, inst.Operands[0], kScratchLow, state);
        const Address b = MaterializeWide(e, inst.Operands[1], kScratchRight, state);

        x86::Mem aLo = AddrMem(e, a, 0); aLo.set_size(4);
        x86::Mem aHi = AddrMem(e, a, 4); aHi.set_size(4);
        x86::Mem bLo = AddrMem(e, b, 0); bLo.set_size(4);
        x86::Mem bHi = AddrMem(e, b, 4); bHi.set_size(4);

        switch (inst.Op)
        {
            case Exir::OpCode::Add:
                EMUX_ASM(e.Asm->mov(x86::eax, aLo));
                EMUX_ASM(e.Asm->mov(x86::edx, aHi));
                EMUX_ASM(e.Asm->add(x86::eax, bLo));
                EMUX_ASM(e.Asm->adc(x86::edx, bHi));
                break;
            case Exir::OpCode::Sub:
                EMUX_ASM(e.Asm->mov(x86::eax, aLo));
                EMUX_ASM(e.Asm->mov(x86::edx, aHi));
                EMUX_ASM(e.Asm->sub(x86::eax, bLo));
                EMUX_ASM(e.Asm->sbb(x86::edx, bHi));
                break;
            case Exir::OpCode::And:
                EMUX_ASM(e.Asm->mov(x86::eax, aLo));
                EMUX_ASM(e.Asm->mov(x86::edx, aHi));
                EMUX_ASM(e.Asm->and_(x86::eax, bLo));
                EMUX_ASM(e.Asm->and_(x86::edx, bHi));
                break;
            case Exir::OpCode::Or:
                EMUX_ASM(e.Asm->mov(x86::eax, aLo));
                EMUX_ASM(e.Asm->mov(x86::edx, aHi));
                EMUX_ASM(e.Asm->or_(x86::eax, bLo));
                EMUX_ASM(e.Asm->or_(x86::edx, bHi));
                break;
            case Exir::OpCode::Xor:
                EMUX_ASM(e.Asm->mov(x86::eax, aLo));
                EMUX_ASM(e.Asm->mov(x86::edx, aHi));
                EMUX_ASM(e.Asm->xor_(x86::eax, bLo));
                EMUX_ASM(e.Asm->xor_(x86::edx, bHi));
                break;
            case Exir::OpCode::Mul:
                EmitWideMultiply(e, a, b, state);
                break;
            case Exir::OpCode::UDiv:
            case Exir::OpCode::URem:
                EmitWideDivRem(e, inst, a, b, false, state);
                return;
            case Exir::OpCode::SDiv:
            case Exir::OpCode::SRem:
                EmitWideDivRem(e, inst, a, b, true, state);
                return;
            default:
                throw std::runtime_error(std::string("invalid wide op in asmjit x86: ") + OpName(inst.Op));
        }

        StoreResult(e, inst, state);
        return;
    }

    LoadScalar(e, inst.Operands[0], x86::eax, state);
    LoadScalar(e, inst.Operands[1], x86::ecx, state);

    const bool isDiv = inst.Op == Exir::OpCode::UDiv || inst.Op == Exir::OpCode::SDiv ||
                       inst.Op == Exir::OpCode::URem || inst.Op == Exir::OpCode::SRem;
    if (isDiv)
    {
        const bool isSigned = inst.Op == Exir::OpCode::SDiv || inst.Op == Exir::OpCode::SRem;
        const std::uint32_t bits = WidthOf(type);
        const Exir::Value& right = inst.Operands[1];
        const bool divisorKnown = right.Kind == Exir::ValueKind::Constant;
        const std::uint64_t divisorImm = right.Imm & LowMask(bits);

        if (!divisorKnown || divisorImm == 0)
        {
            Label ok = e.Asm->new_label();
            EMUX_ASM(e.Asm->test(x86::ecx, x86::ecx));
            EMUX_ASM(e.Asm->jnz(ok));
            EMUX_ASM(e.Asm->ud2());
            EMUX_ASM(e.Asm->bind(ok));
        }

        if (isSigned && (!divisorKnown || divisorImm == LowMask(bits)))
        {
            const std::uint32_t minPattern =
                bits >= 32 ? 0x80000000u : static_cast<std::uint32_t>(-(1 << (bits - 1)));
            Label ok = e.Asm->new_label();
            EMUX_ASM(e.Asm->cmp(x86::ecx, -1));
            EMUX_ASM(e.Asm->jne(ok));
            EMUX_ASM(e.Asm->cmp(x86::eax, minPattern));
            EMUX_ASM(e.Asm->jne(ok));
            EMUX_ASM(e.Asm->ud2());
            EMUX_ASM(e.Asm->bind(ok));
        }
    }

    switch (inst.Op)
    {
        case Exir::OpCode::Add: EMUX_ASM(e.Asm->add(x86::eax, x86::ecx)); break;
        case Exir::OpCode::Sub: EMUX_ASM(e.Asm->sub(x86::eax, x86::ecx)); break;
        case Exir::OpCode::Mul: EMUX_ASM(e.Asm->imul(x86::eax, x86::ecx)); break;
        case Exir::OpCode::And: EMUX_ASM(e.Asm->and_(x86::eax, x86::ecx)); break;
        case Exir::OpCode::Or:  EMUX_ASM(e.Asm->or_(x86::eax, x86::ecx)); break;
        case Exir::OpCode::Xor: EMUX_ASM(e.Asm->xor_(x86::eax, x86::ecx)); break;
        case Exir::OpCode::UDiv:
            EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
            EMUX_ASM(e.Asm->div(x86::ecx));
            break;
        case Exir::OpCode::URem:
            EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
            EMUX_ASM(e.Asm->div(x86::ecx));
            EMUX_ASM(e.Asm->mov(x86::eax, x86::edx));
            break;
        case Exir::OpCode::SDiv:
            EMUX_ASM(e.Asm->cdq());
            EMUX_ASM(e.Asm->idiv(x86::ecx));
            break;
        case Exir::OpCode::SRem:
            EMUX_ASM(e.Asm->cdq());
            EMUX_ASM(e.Asm->idiv(x86::ecx));
            EMUX_ASM(e.Asm->mov(x86::eax, x86::edx));
            break;
        default:
            throw std::runtime_error(std::string("invalid binary op in asmjit x86: ") + OpName(inst.Op));
    }

    StoreResult(e, inst, state);
}

void EmitShift(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    if (IsWide(type))
    {
        const Address value = MaterializeWide(e, inst.Operands[0], kScratchLow, state);
        LoadScalar(e, inst.Operands[1], x86::ecx, state);

        EMUX_ASM(e.Asm->mov(x86::eax, AddrMem(e, value, 0)));
        EMUX_ASM(e.Asm->mov(x86::edx, AddrMem(e, value, 4)));

        if (inst.Op == Exir::OpCode::Shl)
        {
            Label lowOnly = e.Asm->new_label();
            Label done = e.Asm->new_label();
            EMUX_ASM(e.Asm->test(x86::cl, 32));
            EMUX_ASM(e.Asm->jz(lowOnly));
            EMUX_ASM(e.Asm->mov(x86::edx, x86::eax));
            EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
            EMUX_ASM(e.Asm->shl(x86::edx, x86::cl));
            EMUX_ASM(e.Asm->jmp(done));
            EMUX_ASM(e.Asm->bind(lowOnly));
            EMUX_ASM(e.Asm->shld(x86::edx, x86::eax, x86::cl));
            EMUX_ASM(e.Asm->shl(x86::eax, x86::cl));
            EMUX_ASM(e.Asm->bind(done));
        }
        else
        {
            const bool arith = inst.Op == Exir::OpCode::AShr;
            Label highOnly = e.Asm->new_label();
            Label done = e.Asm->new_label();
            EMUX_ASM(e.Asm->test(x86::cl, 32));
            EMUX_ASM(e.Asm->jz(highOnly));
            EMUX_ASM(e.Asm->mov(x86::eax, x86::edx));
            if (arith)
            {
                EMUX_ASM(e.Asm->sar(x86::eax, x86::cl));
                EMUX_ASM(e.Asm->sar(x86::edx, 31));
            }
            else
            {
                EMUX_ASM(e.Asm->shr(x86::eax, x86::cl));
                EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
            }
            EMUX_ASM(e.Asm->jmp(done));
            EMUX_ASM(e.Asm->bind(highOnly));
            EMUX_ASM(e.Asm->shrd(x86::eax, x86::edx, x86::cl));
            if (arith) EMUX_ASM(e.Asm->sar(x86::edx, x86::cl));
            else EMUX_ASM(e.Asm->shr(x86::edx, x86::cl));
            EMUX_ASM(e.Asm->bind(done));
        }

        StoreResult(e, inst, state);
        return;
    }

    LoadScalar(e, inst.Operands[0], x86::eax, state);
    LoadScalar(e, inst.Operands[1], x86::ecx, state);

    switch (inst.Op)
    {
        case Exir::OpCode::Shl:  EMUX_ASM(e.Asm->shl(x86::eax, x86::cl)); break;
        case Exir::OpCode::LShr: EMUX_ASM(e.Asm->shr(x86::eax, x86::cl)); break;
        case Exir::OpCode::AShr: EMUX_ASM(e.Asm->sar(x86::eax, x86::cl)); break;
        default:
            throw std::runtime_error(std::string("invalid shift op in asmjit x86: ") + OpName(inst.Op));
    }

    StoreResult(e, inst, state);
}

void EmitUnary(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type type = inst.ResultTy;
    if (IsWide(type))
    {
        LoadWide(e, inst.Operands[0], x86::eax, x86::edx, state);
        if (inst.Op == Exir::OpCode::Neg)
        {
            EMUX_ASM(e.Asm->not_(x86::edx));
            EMUX_ASM(e.Asm->neg(x86::eax));
            EMUX_ASM(e.Asm->sbb(x86::edx, -1));
        }
        else
        {
            EMUX_ASM(e.Asm->not_(x86::eax));
            EMUX_ASM(e.Asm->not_(x86::edx));
        }
        StoreResult(e, inst, state);
        return;
    }

    LoadScalar(e, inst.Operands[0], x86::eax, state);
    if (inst.Op == Exir::OpCode::Neg) EMUX_ASM(e.Asm->neg(x86::eax));
    else EMUX_ASM(e.Asm->not_(x86::eax));
    StoreResult(e, inst, state);
}

void EmitCompare(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type leftType = inst.Operands[0].Ty;
    const Exir::Type rightType = inst.Operands[1].Ty;

    if (IsWide(leftType) || IsWide(rightType))
    {
        const Address a = MaterializeWide(e, inst.Operands[0], kScratchLow, state);
        const Address b = MaterializeWide(e, inst.Operands[1], kScratchRight, state);

        x86::Mem aLo = AddrMem(e, a, 0); aLo.set_size(4);
        x86::Mem aHi = AddrMem(e, a, 4); aHi.set_size(4);
        x86::Mem bLo = AddrMem(e, b, 0); bLo.set_size(4);
        x86::Mem bHi = AddrMem(e, b, 4); bHi.set_size(4);

        if (inst.Op == Exir::OpCode::CmpEq || inst.Op == Exir::OpCode::CmpNe)
        {
            EMUX_ASM(e.Asm->mov(x86::eax, aLo));
            EMUX_ASM(e.Asm->xor_(x86::eax, bLo));
            EMUX_ASM(e.Asm->mov(x86::edx, aHi));
            EMUX_ASM(e.Asm->xor_(x86::edx, bHi));
            EMUX_ASM(e.Asm->or_(x86::eax, x86::edx));
            if (inst.Op == Exir::OpCode::CmpEq) EMUX_ASM(e.Asm->sete(x86::al));
            else EMUX_ASM(e.Asm->setne(x86::al));
            EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
            StoreResult(e, inst, state);
            return;
        }

        Label decide = e.Asm->new_label();
        EMUX_ASM(e.Asm->mov(x86::edx, aHi));
        EMUX_ASM(e.Asm->cmp(x86::edx, bHi));
        EMUX_ASM(e.Asm->jne(decide));
        EMUX_ASM(e.Asm->mov(x86::eax, aLo));
        EMUX_ASM(e.Asm->cmp(x86::eax, bLo));

        // Low dword comparison is always unsigned; high dword determines signedness.
        Label done = e.Asm->new_label();
        switch (inst.Op)
        {
            case Exir::OpCode::CmpUlt:
            case Exir::OpCode::CmpSlt: EMUX_ASM(e.Asm->setb(x86::al)); break;
            case Exir::OpCode::CmpUle:
            case Exir::OpCode::CmpSle: EMUX_ASM(e.Asm->setbe(x86::al)); break;
            case Exir::OpCode::CmpUgt:
            case Exir::OpCode::CmpSgt: EMUX_ASM(e.Asm->seta(x86::al)); break;
            case Exir::OpCode::CmpUge:
            case Exir::OpCode::CmpSge: EMUX_ASM(e.Asm->setae(x86::al)); break;
            default: break;
        }
        EMUX_ASM(e.Asm->jmp(done));

        EMUX_ASM(e.Asm->bind(decide));
        switch (inst.Op)
        {
            case Exir::OpCode::CmpUlt:
            case Exir::OpCode::CmpUle: EMUX_ASM(e.Asm->setb(x86::al)); break;
            case Exir::OpCode::CmpUgt:
            case Exir::OpCode::CmpUge: EMUX_ASM(e.Asm->seta(x86::al)); break;
            case Exir::OpCode::CmpSlt:
            case Exir::OpCode::CmpSle: EMUX_ASM(e.Asm->setl(x86::al)); break;
            case Exir::OpCode::CmpSgt:
            case Exir::OpCode::CmpSge: EMUX_ASM(e.Asm->setg(x86::al)); break;
            default: break;
        }
        EMUX_ASM(e.Asm->bind(done));
        EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
        StoreResult(e, inst, state);
        return;
    }

    LoadScalar(e, inst.Operands[0], x86::eax, state);
    LoadScalar(e, inst.Operands[1], x86::ecx, state);
    EMUX_ASM(e.Asm->cmp(x86::eax, x86::ecx));

    switch (inst.Op)
    {
        case Exir::OpCode::CmpEq:  EMUX_ASM(e.Asm->sete(x86::al)); break;
        case Exir::OpCode::CmpNe:  EMUX_ASM(e.Asm->setne(x86::al)); break;
        case Exir::OpCode::CmpUlt: EMUX_ASM(e.Asm->setb(x86::al)); break;
        case Exir::OpCode::CmpSlt: EMUX_ASM(e.Asm->setl(x86::al)); break;
        case Exir::OpCode::CmpUle: EMUX_ASM(e.Asm->setbe(x86::al)); break;
        case Exir::OpCode::CmpSle: EMUX_ASM(e.Asm->setle(x86::al)); break;
        case Exir::OpCode::CmpUgt: EMUX_ASM(e.Asm->seta(x86::al)); break;
        case Exir::OpCode::CmpSgt: EMUX_ASM(e.Asm->setg(x86::al)); break;
        case Exir::OpCode::CmpUge: EMUX_ASM(e.Asm->setae(x86::al)); break;
        case Exir::OpCode::CmpSge: EMUX_ASM(e.Asm->setge(x86::al)); break;
        default: break;
    }

    EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
    StoreResult(e, inst, state);
}

void EmitConversion(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    const Exir::Type from = inst.Operands[0].Ty;
    const Exir::Type to = inst.ResultTy;
    const std::uint32_t fromBits = WidthOf(from);
    const std::uint32_t toBits = WidthOf(to);
    const bool toWide = toBits > 32;
    const bool fromWide = fromBits > 32;

    if (from.IsFloat() || from.IsFixed() || to.IsFloat() || to.IsFixed())
    {
        throw std::runtime_error("float/fixed conversion requires x86_64; no runtime on x86.");
    }

    switch (inst.Op)
    {
        case Exir::OpCode::Trunc:
            if (fromWide)
            {
                LoadWide(e, inst.Operands[0], x86::eax, x86::edx, state);
                if (toWide) IsolateWideIn(e, toBits, SignedLike(to), x86::edx);
            }
            else
            {
                LoadScalar(e, inst.Operands[0], x86::eax, state);
                IsolateScalar(e, toBits, SignedLike(to), x86::eax);
            }
            break;

        case Exir::OpCode::SExt:
        case Exir::OpCode::ZExt:
        {
            const bool sign = inst.Op == Exir::OpCode::SExt && SignedLike(from);
            if (fromWide)
            {
                LoadWide(e, inst.Operands[0], x86::eax, x86::edx, state);
                IsolateWideIn(e, fromBits, sign, x86::edx);
                break;
            }

            LoadScalar(e, inst.Operands[0], x86::eax, state);
            if (!toWide) break;

            if (fromBits < 32 && sign)
            {
                const std::uint32_t shift = 32 - fromBits;
                EMUX_ASM(e.Asm->shl(x86::eax, shift));
                EMUX_ASM(e.Asm->sar(x86::eax, shift));
            }
            if (sign) EMUX_ASM(e.Asm->cdq());
            else EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
            break;
        }

        case Exir::OpCode::BitCast:
        case Exir::OpCode::Conv:
        {
            if (fromWide)
            {
                LoadWide(e, inst.Operands[0], x86::eax, x86::edx, state);
                if (!toWide) IsolateScalar(e, toBits, SignedLike(to), x86::eax);
                else IsolateWideIn(e, toBits, SignedLike(to), x86::edx);
                break;
            }

            LoadScalar(e, inst.Operands[0], x86::eax, state);
            if (!toWide) break;

            if (SignedLike(from) && fromBits < 32)
            {
                const std::uint32_t shift = 32 - fromBits;
                EMUX_ASM(e.Asm->shl(x86::eax, shift));
                EMUX_ASM(e.Asm->sar(x86::eax, shift));
            }
            if (SignedLike(from)) EMUX_ASM(e.Asm->cdq());
            else EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
            break;
        }

        default:
            throw std::runtime_error(std::string("invalid conversion in asmjit x86: ") + OpName(inst.Op));
    }

    StoreResult(e, inst, state);
}

// ---------------------------------------------------------------------------
// Chamadas (cdecl, stdcall, fastcall)
// ---------------------------------------------------------------------------

struct PendingArgument
{
    const Exir::Value* Value = nullptr;
    std::uint32_t Bytes = 4;
};

std::string CallTarget(const Emitter& e, const Exir::Instruction& inst, std::uint32_t& stackBytes,
                       Abi& abi, ObjectFormat fmt)
{
    const std::string& name = inst.Extra->Text;

    if (const Exir::Function* function = FindFunction(e, name))
    {
        abi = function->Convention;
        std::vector<std::uint32_t> sizes;
        for (std::size_t i = 0; i < inst.Extra->Arguments.size(); ++i)
        {
            const Exir::Type type = i < function->Parameters.size()
                ? function->Parameters[i].Ty
                : inst.Extra->Arguments[i].Ty;
            sizes.push_back(SlotBytes(type));
        }
        stackBytes = PushedBytes(sizes, abi);
        return MangleSymbol(function->Name, abi, fmt);
    }

    if (const Exir::Import* import = FindImport(e, name))
    {
        abi = import->Convention;
        std::vector<std::uint32_t> sizes;
        for (const Exir::Value& arg : inst.Extra->Arguments)
        {
            sizes.push_back(SlotBytes(arg.Ty));
        }
        stackBytes = PushedBytes(sizes, abi);
        return MangleSymbol(import->Symbol, abi, fmt);
    }

    abi = Abi::Cdecl;
    std::vector<std::uint32_t> sizes;
    for (const Exir::Value& arg : inst.Extra->Arguments)
    {
        sizes.push_back(SlotBytes(arg.Ty));
    }
    stackBytes = PushedBytes(sizes, abi);
    return MangleSymbol(name, abi, fmt);
}

void PushArgument(Emitter& e, const PendingArgument& arg, FunctionState& state)
{
    const Exir::Value& value = *arg.Value;
    const bool wide = arg.Bytes > 4;

    if (value.Kind == Exir::ValueKind::Constant)
    {
        const std::uint64_t imm = Canonicalize(value.Imm, value.Ty);
        if (wide)
        {
            EMUX_ASM(e.Asm->push(static_cast<std::uint32_t>(imm >> 32)));
        }
        EMUX_ASM(e.Asm->push(static_cast<std::uint32_t>(imm & 0xFFFFFFFFull)));
        return;
    }

    if (wide && IsWide(value.Ty))
    {
        LoadWide(e, value, x86::eax, x86::edx, state);
        EMUX_ASM(e.Asm->push(x86::edx));
        EMUX_ASM(e.Asm->push(x86::eax));
        return;
    }

    LoadScalar(e, value, x86::eax, state);
    if (wide)
    {
        if (SignedLike(value.Ty)) EMUX_ASM(e.Asm->cdq());
        else EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
        EMUX_ASM(e.Asm->push(x86::edx));
    }
    EMUX_ASM(e.Asm->push(x86::eax));
}

void EmitCall(Emitter& e, const Exir::Instruction& inst, FunctionState& state, ObjectFormat fmt)
{
    if (!inst.Extra || inst.Extra->Text.empty())
    {
        throw std::runtime_error("call without target symbol in asmjit x86.");
    }

    std::uint32_t stackBytes = 0;
    Abi abi = Abi::Cdecl;
    const std::string symbol = CallTarget(e, inst, stackBytes, abi, fmt);
    const Exir::Function* callee = FindFunction(e, inst.Extra->Text);

    std::vector<PendingArgument> registerArgs;
    std::vector<PendingArgument> stackArgs;
    int registers = 0;

    for (std::size_t i = 0; i < inst.Extra->Arguments.size(); ++i)
    {
        const Exir::Value& value = inst.Extra->Arguments[i];
        Exir::Type as = value.Ty;
        if (callee && i < callee->Parameters.size())
        {
            as = callee->Parameters[i].Ty;
        }

        const std::uint32_t bytes = SlotBytes(as);
        if (abi == Abi::Fastcall && registers < 2 && bytes <= 4)
        {
            registerArgs.push_back(PendingArgument{ &value, bytes });
            ++registers;
            continue;
        }

        stackArgs.push_back(PendingArgument{ &value, bytes });
    }

    for (auto it = stackArgs.rbegin(); it != stackArgs.rend(); ++it)
    {
        PushArgument(e, *it, state);
    }

    const std::int32_t stashOffset = state.Slots.Temp(kScratchRight, 8);
    for (std::size_t i = 0; i < registerArgs.size(); ++i)
    {
        const x86::Gp reg = (i == 0) ? x86::ecx : x86::edx;
        LoadScalar(e, *registerArgs[i].Value, reg, state);
        if (i == 0 && registerArgs.size() > 1)
        {
            EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, stashOffset), x86::ecx));
        }
    }

    if (registerArgs.size() > 1)
    {
        EMUX_ASM(e.Asm->mov(x86::ecx, x86::dword_ptr(x86::ebp, stashOffset)));
    }

    EmitCallLabel(e, symbol);

    if ((abi == Abi::Cdecl || abi == Abi::SysV) && stackBytes > 0)
    {
        EMUX_ASM(e.Asm->add(x86::esp, stackBytes));
    }

    StoreResult(e, inst, state);
}

void EmitCallPtr(Emitter& e, const Exir::Instruction& inst, FunctionState& state)
{
    if (!inst.Extra)
    {
        throw std::runtime_error("callptr without arguments in asmjit x86.");
    }

    const std::vector<Exir::Value>& args = inst.Extra->Arguments;

    // Empilha argumentos da direita para a esquerda (cdecl).
    for (auto it = args.rbegin(); it != args.rend(); ++it)
    {
        const Exir::Value& value = *it;
        const Exir::Type& type = value.Ty;
        if (type.GetByteSize() > 4)
        {
            throw std::runtime_error(
                "asmjit x86: argument wider than 32 bits in callptr.");
        }
        LoadScalar(e, value, x86::eax, state);
        EMUX_ASM(e.Asm->push(x86::eax));
    }

    // Carrega o ponteiro da funcao em eax e chama indiretamente.
    LoadPointerInto(e, x86::eax, inst.Operands[0], state);
    EMUX_ASM(e.Asm->call(x86::eax));

    // Limpa a pilha (cdecl: chamador limpa).
    const std::uint32_t stackBytes = static_cast<std::uint32_t>(args.size()) * 4;
    if (stackBytes > 0)
    {
        EMUX_ASM(e.Asm->add(x86::esp, stackBytes));
    }

    StoreResult(e, inst, state);
}

// ---------------------------------------------------------------------------
// Funcoes, prologo, epilogo e terminadores
// ---------------------------------------------------------------------------

std::uint32_t CalleeStackBytes(const Exir::Function& function)
{
    std::vector<std::uint32_t> sizes;
    for (const Exir::Parameter& param : function.Parameters)
    {
        sizes.push_back(SlotBytes(param.Ty));
    }
    return static_cast<std::uint32_t>(AbiStackBytes(function.Convention, sizes, Architecture::X86));
}

std::string FunctionSymbol(const Exir::Function& function, ObjectFormat fmt)
{
    return MangleSymbol(function.Name, function.Convention, fmt);
}

void EmitEpilogue(Emitter& e, const Exir::Function& function)
{
    EMUX_ASM(e.Asm->leave());
    const std::uint32_t cleaned = CalleeStackBytes(function);
    if (cleaned > 0)
    {
        EMUX_ASM(e.Asm->ret(static_cast<std::uint16_t>(cleaned)));
        return;
    }
    EMUX_ASM(e.Asm->ret());
}

void EmitTerminator(Emitter& e, const Exir::Function& function, const Exir::Instruction& inst,
                    FunctionState& state)
{
    switch (inst.Op)
    {
        case Exir::OpCode::Ret:
            if (inst.Operands[0].Kind != Exir::ValueKind::None &&
                inst.Operands[0].Ty.IsValid() && !inst.Operands[0].Ty.IsVoid())
            {
                const Exir::Value& ret = inst.Operands[0];
                if (IsWide(ret.Ty))
                {
                    LoadWide(e, ret, x86::eax, x86::edx, state);
                }
                else
                {
                    LoadScalar(e, ret, x86::eax, state);
                }
            }
            EmitEpilogue(e, function);
            break;

        case Exir::OpCode::Br:
            EMUX_ASM(e.Asm->jmp(BlockLabel(e, state, inst.Operands[0].Id)));
            break;

        case Exir::OpCode::CBr:
            LoadScalar(e, inst.Operands[0], x86::eax, state);
            EMUX_ASM(e.Asm->test(x86::eax, x86::eax));
            EMUX_ASM(e.Asm->je(BlockLabel(e, state, inst.Operands[2].Id)));
            EMUX_ASM(e.Asm->jmp(BlockLabel(e, state, inst.Operands[1].Id)));
            break;

        case Exir::OpCode::Unreachable:
            EMUX_ASM(e.Asm->int3());
            break;

        default:
            throw std::runtime_error("unsupported terminator in asmjit x86.");
    }
}

void EmitInstruction(Emitter& e, const Exir::Instruction& inst, FunctionState& state, ObjectFormat fmt)
{
    switch (inst.Op)
    {
        case Exir::OpCode::Addr:     EmitAddr(e, inst, state, fmt); break;
        case Exir::OpCode::Alloca:
        {
            LoadScalar(e, inst.Operands[0], x86::eax, state);
            EMUX_ASM(e.Asm->add(x86::eax, 15));
            EMUX_ASM(e.Asm->and_(x86::eax, -16));
            EMUX_ASM(e.Asm->sub(x86::esp, x86::eax));
            StoreScalarAt(e, x86::ptr(x86::ebp, state.Slots.Temp(inst.DstId, 8)), 4, x86::esp);
            break;
        }
        case Exir::OpCode::Gep:      EmitGep(e, inst, state); break;
        case Exir::OpCode::Load:     EmitLoad(e, inst, state); break;
        case Exir::OpCode::Store:    EmitStore(e, inst, state); break;
        case Exir::OpCode::AtomicLoad:  EmitAtomicLoad(e, inst, state); break;
        case Exir::OpCode::AtomicStore: EmitAtomicStore(e, inst, state); break;
        case Exir::OpCode::AtomicExchange: EmitAtomicExchange(e, inst, state); break;
        case Exir::OpCode::AtomicCas:   EmitAtomicCas(e, inst, state); break;
        case Exir::OpCode::Memcpy:
        case Exir::OpCode::Memset:   EmitBlockOperation(e, inst, state); break;
        case Exir::OpCode::Memcmp:   EmitMemcmp(e, inst, state); break;

        case Exir::OpCode::Add:
        case Exir::OpCode::Sub:
        case Exir::OpCode::Mul:
        case Exir::OpCode::UDiv:
        case Exir::OpCode::SDiv:
        case Exir::OpCode::URem:
        case Exir::OpCode::SRem:
        case Exir::OpCode::And:
        case Exir::OpCode::Or:
        case Exir::OpCode::Xor:      EmitBinary(e, inst, state); break;

        case Exir::OpCode::Shl:
        case Exir::OpCode::LShr:
        case Exir::OpCode::AShr:     EmitShift(e, inst, state); break;

        case Exir::OpCode::Neg:
        case Exir::OpCode::Not:      EmitUnary(e, inst, state); break;

        case Exir::OpCode::CmpEq:
        case Exir::OpCode::CmpNe:
        case Exir::OpCode::CmpUlt:
        case Exir::OpCode::CmpSlt:
        case Exir::OpCode::CmpUle:
        case Exir::OpCode::CmpSle:
        case Exir::OpCode::CmpUgt:
        case Exir::OpCode::CmpSgt:
        case Exir::OpCode::CmpUge:
        case Exir::OpCode::CmpSge:   EmitCompare(e, inst, state); break;

        case Exir::OpCode::Trunc:
        case Exir::OpCode::ZExt:
        case Exir::OpCode::SExt:
        case Exir::OpCode::BitCast:
        case Exir::OpCode::Conv:     EmitConversion(e, inst, state); break;

        case Exir::OpCode::Call:     EmitCall(e, inst, state, fmt); break;
        case Exir::OpCode::CallPtr:  EmitCallPtr(e, inst, state); break;
        case Exir::OpCode::Fence:
            EMUX_ASM(e.Asm->mfence());
            break;

        case Exir::OpCode::Trap:     EMUX_ASM(e.Asm->ud2()); break;

        default:
            throw std::runtime_error(std::string("unsupported opcode in asmjit x86: ") + OpName(inst.Op));
    }
}

void ReserveSlots(const Exir::Function& function, FunctionState& state)
{
    std::unordered_set<std::uint32_t> liveLocals;
    for (const auto& block : function.Blocks)
    {
        if (!block) continue;
        for (const Exir::Instruction& inst : block->Instructions)
        {
            for (const Exir::Value& op : inst.Operands)
            {
                if (op.Kind == Exir::ValueKind::LocalSlot) liveLocals.insert(op.Id);
            }
            if (inst.Extra)
            {
                for (const Exir::Value& arg : inst.Extra->Arguments)
                {
                    if (arg.Kind == Exir::ValueKind::LocalSlot) liveLocals.insert(arg.Id);
                }
            }
        }
        for (const Exir::Value& op : block->Terminator.Operands)
        {
            if (op.Kind == Exir::ValueKind::LocalSlot) liveLocals.insert(op.Id);
        }
    }

    for (const Exir::LocalSlot& local : function.Locals)
    {
        if (liveLocals.contains(local.Id))
        {
            state.Slots.Local(local.Id, local.AllocBytes());
        }
    }

    for (const auto& block : function.Blocks)
    {
        if (!block) continue;
        for (const Exir::Instruction& inst : block->Instructions)
        {
            if (inst.Op != Exir::OpCode::AtomicStore &&
                inst.ResultTy.IsValid() && !inst.ResultTy.IsVoid())
            {
                state.Slots.Temp(inst.DstId, 8);
            }
        }
    }

    state.Slots.Temp(kScratchRight, 8);
    state.Slots.Temp(kScratchCarry, 8);
    state.Slots.Temp(kScratchLow, 8);
}

void EmitFunction(
    Emitter& e,
    const Exir::Function& function,
    std::unordered_map<std::string, std::uint32_t>& functionOffsets,
    ObjectFormat fmt)
{
    if (function.Blocks.empty())
    {
        return;
    }

    EMUX_ASM(e.Asm->section(e.Text));
    const std::uint32_t startOffset = static_cast<std::uint32_t>(e.Text->buffer_size());
    const std::string symbol = FunctionSymbol(function, fmt);
    functionOffsets.emplace(symbol, startOffset);

    FunctionState state;
    ReserveSlots(function, state);

    EMUX_ASM(e.Asm->push(x86::ebp));
    EMUX_ASM(e.Asm->mov(x86::ebp, x86::esp));

    const std::int32_t reserved = ((state.Slots.Used + 8 + 15) & ~15) - 8;
    if (reserved > 0)
    {
        EMUX_ASM(e.Asm->sub(x86::esp, reserved));
    }

    const Abi abi = function.Convention;
    int registerUsed = 0;
    std::int32_t stackOffset = 8;

    for (std::size_t i = 0; i < function.Parameters.size(); ++i)
    {
        const Exir::Parameter& param = function.Parameters[i];
        const std::uint32_t bytes = SlotBytes(param.Ty);
        const std::int32_t dstOffset = state.Slots.Local(static_cast<std::uint32_t>(i), BytesOf(param.Ty));

        if (abi == Abi::Fastcall && registerUsed < 2 && bytes <= 4)
        {
            const x86::Gp reg = (registerUsed == 0) ? x86::ecx : x86::edx;
            EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, dstOffset), reg));
            ++registerUsed;
            continue;
        }

        EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, stackOffset)));
        EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, dstOffset), x86::eax));

        if (bytes > 4)
        {
            EMUX_ASM(e.Asm->mov(x86::eax, x86::dword_ptr(x86::ebp, stackOffset + 4)));
            EMUX_ASM(e.Asm->mov(x86::dword_ptr(x86::ebp, dstOffset + 4), x86::eax));
        }

        stackOffset += static_cast<std::int32_t>(bytes);
    }

    for (const auto& block : function.Blocks)
    {
        if (!block) continue;

        EMUX_ASM(e.Asm->bind(BlockLabel(e, state, block->Id)));

        for (const Exir::Instruction& inst : block->Instructions)
        {
            EmitInstruction(e, inst, state, fmt);
        }

        EmitTerminator(e, function, block->Terminator, state);
    }

    EmitEpilogue(e, function);
}

bool IsPrivateDataLabel(std::string_view name)
{
    return name.starts_with("__emux_str") || name.starts_with("__emux_c");
}

struct OutputRelocation
{
    std::uint32_t Offset = 0;
    std::string Symbol;
    bool IsRelative = true;
};

struct OutputSymbol
{
    std::string Name;
    std::uint32_t Section = 0;
    std::uint32_t Value = 0;
    bool IsFunction = false;
    bool IsExported = false;
};

struct OutputSection
{
    std::string Name;
    std::vector<std::uint8_t> Data;
    std::uint32_t VirtualSize = 0;
    std::vector<OutputRelocation> Relocations;
};

std::uint32_t CoffCharacteristics(const std::string& name)
{
    if (name == ".text") return 0x60500020;
    if (name == ".data") return 0xC0500040;
    if (name == ".bss")  return 0xC0500080;
    return 0x40500040; // .rdata
}

namespace
{

// ---------- Escritor de objetos ELF32 (i386, ET_REL) para o alvo x86-linux-elf ----------
// Produz um objeto relocavel minimo com secoes .text/.data/.rdata/.bss,
// tabela de simbolos e secoes .rel.<nome> para relocacoes R_386_32 / R_386_PC32.

struct Elf32SecInfo
{
    std::string Name;
    std::uint32_t Type = 1;            // SHT_PROGBITS
    std::uint32_t Flags = 0;
    std::uint32_t Addr = 0;
    std::uint32_t Offset = 0;
    std::uint32_t Size = 0;
    std::uint32_t Align = 4;
    const std::vector<std::uint8_t>* Data = nullptr;
    std::vector<OutputRelocation> Relocs;
};

struct Elf32SymInfo
{
    std::string Name;
    std::uint32_t Value = 0;
    std::uint16_t Section = 0;         // 0 = SHN_UNDEF
    std::uint8_t Info = 0;             // bind:type
};

std::uint8_t Elf32SymInfoFrom(bool isFunction, bool isLocalOrUndef)
{
    const std::uint8_t bind = isLocalOrUndef ? 0 : 1;      // LOCAL / GLOBAL
    const std::uint8_t type = isFunction ? 2 : 0;          // FUNC / NOTYPE
    return static_cast<std::uint8_t>((bind << 4) | type);
}

void Elf32Write32(std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v)
{
    buf[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    buf[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    buf[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

void Elf32Write16(std::vector<std::uint8_t>& buf, std::size_t off, std::uint16_t v)
{
    buf[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

bool WriteElfI386Object(
    const std::vector<OutputSection>& sections,
    const std::vector<OutputSymbol>& symbols,
    const std::filesystem::path& output,
    std::string& error)
{
    // Mapeia secoes de saida para secoes ELF (1-based, como no COFF).
    std::vector<Elf32SecInfo> secInfos;
    auto secIndex = [&](const std::string& name) -> std::uint16_t
    {
        for (std::size_t i = 0; i < secInfos.size(); ++i)
            if (secInfos[i].Name == name) return static_cast<std::uint16_t>(i + 1);
        return 0;
    };

    for (const OutputSection& s : sections)
    {
        Elf32SecInfo info;
        info.Name = s.Name;
        info.Size = static_cast<std::uint32_t>(s.Data.size());
        info.Align = 4;
        info.Data = &s.Data;
        info.Relocs = s.Relocations;

        if (s.Name == ".text")
            info.Flags = 0x6u; // SHF_ALLOC | SHF_EXECINSTR
        else if (s.Name == ".data")
            info.Flags = 0x3u; // SHF_ALLOC | SHF_WRITE
        else if (s.Name == ".rdata")
            info.Flags = 0x2u; // SHF_ALLOC
        else if (s.Name == ".bss")
        {
            info.Type = 8u;    // SHT_NOBITS
            info.Flags = 0x3u; // SHF_ALLOC | SHF_WRITE
            info.Size = s.VirtualSize;
            info.Data = nullptr;
        }
        secInfos.push_back(std::move(info));
    }

    // Simbolos: exportados/globais definidos + undefs para referencias.
    std::vector<Elf32SymInfo> symInfos;
    symInfos.push_back(Elf32SymInfo{}); // simbolo 0: STN_UNDEF
    auto addSym = [&](std::string name, std::uint32_t value, std::uint16_t section,
                      bool isFunction, bool isLocalOrUndef)
    {
        Elf32SymInfo sym;
        sym.Name = std::move(name);
        sym.Value = value;
        sym.Section = section;
        sym.Info = Elf32SymInfoFrom(isFunction, isLocalOrUndef);
        symInfos.push_back(std::move(sym));
    };

    for (const OutputSymbol& s : symbols)
    {
        const bool isLocal = !s.IsExported && s.Section != 0;
        addSym(s.Name, s.Value, static_cast<std::uint16_t>(s.Section), s.IsFunction, isLocal);
    }

    // Garante que todo simbolo referenciado nas relocs exista na tabela.
    for (const OutputSection& s : sections)
    {
        std::uint16_t sIdx = secIndex(s.Name);
        if (sIdx == 0) continue;
        for (const OutputRelocation& r : s.Relocations)
        {
            bool found = false;
            for (const Elf32SymInfo& sym : symInfos)
            {
                if (sym.Name == r.Symbol) { found = true; break; }
            }
            if (!found)
            {
                Elf32SymInfo usym;
                usym.Name = r.Symbol;
                usym.Value = 0;
                usym.Section = 0;
                usym.Info = Elf32SymInfoFrom(false, false); // GLOBAL NOTYPE (undef)
                symInfos.push_back(std::move(usym));
            }
        }
    }

    // ELF exige todos os simbolos locais antes dos globais. O simbolo 0
    // (STN_UNDEF) fica sempre na posicao 0.
    std::stable_partition(symInfos.begin() + 1, symInfos.end(),
        [](const Elf32SymInfo& s) { return (s.Info >> 4) == 0; });
    std::uint32_t localSymCount = 0;
    for (const Elf32SymInfo& sym : symInfos)
        if ((sym.Info >> 4) == 0) ++localSymCount;

    // Tabelas de strings.
    std::vector<std::uint8_t> shstrtab = { 0 };
    std::vector<std::uint8_t> strtab = { 0 };
    auto addShStr = [&](std::string_view s) -> std::uint32_t
    {
        std::uint32_t off = static_cast<std::uint32_t>(shstrtab.size());
        shstrtab.insert(shstrtab.end(), s.begin(), s.end());
        shstrtab.push_back(0);
        return off;
    };
    auto addStr = [&](std::string_view s) -> std::uint32_t
    {
        if (s.empty()) return 0;
        std::uint32_t off = static_cast<std::uint32_t>(strtab.size());
        strtab.insert(strtab.end(), s.begin(), s.end());
        strtab.push_back(0);
        return off;
    };

    std::vector<std::uint32_t> shNameOffs(secInfos.size());
    for (std::size_t i = 0; i < secInfos.size(); ++i)
        shNameOffs[i] = addShStr(secInfos[i].Name);
    const std::uint32_t shstrNameOff = addShStr(".shstrtab");
    const std::uint32_t symtabNameOff = addShStr(".symtab");
    const std::uint32_t strtabNameOff = addShStr(".strtab");
    std::vector<std::uint32_t> symNameOffs(symInfos.size(), 0);
    for (std::size_t i = 0; i < symInfos.size(); ++i)
        symNameOffs[i] = addStr(symInfos[i].Name);

    // Nomes das secoes .rel.* (precisam estar no shstrtab antes de escrever os shdrs).
    std::vector<std::uint32_t> relNameOffs(secInfos.size(), 0);
    std::size_t numRelSecs = 0;
    for (std::size_t i = 0; i < secInfos.size(); ++i)
    {
        if (secInfos[i].Relocs.empty()) continue;
        ++numRelSecs;
        std::string relName = ".rel." + secInfos[i].Name;
        relNameOffs[i] = addShStr(relName.c_str());
    }

    const std::uint16_t eShnum = static_cast<std::uint16_t>(1 + secInfos.size() + 3 + numRelSecs);
    const std::uint16_t eShstrndx = static_cast<std::uint16_t>(1 + secInfos.size());

    const std::size_t ehdrSize = 52;
    const std::size_t shdrSize = 40;
    const std::size_t symSize = 16;
    const std::size_t relSize = 8;

    // Layout de offsets de arquivo.
    std::size_t curOff = ehdrSize + static_cast<std::size_t>(eShnum) * shdrSize;
    curOff = (curOff + 15) & ~15; // alinhar inicio dos dados

    for (Elf32SecInfo& info : secInfos)
    {
        info.Offset = static_cast<std::uint32_t>(curOff);
        if (info.Data && !info.Data->empty())
            curOff += info.Data->size();
        curOff = (curOff + info.Align - 1) & ~(info.Align - 1);
    }

    const std::uint32_t shstrOff = static_cast<std::uint32_t>(curOff);
    curOff += shstrtab.size();
    curOff = (curOff + 3) & ~3;

    const std::uint32_t symtabOff = static_cast<std::uint32_t>(curOff);
    curOff += static_cast<std::size_t>(symInfos.size()) * symSize;
    curOff = (curOff + 3) & ~3;

    const std::uint32_t strtabOff = static_cast<std::uint32_t>(curOff);
    curOff += strtab.size();

    std::vector<std::uint32_t> relSecOff(secInfos.size(), 0);
    curOff = (curOff + 3) & ~static_cast<std::size_t>(3);
    for (std::size_t i = 0; i < secInfos.size(); ++i)
    {
        if (secInfos[i].Relocs.empty()) continue;
        relSecOff[i] = static_cast<std::uint32_t>(curOff);
        curOff += static_cast<std::size_t>(secInfos[i].Relocs.size()) * relSize;
    }

    std::vector<std::uint8_t> image(static_cast<std::size_t>(curOff), 0);

    // Ehdr ELF32 (52 bytes).
    image[0] = 0x7F; image[1] = 'E'; image[2] = 'L'; image[3] = 'F';
    image[4] = 1; image[5] = 1; image[6] = 1; // ELFCLASS32, ELFDATA2LSB, EV_CURRENT
    Elf32Write16(image, 16, 1u); // ET_REL
    Elf32Write16(image, 18, 3u); // EM_386
    Elf32Write32(image, 20, 1u); // e_version
    Elf32Write32(image, 24, 0u); // e_entry
    Elf32Write32(image, 28, 0u); // e_phoff (sem program headers)
    Elf32Write32(image, 32, static_cast<std::uint32_t>(ehdrSize)); // e_shoff
    Elf32Write32(image, 36, 0u); // e_flags
    Elf32Write16(image, 40, static_cast<std::uint16_t>(ehdrSize)); // e_ehsize
    Elf32Write16(image, 42, 0u); // e_phentsize
    Elf32Write16(image, 44, 0u); // e_phnum
    Elf32Write16(image, 46, static_cast<std::uint16_t>(shdrSize)); // e_shentsize
    Elf32Write16(image, 48, eShnum); // e_shnum
    Elf32Write16(image, 50, eShstrndx); // e_shstrndx

    auto writeShdr = [&](std::size_t idx, std::uint32_t name, std::uint32_t type,
                         std::uint32_t flags, std::uint32_t addr, std::uint32_t offset,
                         std::uint32_t size, std::uint32_t link, std::uint32_t info,
                         std::uint32_t align, std::uint32_t entsize)
    {
        std::size_t off = ehdrSize + idx * shdrSize;
        Elf32Write32(image, off + 0, name);
        Elf32Write32(image, off + 4, type);
        Elf32Write32(image, off + 8, flags);
        Elf32Write32(image, off + 12, addr);
        Elf32Write32(image, off + 16, offset);
        Elf32Write32(image, off + 20, size);
        Elf32Write32(image, off + 24, link);
        Elf32Write32(image, off + 28, info);
        Elf32Write32(image, off + 32, align);
        Elf32Write32(image, off + 36, entsize);
    };

    // SHN_NULL (index 0)
    writeShdr(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    // Secoes de saida (indices 1..N)
    for (std::size_t i = 0; i < secInfos.size(); ++i)
    {
        const Elf32SecInfo& info = secInfos[i];
        std::uint32_t entSize = (info.Type == 8u) ? 0u : 4u;
        writeShdr(i + 1, shNameOffs[i], info.Type, info.Flags, info.Addr,
                  info.Offset, info.Size, 0, 0, info.Align, entSize);
    }
    // .shstrtab
    std::size_t shstrIdx = 1 + secInfos.size();
    writeShdr(shstrIdx, shstrNameOff, 3, 0, 0, shstrOff,
              static_cast<std::uint32_t>(shstrtab.size()), 0, 0, 1, 0);
    // .symtab
    std::size_t symtabIdx = shstrIdx + 1;
    std::size_t strtabIdx = symtabIdx + 1;
    writeShdr(symtabIdx, symtabNameOff, 2, 0, 0, symtabOff,
              static_cast<std::uint32_t>(symInfos.size() * symSize),
              static_cast<std::uint32_t>(strtabIdx), localSymCount,
              4, symSize);
    // .strtab
    writeShdr(strtabIdx, strtabNameOff, 3, 0, 0, strtabOff,
              static_cast<std::uint32_t>(strtab.size()), 0, 0, 1, 0);
    // Secoes .rel.<nome>
    std::size_t relIdx = strtabIdx + 1;
    for (std::size_t i = 0; i < secInfos.size(); ++i)
    {
        if (secInfos[i].Relocs.empty()) continue;
        writeShdr(relIdx, relNameOffs[i], 9, 0, 0, relSecOff[i], // SHT_REL = 9
                  static_cast<std::uint32_t>(secInfos[i].Relocs.size() * relSize),
                  static_cast<std::uint32_t>(symtabIdx), // sh_link = .symtab
                  static_cast<std::uint32_t>(i + 1),     // sh_info = secao alvo
                  4, relSize);
        ++relIdx;
    }

    // Dados das secoes de saida.
    for (const Elf32SecInfo& info : secInfos)
    {
        if (info.Data && !info.Data->empty())
            std::memcpy(image.data() + info.Offset, info.Data->data(), info.Data->size());
    }

    // shstrtab
    std::memcpy(image.data() + shstrOff, shstrtab.data(), shstrtab.size());
    // symtab
    std::size_t symWrite = symtabOff;
    for (std::size_t i = 0; i < symInfos.size(); ++i)
    {
        const Elf32SymInfo& sym = symInfos[i];
        Elf32Write32(image, symWrite + 0, symNameOffs[i]);
        Elf32Write32(image, symWrite + 4, sym.Value);
        Elf32Write32(image, symWrite + 8, 0u);
        image[symWrite + 12] = sym.Info;
        image[symWrite + 13] = 0;
        Elf32Write16(image, symWrite + 14, sym.Section);
        symWrite += symSize;
    }
    // strtab
    std::memcpy(image.data() + strtabOff, strtab.data(), strtab.size());
    // secoes .rel.<nome>
    for (std::size_t i = 0; i < secInfos.size(); ++i)
    {
        if (secInfos[i].Relocs.empty()) continue;
        std::size_t relWrite = relSecOff[i];
        for (const OutputRelocation& r : secInfos[i].Relocs)
        {
            // Resolve indice do simbolo.
            std::uint32_t symIdx = 0;
            for (std::size_t j = 0; j < symInfos.size(); ++j)
            {
                if (symInfos[j].Name == r.Symbol) { symIdx = static_cast<std::uint32_t>(j); break; }
            }
            if (r.IsRelative)
            {
                // SHT_REL nao tem campo addend: o addend fica embutido nos
                // bytes da secao. Para chamadas PC-relative (E8 disp32), o
                // addend padrao e -4 (o CPU soma o disp ao PC apos a instrucao).
                Elf32Write32(image,
                    static_cast<std::size_t>(secInfos[i].Offset) + r.Offset,
                    0xFFFFFFFCu);
            }
            Elf32Write32(image, relWrite + 0, r.Offset);
            // ELF32 r_info = (sym << 8) | type
            Elf32Write32(image, relWrite + 4, (symIdx << 8) | (r.IsRelative ? 2u : 1u));
            relWrite += relSize;
        }
    }

    std::ofstream out(output, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "could not open output '" + output.string() + "'.";
        return false;
    }
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    if (!out)
    {
        error = "could not write output '" + output.string() + "'.";
        return false;
    }
    return true;
}

} // namespace

bool WriteCoffI386Object(
    const std::vector<OutputSection>& sections,
    const std::vector<OutputSymbol>& symbols,
    const std::filesystem::path& output,
    std::string& error
)
{
    CoffWriter writer;
    writer.SetMachine(CoffMachine::I386);

    for (const OutputSection& source : sections)
    {
        CoffSection section;
        section.Name = source.Name;
        section.Characteristics = CoffCharacteristics(source.Name);
        section.Data = source.Data;
        section.VirtualSize = source.VirtualSize;

        for (const OutputRelocation& sourceReloc : source.Relocations)
        {
            CoffRelocation relocation;
            relocation.Offset = sourceReloc.Offset;
            relocation.Symbol = sourceReloc.Symbol;
            relocation.Type = sourceReloc.IsRelative
                ? CoffRelocationType::I386Relative32
                : CoffRelocationType::Direct32;
            section.Relocations.push_back(std::move(relocation));
        }

        writer.AddSection(std::move(section));
    }

    for (const OutputSymbol& source : symbols)
    {
        CoffSymbol symbol;
        symbol.Name = source.Name;
        symbol.Section = static_cast<std::int16_t>(source.Section);
        symbol.Value = source.Value;
        symbol.Type = source.IsFunction ? 0x20 : 0;
        symbol.StorageClass = source.IsExported ? 2 : 3;
        writer.AddSymbol(std::move(symbol));
    }

    return writer.Write(output, error);
}

} // namespace

int AsmJitX86Generator::GenerateModule(
    const Exir::Ir& module,
    const std::filesystem::path& output
)
{
    try
    {
        CodeHolder code;
        if (code.init(Environment(Arch::kX86)) != Error::kOk)
        {
            throw std::runtime_error("could not initialize the AsmJit x86 code holder.");
        }

        x86::Assembler assembler(&code);

        Section* text = code.text_section();
        Section* data = nullptr;
        Section* rdata = nullptr;
        Section* bss = nullptr;

        if (code.new_section(Out(data), ".data", SIZE_MAX, SectionFlags::kNone, 4) != Error::kOk ||
            code.new_section(Out(rdata), ".rdata", SIZE_MAX, SectionFlags::kNone, 4) != Error::kOk ||
            code.new_section(Out(bss), ".bss", SIZE_MAX, SectionFlags::kZeroInitialized, 4) != Error::kOk)
        {
            throw std::runtime_error("could not create the AsmJit x86 data sections.");
        }

        IrNames names;
        for (const Exir::Global& global : module.Globals)
        {
            names.Globals.emplace(global.Id, global.Name);
        }
        for (const Exir::Global& global : module.ExternalGlobals)
        {
            names.Externals.emplace(global.Id, global.Name);
        }
        for (const Exir::Export& exported : module.Exports)
        {
            names.Aliases[exported.Name].push_back(exported.Alias);
        }

        Emitter emitter;
        emitter.Ir = &module;
        emitter.Code = &code;
        emitter.Asm = &assembler;
        emitter.Text = text;
        emitter.Data = data;
        emitter.RData = rdata;
        emitter.Bss = bss;
        emitter.Names = &names;

        std::unordered_map<std::string, std::uint32_t> functionOffsets;
        std::unordered_map<std::string, std::uint32_t> globalValues;
        std::unordered_map<std::string, std::int16_t> globalSections;

        for (const auto& function : module.Functions)
        {
            if (!function) continue;
            EmitFunction(emitter, *function, functionOffsets, m_ObjectFormat);
        }

        if (emitter.NeedsIdiv64 || emitter.NeedsUdiv64)
        {
            EMUX_ASM(assembler.section(text));
            if (emitter.NeedsUdiv64)
            {
                functionOffsets.emplace("__emux_udiv64", static_cast<std::uint32_t>(text->buffer_size()));
                EmitUdiv64Helper(emitter);
            }
            if (emitter.NeedsIdiv64)
            {
                functionOffsets.emplace("__emux_idiv64", static_cast<std::uint32_t>(text->buffer_size()));
                EmitIdiv64Helper(emitter);
            }
        }

        std::uint32_t bssSize = 0;

        if (emitter.NeedsUdiv64 || emitter.NeedsIdiv64)
        {
            globalValues.emplace("__emux_rem64", bssSize);
            globalSections.emplace("__emux_rem64", 4);
            bssSize += 8;
        }

        for (const Exir::Global& global : module.Globals)
        {
            if (global.IsConst)
            {
                EMUX_ASM(assembler.section(rdata));
                const std::uint32_t offset = static_cast<std::uint32_t>(rdata->buffer_size());
                if (!global.InitialData.empty())
                {
                    EMUX_ASM(assembler.embed(global.InitialData.data(), global.InitialData.size()));
                }
                else
                {
                    const std::uint8_t zero = 0;
                    EMUX_ASM(assembler.embed(&zero, 1));
                }
                globalValues.emplace(global.Name, offset);
                globalSections.emplace(global.Name, 3);
                continue;
            }

            if (!global.InitialData.empty())
            {
                EMUX_ASM(assembler.section(data));
                const std::uint32_t offset = static_cast<std::uint32_t>(data->buffer_size());
                EMUX_ASM(assembler.embed(global.InitialData.data(), global.InitialData.size()));
                globalValues.emplace(global.Name, offset);
                globalSections.emplace(global.Name, 2);
                continue;
            }

            const std::uint32_t bits = global.Ty.IsValid() ? global.Ty.Bits : 32;
            std::uint32_t bytes = 8;
            if (global.AllocBytes() != global.Ty.GetByteSize() || bits > 64)
            {
                bytes = std::max<std::uint32_t>(1, global.AllocBytes());
            }
            else if (bits <= 8) bytes = 1;
            else if (bits <= 16) bytes = 2;
            else if (bits <= 32) bytes = 4;

            globalValues.emplace(global.Name, bssSize);
            globalSections.emplace(global.Name, 4);
            bssSize += bytes;
        }

        if (bssSize > 0)
        {
            bss->set_virtual_size(bssSize);
        }

        std::vector<OutputSection> sections(4);
        sections[0].Name = ".text";
        sections[1].Name = ".data";
        sections[2].Name = ".rdata";
        sections[3].Name = ".bss";
        sections[3].VirtualSize = bssSize;

        std::vector<OutputSymbol> symbols;

        for (const auto& function : module.Functions)
        {
            if (!function) continue;

            const std::string mangled = FunctionSymbol(*function, m_ObjectFormat);
            const auto offsetIt = functionOffsets.find(mangled);
            if (offsetIt == functionOffsets.end()) continue;

            OutputSymbol symbol;
            symbol.Name = mangled;
            symbol.Section = 1;
            symbol.Value = offsetIt->second;
            symbol.IsFunction = true;
            symbol.IsExported = function->IsExported;
            symbols.push_back(std::move(symbol));

            const auto aliasIt = names.Aliases.find(function->Name);
            if (aliasIt != names.Aliases.end())
            {
                for (const std::string& alias : aliasIt->second)
                {
                    const std::string exportedAlias = alias;
                    if (exportedAlias == mangled) continue;

                    OutputSymbol aliasSymbol;
                    aliasSymbol.Name = exportedAlias;
                    aliasSymbol.Section = 1;
                    aliasSymbol.Value = offsetIt->second;
                    aliasSymbol.IsFunction = true;
                    aliasSymbol.IsExported = true;
                    symbols.push_back(std::move(aliasSymbol));
                }
            }
        }

        if (emitter.NeedsUdiv64)
        {
            OutputSymbol sym;
            sym.Name = "__emux_udiv64";
            sym.Section = 1;
            sym.Value = functionOffsets.at("__emux_udiv64");
            sym.IsFunction = true;
            sym.IsExported = false;
            symbols.push_back(std::move(sym));
        }
        if (emitter.NeedsIdiv64)
        {
            OutputSymbol sym;
            sym.Name = "__emux_idiv64";
            sym.Section = 1;
            sym.Value = functionOffsets.at("__emux_idiv64");
            sym.IsFunction = true;
            sym.IsExported = false;
            symbols.push_back(std::move(sym));
        }
        if (emitter.NeedsUdiv64 || emitter.NeedsIdiv64)
        {
            OutputSymbol sym;
            sym.Name = "__emux_rem64";
            sym.Section = 4;
            sym.Value = globalValues.at("__emux_rem64");
            sym.IsExported = false;
            symbols.push_back(std::move(sym));
        }

        for (const Exir::Global& global : module.Globals)
        {
            const auto valueIt = globalValues.find(global.Name);
            const auto sectionIt = globalSections.find(global.Name);
            if (valueIt == globalValues.end() || sectionIt == globalSections.end()) continue;

            const bool exported = global.IsExported && !IsPrivateDataLabel(global.Name);

            OutputSymbol symbol;
            symbol.Name = global.Name;
            symbol.Section = static_cast<std::uint32_t>(sectionIt->second);
            symbol.Value = valueIt->second;
            symbol.IsExported = exported;
            symbols.push_back(std::move(symbol));

            const auto aliasIt = names.Aliases.find(global.Name);
            if (aliasIt != names.Aliases.end())
            {
                for (const std::string& alias : aliasIt->second)
                {
                    const std::string exportedAlias = alias;
                    if (exportedAlias == global.Name) continue;

                    OutputSymbol aliasSymbol;
                    aliasSymbol.Name = exportedAlias;
                    aliasSymbol.Section = static_cast<std::uint32_t>(sectionIt->second);
                    aliasSymbol.Value = valueIt->second;
                    aliasSymbol.IsExported = true;
                    symbols.push_back(std::move(aliasSymbol));
                }
            }
        }

        for (const auto& [name, label] : emitter.Externals)
        {
            const LabelEntry& entry = code.label_entry_of(label);
            for (const Fixup* fixup = entry.unresolved_fixups(); fixup != nullptr; fixup = fixup->next)
            {
                if (fixup->section_id != text->section_id()) continue;

                OutputRelocation relocation;
                relocation.Offset = static_cast<std::uint32_t>(fixup->offset);
                relocation.Symbol = name;
                relocation.IsRelative = emitter.CallFixupOffsets.contains(relocation.Offset);
                sections[0].Relocations.push_back(std::move(relocation));
            }
        }

        std::sort(
            sections[0].Relocations.begin(),
            sections[0].Relocations.end(),
            [](const OutputRelocation& lhs, const OutputRelocation& rhs)
            {
                return lhs.Offset < rhs.Offset;
            });

        std::vector<std::string> undefinedNames;
        for (const auto& [name, label] : emitter.Externals)
        {
            (void)label;
            const bool defined = std::any_of(
                symbols.begin(), symbols.end(),
                [&name](const OutputSymbol& symbol)
                {
                    return symbol.Section != 0 && symbol.Name == name;
                });
            if (!defined)
            {
                undefinedNames.push_back(name);
            }
        }
        std::sort(undefinedNames.begin(), undefinedNames.end());

        for (const std::string& name : undefinedNames)
        {
            OutputSymbol symbol;
            symbol.Name = name;
            symbol.IsExported = true;
            symbols.push_back(std::move(symbol));
        }

        if (text->buffer_size() > 0)
        {
            sections[0].Data.assign(text->buffer().data(), text->buffer().data() + text->buffer_size());
        }
        if (data->buffer_size() > 0)
        {
            sections[1].Data.assign(data->buffer().data(), data->buffer().data() + data->buffer_size());
        }
        if (rdata->buffer_size() > 0)
        {
            sections[2].Data.assign(rdata->buffer().data(), rdata->buffer().data() + rdata->buffer_size());
        }

        std::string error;
        if (m_ObjectFormat == ObjectFormat::Elf)
        {
            if (!WriteElfI386Object(sections, symbols, output, error))
            {
                throw std::runtime_error(error);
            }
        }
        else
        {
            if (!WriteCoffI386Object(sections, symbols, output, error))
            {
                throw std::runtime_error(error);
            }
        }

        return 0;
    }
    catch (const std::exception& ex)
    {
        std::ofstream log(output.string() + ".log", std::ios::trunc);
        if (log)
        {
            log << "asmjit x86 backend: " << ex.what() << "\n";
        }
        return 1;
    }
}

int AsmJitX86Generator::Generate(std::string_view, const std::filesystem::path&)
{
    return 1;
}

} // namespace Emux
