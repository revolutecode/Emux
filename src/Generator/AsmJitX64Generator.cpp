#include "Emux/Generator/AsmJitX64Generator.hpp"

#include "Emux/Generator/CoffWriter.hpp"
#include "Emux/Generator/ElfWriter.hpp"
#include "Emux/Generator/NasmGeneratorBase.hpp"

#include <asmjit/x86.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Emux
{

namespace
{

using namespace asmjit;

int g_FrameSize = 0;   // Tamanho total da frame, usado em StackPointer mode

#define EMUX_ASM(expr)                                                              \
    do                                                                              \
    {                                                                               \
        ::asmjit::Error _emuxErr = (expr);                                          \
        if (_emuxErr != ::asmjit::Error::kOk)                                       \
        {                                                                           \
            throw std::runtime_error(                                               \
                "asmjit emit failed with error " +                                  \
                std::to_string(static_cast<int>(_emuxErr)));                        \
        }                                                                           \
    } while (0)

bool SignedLike(const Type& type)
{
    const Type repr = type.Representation();
    return repr.IsSigned() || repr.IsFixed();
}

bool IsRegion(const Type& type)
{
    const Type repr = type.Representation();
    return repr.IsValid() && repr.GetByteSize() > 8;
}

std::uint32_t StorageBytes(const Type& type)
{
    const Type repr = type.Representation();
    if (!repr.IsValid())
    {
        return 8;
    }

    return std::max<std::uint32_t>(repr.GetByteSize(), 1);
}

std::uint32_t SlotBytes(const Type& type)
{
    const std::uint32_t bytes = StorageBytes(type);
    return bytes <= 8 ? 8 : ((bytes + 7) & ~7u);
}

std::uint64_t Canonicalize(std::uint64_t imm, const Type& type)
{
    const Type repr = type.Representation();
    if (!repr.IsValid() || repr.Bits == 0 || repr.Bits >= 64)
    {
        return imm;
    }

    const std::uint64_t mask = (1ull << repr.Bits) - 1;
    imm &= mask;

    if (repr.IsFloat() || !SignedLike(repr))
    {
        return imm;
    }

    const std::uint64_t signBit = 1ull << (repr.Bits - 1);
    return (imm ^ signBit) - signBit;
}

// Empacotamento entendido pelo runtime: bits | (expoente << 20).
std::uint64_t FloatSpec(const Type& type)
{
    const Type repr = type.Representation();
    return static_cast<std::uint64_t>(repr.Bits) |
        (static_cast<std::uint64_t>(repr.FloatExponentBits()) << 20);
}

const char* OpName(Exir::OpCode op)
{
    switch (op)
    {
        case Exir::OpCode::Addr: return "addr";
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
        case Exir::OpCode::PtrToInt: return "ptrtoint";
        case Exir::OpCode::IntToPtr: return "inttoptr";
        case Exir::OpCode::Conv: return "conv";
        case Exir::OpCode::Select: return "select";
        case Exir::OpCode::Call: return "call";
        case Exir::OpCode::CallPtr: return "callptr";
        case Exir::OpCode::Trap: return "trap";
        default: return "unsupported";
    }
}

// ---------------------------------------------------------------------------
// Contexto de emissao
// ---------------------------------------------------------------------------

struct ModuleNames
{
    std::unordered_map<std::uint32_t, std::string> Globals;
    std::unordered_map<std::uint32_t, std::string> Externals;
    std::unordered_map<std::string, std::vector<std::string>> Aliases;
};

struct Emitter
{
    CodeHolder* Code = nullptr;
    x86::Assembler* Asm = nullptr;
    Section* Text = nullptr;
    Section* Data = nullptr;
    Section* RData = nullptr;
    Section* Bss = nullptr;
    const ModuleNames* Names = nullptr;
    std::unordered_map<std::string, Label> Externals;
    const std::unordered_map<std::uint32_t, Label>* BlockLabels = nullptr;
};

Label GetExternal(Emitter& e, const std::string& name)
{
    auto it = e.Externals.find(name);
    if (it != e.Externals.end())
    {
        return it->second;
    }

    const Label label = e.Asm->new_external_label(name.c_str());
    e.Externals.emplace(name, label);
    return label;
}

const std::string& GlobalName(Emitter& e, const Exir::Value& value)
{
    const auto& table = value.Kind == Exir::ValueKind::GlobalRef
        ? e.Names->Globals
        : e.Names->Externals;

    const auto it = table.find(value.Id);
    if (it == table.end())
    {
        throw std::runtime_error("asmjit x64: unknown global reference");
    }

    return it->second;
}

x86::Mem Sized(x86::Mem mem, std::uint32_t size)
{
    mem.set_size(size);
    return mem;
}

x86::Gp SubReg(const x86::Gp& reg, std::uint32_t bits)
{
    if (bits <= 8) return reg.r8();
    if (bits <= 16) return reg.r16();
    if (bits <= 32) return reg.r32();
    return reg.r64();
}

x86::Mem StackMem(StackSlots& slots, std::uint32_t id, std::uint32_t bytes)
{
    const int offset = slots.AllocateTemp(id, static_cast<int>(bytes));
    if (slots.Mode == StackSlots::FrameMode::StackPointer)
    {
        return x86::ptr(x86::rsp, g_FrameSize + offset);
    }
    return x86::ptr(x86::rbp, offset);
}

x86::Mem ScratchMem(StackSlots& slots, std::size_t index)
{
    const int offset = slots.AllocateTemp(
        0xF0000000u + static_cast<std::uint32_t>(index), 8);
    if (slots.Mode == StackSlots::FrameMode::StackPointer)
    {
        return x86::ptr(x86::rsp, g_FrameSize + offset);
    }
    return x86::ptr(x86::rbp, offset);
}

void EmitImmediate(Emitter& e, std::uint64_t value, const x86::Gp& reg)
{
    const std::int64_t signedValue = static_cast<std::int64_t>(value);

    if (signedValue >= std::numeric_limits<std::int32_t>::min() &&
        signedValue <= std::numeric_limits<std::int32_t>::max())
    {
        EMUX_ASM(e.Asm->mov(reg.r64(), imm(signedValue)));
        return;
    }

    EMUX_ASM(e.Asm->movabs(reg.r64(), imm(signedValue)));
}

void LoadExact(Emitter& e, x86::Mem mem, std::uint32_t bytes, const x86::Gp& reg)
{
    if (bytes >= 8)
    {
        EMUX_ASM(e.Asm->mov(reg.r64(), Sized(mem, 8)));
        return;
    }

    if (bytes == 4)
    {
        EMUX_ASM(e.Asm->mov(reg.r32(), Sized(mem, 4)));
        return;
    }

    if (bytes == 2)
    {
        EMUX_ASM(e.Asm->movzx(reg.r32(), Sized(mem, 2)));
        return;
    }

    if (bytes == 1)
    {
        EMUX_ASM(e.Asm->movzx(reg.r32(), Sized(mem, 1)));
        return;
    }

    const x86::Gp scratch = reg.id() == x86::r10.id() ? x86::r11 : x86::r10;

    EMUX_ASM(e.Asm->xor_(reg.r32(), reg.r32()));

    std::uint32_t offset = 0;
    while (bytes > 0)
    {
        const std::uint32_t chunk = bytes >= 4 ? 4 : bytes >= 2 ? 2 : 1;
        const x86::Mem part = mem.clone_adjusted(offset);

        if (chunk == 4)
        {
            EMUX_ASM(e.Asm->mov(scratch.r32(), Sized(part, 4)));
        }
        else
        {
            EMUX_ASM(e.Asm->movzx(scratch.r32(), Sized(part, chunk)));
        }

        if (offset > 0)
        {
            EMUX_ASM(e.Asm->shl(scratch.r64(), imm(offset * 8)));
        }

        EMUX_ASM(e.Asm->or_(reg.r64(), scratch.r64()));

        offset += chunk;
        bytes -= chunk;
    }
}

void StoreExact(Emitter& e, x86::Mem mem, std::uint32_t bytes, const x86::Gp& reg)
{
    if (bytes == 0)
    {
        return;
    }

    if (bytes >= 8)
    {
        EMUX_ASM(e.Asm->mov(Sized(mem, 8), reg.r64()));
        return;
    }

    if (bytes == 4)
    {
        EMUX_ASM(e.Asm->mov(Sized(mem, 4), reg.r32()));
        return;
    }

    if (bytes == 2)
    {
        EMUX_ASM(e.Asm->mov(Sized(mem, 2), reg.r16()));
        return;
    }

    if (bytes == 1)
    {
        EMUX_ASM(e.Asm->mov(Sized(mem, 1), reg.r8()));
        return;
    }

    const x86::Gp scratch = reg.id() == x86::r10.id() ? x86::r11 : x86::r10;
    bool shifted = false;
    std::uint32_t offset = 0;

    while (bytes > 0)
    {
        const std::uint32_t chunk = bytes >= 4 ? 4 : bytes >= 2 ? 2 : 1;
        const x86::Gp source = shifted ? SubReg(scratch, chunk * 8) : SubReg(reg, chunk * 8);

        EMUX_ASM(e.Asm->mov(Sized(mem.clone_adjusted(offset), chunk), source));

        offset += chunk;
        bytes -= chunk;

        if (bytes > 0)
        {
            EMUX_ASM(e.Asm->mov(scratch.r64(), reg.r64()));
            EMUX_ASM(e.Asm->shr(scratch.r64(), imm(offset * 8)));
            shifted = true;
        }
    }
}

void Isolate(Emitter& e, const x86::Gp& reg, const Type& type)
{
    const Type repr = type.Representation();
    if (!repr.IsValid() || repr.Bits == 0 || repr.Bits >= 64)
    {
        return;
    }

    const std::uint32_t shift = 64 - repr.Bits;
    EMUX_ASM(e.Asm->shl(reg.r64(), imm(shift)));
    EMUX_ASM(SignedLike(repr)
        ? e.Asm->sar(reg.r64(), imm(shift))
        : e.Asm->shr(reg.r64(), imm(shift)));
}

void LoadTyped(Emitter& e, x86::Mem mem, const Type& type, const x86::Gp& reg)
{
    LoadExact(e, mem, std::min<std::uint32_t>(StorageBytes(type), 8), reg);
    Isolate(e, reg, type);
}

void SlotLoad(Emitter& e, x86::Mem mem, const Type& type, const x86::Gp& reg)
{
    EMUX_ASM(e.Asm->mov(reg.r64(), Sized(mem, 8)));
    Isolate(e, reg, type);
}

void StoreSlot(Emitter& e, StackSlots& slots, std::uint32_t id, const x86::Gp& reg)
{
    EMUX_ASM(e.Asm->mov(Sized(StackMem(slots, id, 8), 8), reg.r64()));
}

// Endereco de um LocalSlot: rsp-relative em modo frameless, rbp-relative caso contrario.
x86::Mem LocalMem(StackSlots& slots, std::uint32_t id)
{
    const int offset = slots.GetLocal(id);
    if (slots.Mode == StackSlots::FrameMode::StackPointer)
    {
        return x86::ptr(x86::rsp, g_FrameSize + offset);
    }
    return x86::ptr(x86::rbp, offset);
}

// DEBUG: verifica se g_FrameSize esta definido
#define EMUX_CHECK_FRAMESIZE() \
    if (g_FrameSize == 0) EMUX_ASM(e.Asm->ud2());

void EmitOperand(
    Emitter& e,
    const Exir::Value& value,
    const Type& type,
    const x86::Gp& reg,
    StackSlots& slots
)
{
    switch (value.Kind)
    {
        case Exir::ValueKind::Constant:
            EmitImmediate(e, Canonicalize(value.Imm, type), reg);
            return;

        case Exir::ValueKind::GlobalRef:
        case Exir::ValueKind::External:
            LoadTyped(e, x86::ptr(GetExternal(e, GlobalName(e, value))), type, reg);
            return;

        case Exir::ValueKind::Temp:
            SlotLoad(e, x86::ptr(x86::rbp, slots.GetTemp(value.Id)), type, reg);
            return;

        case Exir::ValueKind::LocalSlot:
            LoadTyped(e, LocalMem(slots, value.Id), type, reg);
            return;

        default:
            throw std::runtime_error(
                "asmjit x64: operand without scalar storage ('" + type.ToString() + "').");
    }
}

void EmitPointer(
    Emitter& e,
    const Exir::Value& value,
    const x86::Gp& reg,
    StackSlots& slots
)
{
    switch (value.Kind)
    {
        case Exir::ValueKind::Constant:
            EmitImmediate(e, value.Imm, reg);
            return;

        case Exir::ValueKind::GlobalRef:
        case Exir::ValueKind::External:
            EMUX_ASM(e.Asm->lea(reg, x86::ptr(GetExternal(e, GlobalName(e, value)))));
            return;

        case Exir::ValueKind::Temp:
            EMUX_ASM(e.Asm->mov(reg.r64(), Sized(x86::ptr(x86::rbp, slots.GetTemp(value.Id)), 8)));
            return;

        case Exir::ValueKind::LocalSlot:
            EMUX_ASM(e.Asm->mov(reg.r64(), Sized(LocalMem(slots, value.Id), 8)));
            return;

        case Exir::ValueKind::BlockRef:
            if (!e.BlockLabels)
            {
                throw std::runtime_error("asmjit x64: block pointer outside a function.");
            }
            EMUX_ASM(e.Asm->lea(reg, x86::ptr(e.BlockLabels->at(value.Id))));
            return;

        default:
            throw std::runtime_error("asmjit x64: pointer from an empty operand.");
    }
}

void EmitSetcc(Emitter& e, Exir::OpCode op, bool isSigned, const x86::Gp& dst)
{
    switch (op)
    {
        case Exir::OpCode::CmpEq: EMUX_ASM(e.Asm->sete(dst)); return;
        case Exir::OpCode::CmpNe: EMUX_ASM(e.Asm->setne(dst)); return;
        case Exir::OpCode::CmpSlt:
        case Exir::OpCode::CmpUlt:
            EMUX_ASM(isSigned ? e.Asm->setl(dst) : e.Asm->setb(dst));
            return;
        case Exir::OpCode::CmpSgt:
        case Exir::OpCode::CmpUgt:
            EMUX_ASM(isSigned ? e.Asm->setg(dst) : e.Asm->seta(dst));
            return;
        case Exir::OpCode::CmpSle:
        case Exir::OpCode::CmpUle:
            EMUX_ASM(isSigned ? e.Asm->setle(dst) : e.Asm->setbe(dst));
            return;
        case Exir::OpCode::CmpSge:
        case Exir::OpCode::CmpUge:
            EMUX_ASM(isSigned ? e.Asm->setge(dst) : e.Asm->setae(dst));
            return;
        default:
            EMUX_ASM(e.Asm->sete(dst));
            return;
    }
}

void EmitNormalizeSlot(Emitter& e, StackSlots& slots, std::uint32_t dstId, const Type& type)
{
    if (IsRegion(type))
    {
        return;
    }

    const x86::Mem mem = StackMem(slots, dstId, 8);
    EMUX_ASM(e.Asm->mov(x86::rax, Sized(mem, 8)));
    Isolate(e, x86::rax, type);
    EMUX_ASM(e.Asm->mov(Sized(mem, 8), x86::rax));
}

// ---------------------------------------------------------------------------
// Regioes largas e chamadas ao runtime numerico
// ---------------------------------------------------------------------------

x86::Mem SlotMem(StackSlots& slots, std::uint32_t id)
{
    const int offset = slots.GetTemp(id);
    if (slots.Mode == StackSlots::FrameMode::StackPointer)
    {
        return x86::ptr(x86::rsp, g_FrameSize + offset);
    }
    return x86::ptr(x86::rbp, offset);
}

x86::Mem SlotMemAt(
    StackSlots& slots, std::uint32_t id, std::uint32_t extra)
{
    const int offset = slots.GetTemp(id) + static_cast<std::int32_t>(extra);
    if (slots.Mode == StackSlots::FrameMode::StackPointer)
    {
        return x86::ptr(x86::rsp, g_FrameSize + offset);
    }
    return x86::ptr(x86::rbp, offset);
}

// Endereco do valor no sitio onde ele vive: globais, slots ou um temporario
// de rascunho para os imediatos.
void EmitOperandAddress(
    Emitter& e,
    const Exir::Value& value,
    StackSlots& slots,
    const x86::Gp& reg,
    std::size_t scratchIndex
)
{
    switch (value.Kind)
    {
        case Exir::ValueKind::GlobalRef:
        case Exir::ValueKind::External:
            EMUX_ASM(e.Asm->lea(reg, x86::ptr(GetExternal(e, GlobalName(e, value)))));
            return;

        case Exir::ValueKind::Temp:
            EMUX_ASM(e.Asm->lea(reg, SlotMem(slots, value.Id)));
            return;

        case Exir::ValueKind::LocalSlot:
            EMUX_ASM(e.Asm->lea(reg, LocalMem(slots, value.Id)));
            return;

        case Exir::ValueKind::Constant:
        {
            if (StorageBytes(value.Ty) > 8)
            {
                throw std::runtime_error(
                    "asmjit x64: wide constant without a data blob; the lowering "
                    "must internalize it in .rdata.");
            }

            const x86::Mem scratch = ScratchMem(slots, scratchIndex);
            EmitImmediate(e, Canonicalize(value.Imm, value.Ty), x86::r11);
            EMUX_ASM(e.Asm->mov(Sized(scratch, 8), x86::r11));
            EMUX_ASM(e.Asm->lea(reg, scratch));
            return;
        }

        default:
            throw std::runtime_error(
                "asmjit x64: address of an operand without storage.");
    }
}

void EmitWideCopy(
    Emitter& e,
    const Exir::Value& source,
    std::uint32_t dstId,
    std::uint32_t bytes,
    StackSlots& slots,
    bool sourceIsPointer
)
{
    if (sourceIsPointer)
    {
        EmitPointer(e, source, x86::rdx, slots);
    }
    else
    {
        EmitOperandAddress(e, source, slots, x86::rdx, 0);
    }

    EMUX_ASM(e.Asm->lea(x86::rcx, SlotMem(slots, dstId)));
    EMUX_ASM(e.Asm->mov(x86::r8d, imm(static_cast<int>(bytes))));
    EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_wcopy")));
}

void EmitByteFill(
    Emitter& e,
    const x86::Gp& base,
    std::uint32_t from,
    std::uint32_t to,
    const x86::Gp& value
)
{
    if (from >= to)
    {
        return;
    }

    const Label loop = e.Asm->new_label();
    const Label done = e.Asm->new_label();

    EMUX_ASM(e.Asm->mov(x86::ecx, imm(static_cast<int>(from))));
    EMUX_ASM(e.Asm->bind(loop));
    EMUX_ASM(e.Asm->cmp(x86::ecx, imm(static_cast<int>(to))));
    EMUX_ASM(e.Asm->jae(done));
    EMUX_ASM(e.Asm->mov(Sized(x86::ptr(base, x86::rcx, 0, 0, 1), 1), value));
    EMUX_ASM(e.Asm->inc(x86::ecx));
    EMUX_ASM(e.Asm->jmp(loop));
    EMUX_ASM(e.Asm->bind(done));
}

void EmitWideExtendFill(
    Emitter& e,
    const Exir::Value& source,
    const Type& sourceType,
    std::uint32_t dstId,
    std::uint32_t dstBytes,
    bool signedFill,
    StackSlots& slots
)
{
    const x86::Mem dstMem = SlotMem(slots, dstId);

    if (IsRegion(sourceType))
    {
        const std::uint32_t srcBytes = StorageBytes(sourceType);
        const std::uint32_t copyBytes = std::min(srcBytes, dstBytes);

        EmitOperandAddress(e, source, slots, x86::rdx, 0);
        EMUX_ASM(e.Asm->lea(x86::r11, dstMem));

        // Preencher acima do que vai ser copiado com o byte de sinal da
        // origem. O preenchimento vem antes do wcopy: a chamada ao runtime em
        // C pode estragar r10/r11, que aqui ja nao sao precisos.
        if (srcBytes < dstBytes)
        {
            EMUX_ASM(e.Asm->movzx(x86::eax,
                Sized(x86::ptr(x86::rdx, static_cast<std::int32_t>(srcBytes - 1)), 1)));
            if (signedFill)
            {
                EMUX_ASM(e.Asm->sar(x86::al, imm(7)));
            }
            else
            {
                EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
            }
            EmitByteFill(e, x86::r11, srcBytes, dstBytes, x86::al);
        }

        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));
        EMUX_ASM(e.Asm->mov(x86::r8d, imm(static_cast<int>(copyBytes))));
        EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_wcopy")));
        return;
    }

    // Pequeno -> largo: os 8 bytes do padrao canonico cobrem a largura do
    // tipo de origem; o resto e replicado a partir do seu bit de sinal.
    EmitOperand(e, source, sourceType, x86::rax, slots);

    EMUX_ASM(e.Asm->lea(x86::r11, dstMem));
    EMUX_ASM(e.Asm->mov(Sized(x86::ptr(x86::r11), 8), x86::rax));
    EMUX_ASM(e.Asm->mov(x86::rdx, x86::rax));
    if (signedFill)
    {
        EMUX_ASM(e.Asm->sar(x86::rdx, imm(63)));
    }
    else
    {
        EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
    }

    EmitByteFill(e, x86::r11, 8, dstBytes, x86::dl);
}

void EmitWideMask(
    Emitter& e,
    std::uint32_t dstId,
    const Type& type,
    StackSlots& slots
)
{
    const Type repr = type.Representation();
    const std::uint32_t top = repr.Bits % 8;

    if (repr.Bits == 0 || top == 0)
    {
        return;
    }

    const std::uint32_t bytes = StorageBytes(type);
    const x86::Mem mem = SlotMemAt(slots, dstId, bytes - 1);

    const std::uint32_t mask = (1u << top) - 1;
    EMUX_ASM(e.Asm->and_(Sized(mem, 1), imm(static_cast<int>(mask))));

    if (!SignedLike(repr))
    {
        return;
    }

    const Label done = e.Asm->new_label();
    EMUX_ASM(e.Asm->test(Sized(mem, 1), imm(static_cast<int>(1u << (top - 1)))));
    EMUX_ASM(e.Asm->jz(done));
    EMUX_ASM(e.Asm->or_(Sized(mem, 1), imm(static_cast<int>(~mask & 0xFFu))));
    EMUX_ASM(e.Asm->bind(done));
}

void EmitShiftCount(
    Emitter& e,
    const Exir::Value& count,
    std::uint32_t bytes,
    StackSlots& slots
)
{
    const Label huge = e.Asm->new_label();
    const Label done = e.Asm->new_label();
    const std::uint64_t bits = static_cast<std::uint64_t>(bytes) * 8;

    if (IsRegion(count.Ty))
    {
        // A contagem e um valor largo: so os 32 bits baixos contam, qualquer
        // byte alto nao nulo excede a largura total.
        EmitOperandAddress(e, count, slots, x86::r11, 0);

        const Label scan = e.Asm->new_label();
        EMUX_ASM(e.Asm->mov(x86::r8d, Sized(x86::ptr(x86::r11), 4)));
        EMUX_ASM(e.Asm->mov(x86::r10d, imm(4)));
        EMUX_ASM(e.Asm->bind(scan));
        EMUX_ASM(e.Asm->cmp(x86::r10d, imm(static_cast<int>(StorageBytes(count.Ty)))));
        EMUX_ASM(e.Asm->jae(done));
        EMUX_ASM(e.Asm->cmp(Sized(x86::ptr(x86::r11, x86::r10, 0, 0, 1), 1), imm(0)));
        EMUX_ASM(e.Asm->jne(huge));
        EMUX_ASM(e.Asm->inc(x86::r10d));
        EMUX_ASM(e.Asm->jmp(scan));
    }
    else
    {
        EmitOperand(e, count, count.Ty, x86::r8, slots);
        EMUX_ASM(e.Asm->cmp(x86::r8, imm(static_cast<std::int64_t>(bits))));
        EMUX_ASM(e.Asm->jb(done));
    }

    EMUX_ASM(e.Asm->bind(huge));
    EMUX_ASM(e.Asm->mov(x86::r8d, imm(-1)));
    EMUX_ASM(e.Asm->bind(done));
}

void EmitWideBinary(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type& type = inst.ResultTy;
    const std::uint32_t bytes = StorageBytes(type);
    const x86::Mem dstMem = SlotMem(slots, inst.DstId);

    if (inst.Op == Exir::OpCode::Shl || inst.Op == Exir::OpCode::LShr ||
        inst.Op == Exir::OpCode::AShr)
    {
        EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));
        EmitShiftCount(e, inst.Operands[1], bytes, slots);
        EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(bytes))));
        EMUX_ASM(e.Asm->call(GetExternal(e,
            inst.Op == Exir::OpCode::Shl
                ? "__emux_wshl"
                : inst.Op == Exir::OpCode::LShr ? "__emux_wshr" : "__emux_wsar")));
        return;
    }

    if (inst.Op == Exir::OpCode::SDiv || inst.Op == Exir::OpCode::UDiv)
    {
        EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
        EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));
        EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(bytes))));
        EMUX_ASM(e.Asm->call(GetExternal(e,
            inst.Op == Exir::OpCode::SDiv ? "__emux_wsdiv" : "__emux_wudiv")));
        return;
    }

    if (inst.Op == Exir::OpCode::SRem)
    {
        EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
        EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));
        EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(bytes))));
        EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_wsrem")));
        return;
    }

    if (inst.Op == Exir::OpCode::URem)
    {
        // __emux_wurem partilha o destino para quociente e resto: o resto e
        // copiado por ultimo, pelo que o resultado final e o resto.
        EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
        EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));
        EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(bytes))));
        EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_wurem")));
        return;
    }

    const char* helper = nullptr;
    switch (inst.Op)
    {
        case Exir::OpCode::Add: helper = "__emux_wadd"; break;
        case Exir::OpCode::Sub: helper = "__emux_wsub"; break;
        case Exir::OpCode::Mul: helper = "__emux_wmul"; break;
        case Exir::OpCode::And: helper = "__emux_wand"; break;
        case Exir::OpCode::Or: helper = "__emux_wor"; break;
        case Exir::OpCode::Xor: helper = "__emux_wxor"; break;
        default: break;
    }

    if (helper == nullptr)
    {
        throw std::runtime_error(
            std::string("asmjit x64: wide operation not supported (") +
            OpName(inst.Op) + ").");
    }

    EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
    EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
    EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));
    EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(bytes))));
    EMUX_ASM(e.Asm->call(GetExternal(e, helper)));
}

void EmitFloatBinary(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type& type = inst.ResultTy;
    const Type repr = type.Representation();

    const char* helper = nullptr;
    switch (inst.Op)
    {
        case Exir::OpCode::Add: helper = "__emux_f_add"; break;
        case Exir::OpCode::Sub: helper = "__emux_f_sub"; break;
        case Exir::OpCode::Mul: helper = "__emux_f_mul"; break;
        case Exir::OpCode::SDiv:
        case Exir::OpCode::UDiv: helper = "__emux_f_div"; break;
        default: break;
    }

    if (helper == nullptr)
    {
        throw std::runtime_error(
            "asmjit x64: binary operation on float '" + repr.ToString() + "'.");
    }

    EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
    EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
    EMUX_ASM(e.Asm->lea(x86::rcx, SlotMem(slots, inst.DstId)));
    EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(FloatSpec(repr)))));

    EMUX_ASM(e.Asm->call(GetExternal(e, helper)));

    EmitNormalizeSlot(e, slots, inst.DstId, type);
}

void EmitFixedBinary(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type& type = inst.ResultTy;
    const Type repr = type.Representation();
    const std::uint32_t bytes = StorageBytes(type);

    switch (inst.Op)
    {
        case Exir::OpCode::Add:
        case Exir::OpCode::Sub:
        {
            const bool subtract = inst.Op == Exir::OpCode::Sub;

            if (IsRegion(type))
            {
                EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
                EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
                EMUX_ASM(e.Asm->lea(x86::rcx, SlotMem(slots, inst.DstId)));
                EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(bytes))));
                EMUX_ASM(e.Asm->call(GetExternal(e,
                    subtract ? "__emux_wsub" : "__emux_wadd")));
                EmitWideMask(e, inst.DstId, type, slots);
                return;
            }

            EmitOperand(e, inst.Operands[0], type, x86::rax, slots);
            EmitOperand(e, inst.Operands[1], type, x86::rcx, slots);
            if (subtract)
            {
                EMUX_ASM(e.Asm->sub(x86::rax, x86::rcx));
            }
            else
            {
                EMUX_ASM(e.Asm->add(x86::rax, x86::rcx));
            }
            Isolate(e, x86::rax, type);
            EMUX_ASM(e.Asm->mov(Sized(SlotMem(slots, inst.DstId), 8), x86::rax));
            return;
        }

        case Exir::OpCode::Mul:
        case Exir::OpCode::SDiv:
        case Exir::OpCode::UDiv:
        {
            const bool divide = inst.Op != Exir::OpCode::Mul;
            const char* helper = divide ? "__emux_q_div" : "__emux_q_mul";

            EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
            EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
            EMUX_ASM(e.Asm->lea(x86::rcx, SlotMem(slots, inst.DstId)));

            const std::uint64_t packed =
                static_cast<std::uint64_t>(bytes) |
                (static_cast<std::uint64_t>(repr.Scale) << 32);

            EmitImmediate(e, packed, x86::r9);
            EMUX_ASM(e.Asm->call(GetExternal(e, helper)));

            if (IsRegion(type))
            {
                EmitWideMask(e, inst.DstId, type, slots);
            }
            else
            {
                EmitNormalizeSlot(e, slots, inst.DstId, type);
            }
            return;
        }

        case Exir::OpCode::SRem:
        case Exir::OpCode::URem:
        {
            // Os dois lados partilham a escala, pelo que o resto cru dos bytes
            // escalados ja e o resto do numero.
            EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
            EmitOperandAddress(e, inst.Operands[1], slots, x86::r8, 1);
            EMUX_ASM(e.Asm->lea(x86::rcx, SlotMem(slots, inst.DstId)));
            EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(bytes))));
            EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_wsrem")));

            if (IsRegion(type))
            {
                EmitWideMask(e, inst.DstId, type, slots);
            }
            else
            {
                EmitNormalizeSlot(e, slots, inst.DstId, type);
            }
            return;
        }

        default:
            throw std::runtime_error(
                std::string("asmjit x64: binary operation on fixed point '") +
                repr.ToString() + "' (" + OpName(inst.Op) + ").");
    }
}

void EmitWideCompare(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type valueType = inst.Operands[0].Ty.Representation();
    const std::uint32_t bytes = StorageBytes(valueType);

    EmitOperandAddress(e, inst.Operands[0], slots, x86::rcx, 0);
    EmitOperandAddress(e, inst.Operands[1], slots, x86::rdx, 1);
    EMUX_ASM(e.Asm->mov(x86::r8d, imm(static_cast<int>(bytes))));
    EMUX_ASM(e.Asm->mov(x86::r9d, imm(SignedLike(valueType) ? 1 : 0)));
    EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_wcmp")));

    // A rotina devolve -1, 0 ou +1: a decisao e sempre a variante com sinal.
    EMUX_ASM(e.Asm->cmp(x86::eax, imm(0)));
    EmitSetcc(e, inst.Op, true, x86::al);
    EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
    EMUX_ASM(e.Asm->mov(Sized(SlotMem(slots, inst.DstId), 8), x86::rax));
}

void EmitFloatCompare(
    Emitter& e,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    Type valueType = inst.Operands[0].Ty.Representation();
    const x86::Mem dstMem = Sized(SlotMem(slots, inst.DstId), 8);

    EmitOperandAddress(e, inst.Operands[0], slots, x86::rcx, 0);
    EmitOperandAddress(e, inst.Operands[1], slots, x86::rdx, 1);
    EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(FloatSpec(valueType)))));
    EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_f_cmp")));

    Label nanLabel = e.Asm->new_label();
    Label doneLabel = e.Asm->new_label();

    // cmp eax, 127; je nanLabel  (NaN: eq=false, ne=true, lt/gt/le/ge=false)
    EMUX_ASM(e.Asm->cmp(x86::eax, imm(127)));
    EMUX_ASM(e.Asm->je(nanLabel));

    // Comparacao normal: cmp eax, 0; setcc al
    EMUX_ASM(e.Asm->cmp(x86::eax, imm(0)));
    EmitSetcc(e, inst.Op, true, x86::al);
    EMUX_ASM(e.Asm->jmp(doneLabel));

    // nanLabel:
    EMUX_ASM(e.Asm->bind(nanLabel));
    if (inst.Op == Exir::OpCode::CmpNe)
    {
        EMUX_ASM(e.Asm->mov(x86::al, imm(1)));
    }
    else
    {
        EMUX_ASM(e.Asm->mov(x86::al, imm(0)));
    }

    // doneLabel:
    EMUX_ASM(e.Asm->bind(doneLabel));
    EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
    EMUX_ASM(e.Asm->mov(dstMem, x86::rax));
}

void EmitWideUnary(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const std::uint32_t bytes = StorageBytes(inst.ResultTy);

    const char* helper = nullptr;
    switch (inst.Op)
    {
        case Exir::OpCode::Neg: helper = "__emux_wneg"; break;
        case Exir::OpCode::Not: helper = "__emux_wnot"; break;
        default: break;
    }

    if (helper == nullptr)
    {
        throw std::runtime_error(
            std::string("asmjit x64: wide unary operation (") +
            OpName(inst.Op) + ").");
    }

    EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
    EMUX_ASM(e.Asm->lea(x86::rcx, SlotMem(slots, inst.DstId)));
    EMUX_ASM(e.Asm->mov(x86::r8d, imm(static_cast<int>(bytes))));
    EMUX_ASM(e.Asm->call(GetExternal(e, helper)));
}

void EmitCast(Emitter& e, const Exir::Instruction& inst, StackSlots& slots);

void EmitConv(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type dst = inst.ResultTy;
    const Type src = inst.Operands[0].Ty.IsValid() ? inst.Operands[0].Ty : dst;

    const Type dstRepr = dst.Representation();
    const Type srcRepr = src.Representation();

    if (!dstRepr.IsFloat() && !dstRepr.IsFixed() &&
        !srcRepr.IsFloat() && !srcRepr.IsFixed())
    {
        // Inteiro <-> inteiro (ou ponteiro): muda a largura, nao o padrao.
        EmitCast(e, inst, slots);
        return;
    }

    const std::uint32_t dstBytes = StorageBytes(dstRepr);
    const std::uint32_t srcBytes = StorageBytes(srcRepr);
    const x86::Mem dstMem = SlotMem(slots, inst.DstId);

    if (dstRepr.IsFloat())
    {
        const char* helper = "__emux_f_from_int";

        if (srcRepr.IsFloat())
        {
            helper = "__emux_f_convert";
        }
        else if (srcRepr.IsFixed())
        {
            helper = "__emux_f_from_fixed";
        }

        EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));

        if (srcRepr.IsFloat())
        {
            EMUX_ASM(e.Asm->mov(x86::r8d, imm(static_cast<int>(FloatSpec(dstRepr)))));
            EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(FloatSpec(srcRepr)))));
        }
        else if (srcRepr.IsFixed())
        {
            const std::uint64_t packed =
                static_cast<std::uint64_t>(srcBytes) |
                (static_cast<std::uint64_t>(srcRepr.Scale) << 16);

            EmitImmediate(e, packed, x86::r8);
            EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(FloatSpec(dstRepr)))));
        }
        else
        {
            const std::uint64_t signedFlag = srcRepr.IsSigned() ? 1 : 0;
            const std::uint64_t packed =
                static_cast<std::uint64_t>(srcBytes) | (signedFlag << 16);

            EmitImmediate(e, packed, x86::r8);
            EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(FloatSpec(dstRepr)))));
        }

        EMUX_ASM(e.Asm->call(GetExternal(e, helper)));

        if (IsRegion(dst))
        {
            EmitWideMask(e, inst.DstId, dst, slots);
        }
        else
        {
            EmitNormalizeSlot(e, slots, inst.DstId, dst);
        }
        return;
    }

    if (dstRepr.IsFixed())
    {
        EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));

        if (srcRepr.IsFloat())
        {
            const std::uint64_t packed =
                static_cast<std::uint64_t>(dstBytes) |
                (static_cast<std::uint64_t>(dstRepr.Scale) << 16);

            EmitImmediate(e, packed, x86::r8);
            EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(FloatSpec(srcRepr)))));
            EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_f_to_fixed")));
        }
        else
        {
            const int sourceScale = srcRepr.IsFixed() ? static_cast<int>(srcRepr.Scale) : 0;
            const int shift = static_cast<int>(dstRepr.Scale) - sourceScale;

            const std::uint64_t packed =
                static_cast<std::uint64_t>(dstBytes) |
                (static_cast<std::uint64_t>(srcBytes) << 16) |
                (SignedLike(srcRepr) ? (1ull << 32) : 0);

            EmitImmediate(e, packed, x86::r8);
            EMUX_ASM(e.Asm->mov(x86::r9d, imm(shift)));
            EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_q_rescale")));
        }

        if (IsRegion(dst))
        {
            EmitWideMask(e, inst.DstId, dst, slots);
        }
        else
        {
            EmitNormalizeSlot(e, slots, inst.DstId, dst);
        }
        return;
    }

    // Destino inteiro ou ponteiro.
    if (srcRepr.IsFloat())
    {
        EmitOperandAddress(e, inst.Operands[0], slots, x86::r8, 0);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));
        EMUX_ASM(e.Asm->mov(x86::edx, imm(static_cast<int>(dstBytes))));
        EMUX_ASM(e.Asm->mov(x86::r9d, imm(static_cast<int>(FloatSpec(srcRepr)))));
        EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_f_to_int")));
    }
    else
    {
        // Ponto fixo -> inteiro: desfaz a escala.
        EmitOperandAddress(e, inst.Operands[0], slots, x86::rdx, 0);
        EMUX_ASM(e.Asm->lea(x86::rcx, dstMem));

        const std::uint64_t packed =
            static_cast<std::uint64_t>(dstBytes) |
            (static_cast<std::uint64_t>(srcBytes) << 16) |
            (1ull << 32);

        EmitImmediate(e, packed, x86::r8);
        EMUX_ASM(e.Asm->mov(x86::r9d, imm(-static_cast<int>(srcRepr.Scale))));
        EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_q_rescale")));
    }

    if (IsRegion(dst))
    {
        EmitWideMask(e, inst.DstId, dst, slots);
    }
    else
    {
        EmitNormalizeSlot(e, slots, inst.DstId, dst);
    }
}

// ---------------------------------------------------------------------------
// Instrucoes
// ---------------------------------------------------------------------------

void EmitArithmetic(
    Emitter& e,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Type& type = inst.ResultTy;
    const Exir::Value& left = inst.Operands[0];
    const Exir::Value& right = inst.Operands[1];

    if (type.IsFloat())
    {
        EmitFloatBinary(e, inst, slots);
        return;
    }

    if (type.IsFixed())
    {
        EmitFixedBinary(e, inst, slots);
        return;
    }

    if (IsRegion(type))
    {
        EmitWideBinary(e, inst, slots);
        EmitWideMask(e, inst.DstId, type, slots);
        return;
    }

    const x86::Mem dstMem = StackMem(slots, inst.DstId, 8);

    switch (inst.Op)
    {
        case Exir::OpCode::Add:
        case Exir::OpCode::Sub:
        case Exir::OpCode::Mul:
        case Exir::OpCode::And:
        case Exir::OpCode::Or:
        case Exir::OpCode::Xor:
        {
            EmitOperand(e, left, type, x86::rax, slots);
            EmitOperand(e, right, type, x86::rcx, slots);

            switch (inst.Op)
            {
                case Exir::OpCode::Add: EMUX_ASM(e.Asm->add(x86::rax, x86::rcx)); break;
                case Exir::OpCode::Sub: EMUX_ASM(e.Asm->sub(x86::rax, x86::rcx)); break;
                case Exir::OpCode::Mul: EMUX_ASM(e.Asm->imul(x86::rax, x86::rcx)); break;
                case Exir::OpCode::And: EMUX_ASM(e.Asm->and_(x86::rax, x86::rcx)); break;
                case Exir::OpCode::Or: EMUX_ASM(e.Asm->or_(x86::rax, x86::rcx)); break;
                default: EMUX_ASM(e.Asm->xor_(x86::rax, x86::rcx)); break;
            }

            Isolate(e, x86::rax, type);
            EMUX_ASM(e.Asm->mov(Sized(dstMem, 8), x86::rax));
            return;
        }

        case Exir::OpCode::Shl:
        case Exir::OpCode::LShr:
        case Exir::OpCode::AShr:
        {
            const bool arithmetic = inst.Op == Exir::OpCode::AShr && SignedLike(type);
            const std::uint64_t bits = type.Representation().Bits;

            if (right.Kind == Exir::ValueKind::Constant)
            {
                const std::uint64_t count = Canonicalize(right.Imm, right.Ty);

                if (count >= bits)
                {
                    if (arithmetic)
                    {
                        if (left.Kind == Exir::ValueKind::Constant)
                        {
                            const std::uint64_t value = Canonicalize(left.Imm, type);
                            EmitImmediate(e,
                                (value & (1ull << (bits - 1))) ? ~0ull : 0ull,
                                x86::rax);
                        }
                        else
                        {
                            EmitOperand(e, left, type, x86::rax, slots);
                            EMUX_ASM(e.Asm->sar(x86::rax, imm(63)));
                        }
                    }
                    else
                    {
                        EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
                    }

                    EMUX_ASM(e.Asm->mov(Sized(dstMem, 8), x86::rax));
                    return;
                }

                EmitOperand(e, left, type, x86::rax, slots);

                if (inst.Op == Exir::OpCode::Shl)
                {
                    EMUX_ASM(e.Asm->shl(x86::rax, imm(static_cast<int>(count))));
                }
                else if (arithmetic)
                {
                    EMUX_ASM(e.Asm->sar(x86::rax, imm(static_cast<int>(count))));
                }
                else
                {
                    EMUX_ASM(e.Asm->shr(x86::rax, imm(static_cast<int>(count))));
                }

                Isolate(e, x86::rax, type);
                EMUX_ASM(e.Asm->mov(Sized(dstMem, 8), x86::rax));
                return;
            }

            EmitOperand(e, left, type, x86::rax, slots);
            EmitOperand(e, right, type, x86::rcx, slots);

            if (inst.Op == Exir::OpCode::Shl)
            {
                EMUX_ASM(e.Asm->shl(x86::rax, x86::cl));
            }
            else if (arithmetic)
            {
                EMUX_ASM(e.Asm->sar(x86::rax, x86::cl));
            }
            else
            {
                EMUX_ASM(e.Asm->shr(x86::rax, x86::cl));
            }

            Isolate(e, x86::rax, type);
            EMUX_ASM(e.Asm->mov(Sized(dstMem, 8), x86::rax));
            return;
        }

        case Exir::OpCode::UDiv:
        case Exir::OpCode::SDiv:
        case Exir::OpCode::URem:
        case Exir::OpCode::SRem:
        {
            const bool isSigned = inst.Op == Exir::OpCode::SDiv || inst.Op == Exir::OpCode::SRem;
            const bool wantsRemainder = inst.Op == Exir::OpCode::URem || inst.Op == Exir::OpCode::SRem;

            EmitOperand(e, left, type, x86::rax, slots);
            EmitOperand(e, right, type, x86::rcx, slots);

            const bool divisorKnown = right.Kind == Exir::ValueKind::Constant;
            const std::uint64_t divisorImm = Canonicalize(right.Imm, type);

            if (!divisorKnown || divisorImm == 0)
            {
                const Label ok = e.Asm->new_label();
                EMUX_ASM(e.Asm->test(x86::rcx, x86::rcx));
                EMUX_ASM(e.Asm->jnz(ok));
                EMUX_ASM(e.Asm->ud2());
                EMUX_ASM(e.Asm->bind(ok));
            }

            if (isSigned && (!divisorKnown || divisorImm == ~0ull))
            {
                const std::uint32_t bits = type.Representation().Bits;
                const std::uint64_t minVal = Canonicalize(1ull << (bits - 1), type);
                const Label ok = e.Asm->new_label();
                EMUX_ASM(e.Asm->cmp(x86::rcx, imm(-1)));
                EMUX_ASM(e.Asm->jne(ok));
                EmitImmediate(e, minVal, x86::r11);
                EMUX_ASM(e.Asm->cmp(x86::rax, x86::r11));
                EMUX_ASM(e.Asm->jne(ok));
                EMUX_ASM(e.Asm->ud2());
                EMUX_ASM(e.Asm->bind(ok));
            }

            if (isSigned)
            {
                EMUX_ASM(e.Asm->cqo());
                EMUX_ASM(e.Asm->idiv(x86::rcx));
            }
            else
            {
                EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
                EMUX_ASM(e.Asm->div(x86::rcx));
            }

            if (wantsRemainder)
            {
                EMUX_ASM(e.Asm->mov(x86::rax, x86::rdx));
            }

            Isolate(e, x86::rax, type);
            EMUX_ASM(e.Asm->mov(Sized(dstMem, 8), x86::rax));
            return;
        }

        default:
            throw std::runtime_error(
                std::string("asmjit x64: unsupported arithmetic (") + OpName(inst.Op) + ").");
    }
}

void EmitCompare(
    Emitter& e,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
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
        inst.Operands[1].Ty.Representation().GetByteSize() > valueType.Representation().GetByteSize())
    {
        valueType = inst.Operands[1].Ty.Representation();
    }

    if (valueType.IsFloat())
    {
        EmitFloatCompare(e, inst, slots);
        return;
    }

    if (IsRegion(valueType))
    {
        EmitWideCompare(e, inst, slots);
        return;
    }

    EmitOperand(e, inst.Operands[0], valueType, x86::rax, slots);
    EmitOperand(e, inst.Operands[1], valueType, x86::rcx, slots);

    EMUX_ASM(e.Asm->cmp(x86::rax, x86::rcx));
    EmitSetcc(e, inst.Op, SignedLike(valueType), x86::al);
    EMUX_ASM(e.Asm->movzx(x86::eax, x86::al));
    StoreSlot(e, slots, inst.DstId, x86::rax);
}

void EmitUnary(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type& type = inst.ResultTy;
    const Type repr = type.Representation();

    if (type.IsFloat())
    {
        if (inst.Op != Exir::OpCode::Neg)
        {
            throw std::runtime_error(
                "asmjit x64: unary operation on float '" + repr.ToString() + "'.");
        }

        // Negar um float e inverter o bit de sinal; o resto do padrao nao se
        // toca, nem o isolamento de largura.
        if (IsRegion(type))
        {
            const std::uint32_t bytes = StorageBytes(type);
            EmitWideCopy(e, inst.Operands[0], inst.DstId, bytes, slots, false);
            EMUX_ASM(e.Asm->xor_(
                Sized(SlotMemAt(slots, inst.DstId, bytes - 1), 1),
                imm(static_cast<int>(1u << ((repr.Bits - 1) % 8)))));
            return;
        }

        EmitOperand(e, inst.Operands[0], type, x86::rax, slots);
        // O bit de sinal pode nao caber num imediato de 32 bits (f32/f64),
        // por isso a mascara passa por um registo.
        EmitImmediate(e, 1ull << (repr.Bits - 1), x86::r11);
        EMUX_ASM(e.Asm->xor_(x86::rax, x86::r11));
        EMUX_ASM(e.Asm->mov(Sized(SlotMem(slots, inst.DstId), 8), x86::rax));
        return;
    }

    if (IsRegion(type))
    {
        EmitWideUnary(e, inst, slots);
        EmitWideMask(e, inst.DstId, type, slots);
        return;
    }

    EmitOperand(e, inst.Operands[0], type, x86::rax, slots);

    if (inst.Op == Exir::OpCode::Neg)
    {
        EMUX_ASM(e.Asm->neg(x86::rax));
    }
    else if (inst.Op == Exir::OpCode::Not)
    {
        EMUX_ASM(e.Asm->not_(x86::rax));
    }
    else
    {
        throw std::runtime_error(
            std::string("asmjit x64: unsupported unary (") + OpName(inst.Op) + ").");
    }

    Isolate(e, x86::rax, type);
    StoreSlot(e, slots, inst.DstId, x86::rax);
}

void EmitCast(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type& dst = inst.ResultTy;
    const Type src = inst.Operands[0].Ty.IsValid() ? inst.Operands[0].Ty : dst;

    if (IsRegion(dst))
    {
        const bool signedFill = inst.Op != Exir::OpCode::ZExt && SignedLike(src);

        EmitWideExtendFill(
            e, inst.Operands[0], src, inst.DstId, StorageBytes(dst), signedFill, slots
        );
        EmitWideMask(e, inst.DstId, dst, slots);
        return;
    }

    // Destino escalonar: ler com o tipo do destino isola ja os bits uteis, e
    // quando a origem e uma regiao larga ficam os seus bytes baixos, que e a
    // truncacao pedida.
    EmitOperand(e, inst.Operands[0], dst, x86::rax, slots);
    StoreSlot(e, slots, inst.DstId, x86::rax);
}

void EmitCall(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    static const x86::Gp argRegs[4] = { x86::rcx, x86::rdx, x86::r8, x86::r9 };

    if (!inst.Extra || inst.Extra->Text.empty())
    {
        throw std::runtime_error("asmjit x64: call without a target symbol.");
    }

    const std::vector<Exir::Value>& arguments = inst.Extra->Arguments;
    const std::size_t count = arguments.size();
    const std::size_t stackCount = count > 4 ? count - 4 : 0;
    const std::uint32_t reserved =
        (32 + static_cast<std::uint32_t>(stackCount) * 8 + 15) & ~15u;

    if (stackCount > 0)
    {
        EMUX_ASM(e.Asm->sub(x86::rsp, imm(reserved)));
    }

    for (std::size_t i = 0; i < count; ++i)
    {
        const Exir::Value& argument = arguments[i];
        const Type& type = argument.Ty;

        if (IsRegion(type))
        {
            throw std::runtime_error(
                "asmjit x64: argument wider than 64 bits in a call ('" + type.ToString() + "').");
        }

        if (i < 4)
        {
            EmitOperand(e, argument, type, argRegs[i], slots);
            continue;
        }

        EmitOperand(e, argument, type, x86::rax, slots);
        EMUX_ASM(e.Asm->mov(
            Sized(x86::ptr(x86::rsp, static_cast<std::int32_t>(32 + 8 * (i - 4))), 8),
            x86::rax));
    }

    EMUX_ASM(e.Asm->call(GetExternal(e, inst.Extra->Text)));

    if (stackCount > 0)
    {
        EMUX_ASM(e.Asm->add(x86::rsp, imm(reserved)));
    }

    if (inst.ResultTy.IsValid() && !inst.ResultTy.IsVoid())
    {
        if (IsRegion(inst.ResultTy))
        {
            throw std::runtime_error(
                "asmjit x64: return wider than 64 bits ('" + inst.ResultTy.ToString() + "').");
        }

        StoreSlot(e, slots, inst.DstId, x86::rax);
        EmitNormalizeSlot(e, slots, inst.DstId, inst.ResultTy);
    }
}

void EmitMemcpyOrMemset(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    if (inst.Operands[2].Kind != Exir::ValueKind::Constant)
    {
        throw std::runtime_error("asmjit x64: non-literal size in memcpy/memset.");
    }

    EMUX_ASM(e.Asm->push(x86::rsi));
    EMUX_ASM(e.Asm->push(x86::rdi));
    EmitPointer(e, inst.Operands[0], x86::rdi, slots);

    if (inst.Op == Exir::OpCode::Memcpy)
    {
        EmitPointer(e, inst.Operands[1], x86::rsi, slots);
    }
    else
    {
        EMUX_ASM(e.Asm->mov(x86::al, imm(static_cast<int>(inst.Operands[1].Imm & 0xFF))));
    }

    EmitImmediate(e, inst.Operands[2].Imm, x86::rcx);
    if (inst.Op == Exir::OpCode::Memcpy)
    {
        EMUX_ASM(e.Asm->rep().movsb());
    }
    else
    {
        EMUX_ASM(e.Asm->rep().stosb());
    }
    EMUX_ASM(e.Asm->pop(x86::rdi));
    EMUX_ASM(e.Asm->pop(x86::rsi));
}

void EmitMemcmp(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    if (inst.Operands[2].Kind != Exir::ValueKind::Constant)
    {
        throw std::runtime_error("asmjit x64: non-literal size in memcmp.");
    }

    const Label equal = e.Asm->new_label();
    const Label done = e.Asm->new_label();

    EMUX_ASM(e.Asm->push(x86::rsi));
    EMUX_ASM(e.Asm->push(x86::rdi));
    EmitPointer(e, inst.Operands[0], x86::rsi, slots);
    EmitPointer(e, inst.Operands[1], x86::rdi, slots);
    EMUX_ASM(e.Asm->mov(x86::ecx, imm(static_cast<int>(inst.Operands[2].Imm))));
    EMUX_ASM(e.Asm->repe().cmpsb());
    EMUX_ASM(e.Asm->je(equal));
    EMUX_ASM(e.Asm->mov(x86::eax, imm(1)));
    EMUX_ASM(e.Asm->mov(x86::edx, imm(-1)));
    EMUX_ASM(e.Asm->cmovc(x86::eax, x86::edx));
    EMUX_ASM(e.Asm->jmp(done));
    EMUX_ASM(e.Asm->bind(equal));
    EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
    EMUX_ASM(e.Asm->bind(done));
    EMUX_ASM(e.Asm->movsxd(x86::rax, x86::eax));
    StoreSlot(e, slots, inst.DstId, x86::rax);
    EMUX_ASM(e.Asm->pop(x86::rdi));
    EMUX_ASM(e.Asm->pop(x86::rsi));
}

void EmitSelect(Emitter& e, const Exir::Instruction& inst, StackSlots& slots)
{
    const Type& type = inst.ResultTy;

    if (IsRegion(type))
    {
        throw std::runtime_error(
            "asmjit x64: select on '" + type.ToString() + "' is not implemented yet.");
    }

    const Type condType = inst.Operands[0].Ty.IsValid()
        ? inst.Operands[0].Ty
        : Type::MakeUnsigned(8);

    EmitOperand(e, inst.Operands[0], condType, x86::rdx, slots);
    EmitOperand(e, inst.Operands[1], type, x86::rax, slots);
    EmitOperand(e, inst.Operands[2], type, x86::rcx, slots);

    EMUX_ASM(e.Asm->test(x86::rdx, x86::rdx));
    EMUX_ASM(e.Asm->cmovne(x86::rax, x86::rcx));
    Isolate(e, x86::rax, type);
    StoreSlot(e, slots, inst.DstId, x86::rax);
}

void EmitInstruction(
    Emitter& e,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    switch (inst.Op)
    {
        case Exir::OpCode::Addr:
        {
            const Exir::Value& base = inst.Operands[0];

            if (base.Kind == Exir::ValueKind::GlobalRef ||
                base.Kind == Exir::ValueKind::External)
            {
                EMUX_ASM(e.Asm->lea(x86::rax, x86::ptr(GetExternal(e, GlobalName(e, base)))));
            }
            else if (base.Kind == Exir::ValueKind::LocalSlot)
            {
                EMUX_ASM(e.Asm->lea(x86::rax, LocalMem(slots, base.Id)));
            }
            else if (base.Kind == Exir::ValueKind::Temp)
            {
                EMUX_ASM(e.Asm->lea(x86::rax, x86::ptr(x86::rbp, slots.GetTemp(base.Id))));
            }
            else
            {
                throw std::runtime_error("asmjit x64: addr of an operand without storage.");
            }

            StoreSlot(e, slots, inst.DstId, x86::rax);
            return;
        }

        case Exir::OpCode::Gep:
        {
            EmitPointer(e, inst.Operands[0], x86::rax, slots);
            EmitOperand(e, inst.Operands[1], inst.Operands[1].Ty, x86::rcx, slots);

            if (inst.Operands[2].Kind != Exir::ValueKind::Constant)
            {
                throw std::runtime_error("asmjit x64: non-literal 'gep' scale.");
            }

            const std::uint64_t scale = inst.Operands[2].Imm;
            if (scale != 1)
            {
                EMUX_ASM(e.Asm->imul(x86::rcx, x86::rcx, imm(static_cast<std::int64_t>(scale))));
            }

            EMUX_ASM(e.Asm->add(x86::rax, x86::rcx));
            StoreSlot(e, slots, inst.DstId, x86::rax);
            return;
        }

        case Exir::OpCode::Load:
        {
            const Type& type = inst.ResultTy;

            if (IsRegion(type))
            {
                EmitWideCopy(e, inst.Operands[0], inst.DstId, StorageBytes(type), slots, true);
                return;
            }

            EmitPointer(e, inst.Operands[0], x86::rsi, slots);
            LoadTyped(e, x86::ptr(x86::rsi), type, x86::rax);
            StoreSlot(e, slots, inst.DstId, x86::rax);
            return;
        }

        case Exir::OpCode::Store:
        {
            const Type& type = inst.ResultTy;
            const Exir::Value& value = inst.Operands[0];

            if (IsRegion(type))
            {
                // A regiao de destino pode ser mais larga que o valor (um i72
                // guardado num i128): os bytes que faltam recebem a extensao de
                // sinal da origem, nunca o lixo do slot.
                const std::uint32_t dstBytes = StorageBytes(type);

                if (IsRegion(value.Ty))
                {
                    const std::uint32_t srcBytes = StorageBytes(value.Ty);

                    EmitOperandAddress(e, value, slots, x86::r10, 0);
                    EmitPointer(e, inst.Operands[1], x86::r11, slots);

                    // O preenchimento vem antes do wcopy: a chamada ao runtime
                    // em C pode estragar r10/r11.
                    if (srcBytes < dstBytes)
                    {
                        EMUX_ASM(e.Asm->movzx(x86::eax,
                            Sized(x86::ptr(x86::r10,
                                static_cast<std::int32_t>(srcBytes - 1)), 1)));
                        if (SignedLike(value.Ty))
                        {
                            EMUX_ASM(e.Asm->sar(x86::al, imm(7)));
                        }
                        else
                        {
                            EMUX_ASM(e.Asm->xor_(x86::eax, x86::eax));
                        }
                        EmitByteFill(e, x86::r11, srcBytes, dstBytes, x86::al);
                    }

                    EMUX_ASM(e.Asm->mov(x86::rcx, x86::r11));
                    EMUX_ASM(e.Asm->mov(x86::rdx, x86::r10));
                    EMUX_ASM(e.Asm->mov(x86::r8d,
                        imm(static_cast<int>(std::min(srcBytes, dstBytes)))));
                    EMUX_ASM(e.Asm->call(GetExternal(e, "__emux_wcopy")));
                    return;
                }

                EmitOperand(e, value, value.Ty, x86::rax, slots);
                EmitPointer(e, inst.Operands[1], x86::r11, slots);
                EMUX_ASM(e.Asm->mov(Sized(x86::ptr(x86::r11), 8), x86::rax));
                EMUX_ASM(e.Asm->mov(x86::rdx, x86::rax));
                if (SignedLike(value.Ty))
                {
                    EMUX_ASM(e.Asm->sar(x86::rdx, imm(63)));
                }
                else
                {
                    EMUX_ASM(e.Asm->xor_(x86::edx, x86::edx));
                }
                EmitByteFill(e, x86::r11, 8, dstBytes, x86::dl);
                return;
            }

            EmitOperand(e, inst.Operands[0], type, x86::rax, slots);
            EmitPointer(e, inst.Operands[1], x86::rdx, slots);
            StoreExact(e, x86::ptr(x86::rdx), StorageBytes(type), x86::rax);
            return;
        }

        case Exir::OpCode::Memcpy:
        case Exir::OpCode::Memset:
            EmitMemcpyOrMemset(e, inst, slots);
            return;

        case Exir::OpCode::Memcmp:
            EmitMemcmp(e, inst, slots);
            return;

        case Exir::OpCode::Add:
        case Exir::OpCode::Sub:
        case Exir::OpCode::Mul:
        case Exir::OpCode::UDiv:
        case Exir::OpCode::SDiv:
        case Exir::OpCode::URem:
        case Exir::OpCode::SRem:
        case Exir::OpCode::And:
        case Exir::OpCode::Or:
        case Exir::OpCode::Xor:
        case Exir::OpCode::Shl:
        case Exir::OpCode::LShr:
        case Exir::OpCode::AShr:
            EmitArithmetic(e, inst, slots);
            return;

        case Exir::OpCode::CmpEq:
        case Exir::OpCode::CmpNe:
        case Exir::OpCode::CmpUlt:
        case Exir::OpCode::CmpSlt:
        case Exir::OpCode::CmpUle:
        case Exir::OpCode::CmpSle:
        case Exir::OpCode::CmpUgt:
        case Exir::OpCode::CmpSgt:
        case Exir::OpCode::CmpUge:
        case Exir::OpCode::CmpSge:
            EmitCompare(e, inst, slots);
            return;

        case Exir::OpCode::Neg:
        case Exir::OpCode::Not:
            EmitUnary(e, inst, slots);
            return;

        case Exir::OpCode::Conv:
            EmitConv(e, inst, slots);
            return;

        case Exir::OpCode::Trunc:
        case Exir::OpCode::ZExt:
        case Exir::OpCode::SExt:
        case Exir::OpCode::BitCast:
        case Exir::OpCode::PtrToInt:
        case Exir::OpCode::IntToPtr:
            EmitCast(e, inst, slots);
            return;

        case Exir::OpCode::Select:
            EmitSelect(e, inst, slots);
            return;

        case Exir::OpCode::Call:
            EmitCall(e, inst, slots);
            return;

        case Exir::OpCode::Trap:
            EMUX_ASM(e.Asm->ud2());
            return;

        default:
            throw std::runtime_error(
                std::string("asmjit x64: opcode without lowering (") + OpName(inst.Op) + ").");
    }
}

void EmitTerminator(
    Emitter& e,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    auto epilogue = [&e, &slots]()
    {
        if (slots.Mode == StackSlots::FrameMode::StackPointer)
        {
            FILE* ef = fopen("asmjit_epilogue.txt", "a");
            if (ef) { fprintf(ef, "EPILOGUE: mov rsp, r10\n"); fclose(ef); }
            EMUX_ASM(e.Asm->mov(x86::rsp, x86::r10));
        }
        else
        {
            EMUX_ASM(e.Asm->mov(x86::rsp, x86::rbp));
            EMUX_ASM(e.Asm->pop(x86::rbp));
        }
        EMUX_ASM(e.Asm->ret());
    };

    auto blockLabel = [&e](std::uint32_t id) -> Label
    {
        if (!e.BlockLabels)
        {
            throw std::runtime_error("asmjit x64: branch outside a function.");
        }
        return e.BlockLabels->at(id);
    };

    switch (inst.Op)
    {
        case Exir::OpCode::Br:
            EMUX_ASM(e.Asm->jmp(blockLabel(inst.Operands[0].Id)));
            return;

        case Exir::OpCode::CBr:
        {
            const Exir::Value& cond = inst.Operands[0];

            if (cond.Kind == Exir::ValueKind::Constant)
            {
                EMUX_ASM(e.Asm->jmp(blockLabel(
                    cond.Imm != 0 ? inst.Operands[1].Id : inst.Operands[2].Id)));
                return;
            }

            EmitOperand(e, cond, cond.Ty.IsValid() ? cond.Ty : Type::MakeUnsigned(8),
                x86::rax, slots);
            EMUX_ASM(e.Asm->test(x86::eax, x86::eax));
            EMUX_ASM(e.Asm->jnz(blockLabel(inst.Operands[1].Id)));
            EMUX_ASM(e.Asm->jmp(blockLabel(inst.Operands[2].Id)));
            return;
        }

        case Exir::OpCode::Ret:
        {
            const Exir::Value& value = inst.Operands[0];

            if (value.Kind != Exir::ValueKind::None)
            {
                const Type type = value.Ty.IsValid() ? value.Ty : inst.ResultTy;

                if (IsRegion(type))
                {
                    throw std::runtime_error(
                        "asmjit x64: return wider than 64 bits ('" + type.ToString() + "').");
                }

                EmitOperand(e, value, type, x86::rax, slots);
            }

            epilogue();
            return;
        }

        case Exir::OpCode::Unreachable:
            EMUX_ASM(e.Asm->int3());
            return;

        default:
            throw std::runtime_error("asmjit x64: unsupported terminator.");
    }
}

void EmitFunction(
    Emitter& e,
    const Exir::Function& function,
    std::unordered_map<std::string, std::uint32_t>& functionOffsets
)
{
    StackSlots slots;
    const auto liveLocals = CollectReferencedLocalIds(function);
    for (const Exir::LocalSlot& local : function.Locals)
    {
        if (liveLocals.contains(local.Id))
        {
            slots.AllocateLocal(local.Id, static_cast<int>(SlotBytes(local.Ty)));
        }
    }

    for (std::size_t i = 0; i < 2; ++i)
    {
        ScratchMem(slots, i);
    }

    for (const auto& block : function.Blocks)
    {
        if (!block) continue;
        for (const Exir::Instruction& inst : block->Instructions)
        {
            if (inst.ResultTy.IsValid() && !inst.ResultTy.IsVoid() &&
                inst.Op != Exir::OpCode::Store &&
                inst.Op != Exir::OpCode::Memcpy &&
                inst.Op != Exir::OpCode::Memset)
            {
                slots.AllocateTemp(inst.DstId, static_cast<int>(SlotBytes(inst.ResultTy)));
            }
        }
    }

    std::unordered_map<std::uint32_t, Label> blockLabels;
    for (const auto& block : function.Blocks)
    {
        if (!block) continue;
        blockLabels.emplace(block->Id, e.Asm->new_label());
    }

    e.BlockLabels = &blockLabels;

    const std::uint32_t functionOffset =
        static_cast<std::uint32_t>(e.Text->buffer_size());
    functionOffsets.emplace(function.Name, functionOffset);

    // Modo frameless quando [[noframe]] esta ativo e nao ha parametros
    // empilhados (5+): veja comentario no X64Generator.
    const bool frameless = function.IsNoFrame &&
        function.Parameters.size() <= 4;
    slots.Mode = frameless ? StackSlots::FrameMode::StackPointer : StackSlots::FrameMode::FramePointer;

    // Tamanho total da frame: locais + shadow space (32) para calls internas.
    // Em frameless, nao ha push rbp, entao o frameSize deve ser 8 mod 16 para
    // manter rsp alinhado a 16 (apos call, rsp esta em 8 mod 16).
    const std::uint32_t frameSize =
        (static_cast<std::uint32_t>(slots.Used) + 32 + 15) & ~15u;
    g_FrameSize = static_cast<int>(frameSize);
    if (frameless && g_FrameSize % 16 == 0)
    {
        // Sem push rbp para desalinhar rsp em 8: compensar com 8 bytes.
        g_FrameSize += 8;
    }

    FILE* af = fopen("asmjit_debug.txt", "a");
    if (af) { fprintf(af, "AsmJit %s: frameless=%d Used=%u frameSize=%u g_FrameSize=%d numParams=%zu\n",
        function.Name.c_str(), frameless, slots.Used, frameSize, g_FrameSize, function.Parameters.size()); fclose(af); }

    if (frameless)
    {
        FILE* pf = fopen("asmjit_prologue.txt", "a");
        if (pf) { fprintf(pf, "PROLOGUE %s: sub rsp, %d\n", function.Name.c_str(), g_FrameSize); fclose(pf); }
        EMUX_ASM(e.Asm->sub(x86::rsp, imm(g_FrameSize)));
    }
    else
    {
        EMUX_ASM(e.Asm->push(x86::rbp));
        EMUX_ASM(e.Asm->mov(x86::rbp, x86::rsp));
        EMUX_ASM(e.Asm->sub(x86::rsp, imm(frameSize)));
    }

    if (function.Parameters.size() > function.Locals.size())
    {
        throw std::runtime_error("asmjit x64: parameters without a reserved local slot.");
    }

    static const x86::Gp paramRegs[4] = { x86::rcx, x86::rdx, x86::r8, x86::r9 };
    for (std::size_t i = 0; i < function.Parameters.size(); ++i)
    {
        const x86::Mem mem = Sized(
            frameless
                ? x86::ptr(x86::rsp, g_FrameSize + slots.GetLocal(function.Locals[i].Id))
                : x86::ptr(x86::rbp, slots.GetLocal(function.Locals[i].Id)),
            8);

        if (i < 4)
        {
            EMUX_ASM(e.Asm->mov(mem, paramRegs[i]));
            continue;
        }

        EMUX_ASM(e.Asm->mov(x86::rax,
            Sized(frameless
                ? x86::ptr(x86::rsp, g_FrameSize + 40 + 8 * (i - 4))
                : x86::ptr(x86::rbp, static_cast<std::int32_t>(48 + 8 * (i - 4))), 8)));
        EMUX_ASM(e.Asm->mov(mem, x86::rax));
    }

    for (const auto& block : function.Blocks)
    {
        if (!block) continue;

        EMUX_ASM(e.Asm->bind(blockLabels.at(block->Id)));

        for (const Exir::Instruction& inst : block->Instructions)
        {
            EmitInstruction(e, inst, slots);
        }

        EmitTerminator(e, block->Terminator, slots);
    }

    e.BlockLabels = nullptr;
}

bool IsPrivateDataLabel(const std::string& name)
{
    return name.rfind("__emux_str", 0) == 0 || name.rfind("__emux_c", 0) == 0;
}

// Modelo de objeto independente do formato. O mesmo resultado do lowering e
// escrito como COFF (gcc) ou ELF (libtcc), sem o backend conhecer o linker.
struct OutputRelocation
{
    std::uint32_t Offset = 0;
    std::string Symbol;
    std::uint8_t Width = 4; // 4 = rel32/PC32, 8 = abs64
};

struct OutputSymbol
{
    std::string Name;
    std::uint32_t Section = 0; // 1..4; 0 = indefinido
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
    if (name == ".text")
    {
        return 0x60500020;
    }
    if (name == ".data")
    {
        return 0xC0500040;
    }
    if (name == ".bss")
    {
        return 0xC0500080;
    }
    return 0x40500040; // .rdata
}

bool WriteCoffObject(
    const std::vector<OutputSection>& sections,
    const std::vector<OutputSymbol>& symbols,
    const std::filesystem::path& output,
    std::string& error
)
{
    CoffWriter writer;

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
            relocation.Type = sourceReloc.Width == 8
                ? CoffRelocationType::Absolute64
                : CoffRelocationType::Relative32;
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

bool WriteElfObject(
    const std::vector<OutputSection>& sections,
    const std::vector<OutputSymbol>& symbols,
    const std::filesystem::path& output,
    std::string& error
)
{
    ElfWriter writer;

    for (const OutputSection& source : sections)
    {
        ElfSection section;
        section.Name = source.Name;
        section.Data = source.Data;
        section.VirtualSize = source.VirtualSize;

        for (const OutputRelocation& sourceReloc : source.Relocations)
        {
            ElfRelocation relocation;
            relocation.Offset = sourceReloc.Offset;
            relocation.Symbol = sourceReloc.Symbol;
            relocation.Type = sourceReloc.Width == 8
                ? ElfRelocationType::Absolute64
                : ElfRelocationType::PcRelative32;
            section.Relocations.push_back(std::move(relocation));
        }

        writer.AddSection(std::move(section));
    }

    for (const OutputSymbol& source : symbols)
    {
        ElfSymbol symbol;
        symbol.Name = source.Name;
        symbol.Section = source.Section;
        symbol.Value = source.Value;
        symbol.IsFunction = source.IsFunction;
        symbol.IsExported = source.IsExported;
        writer.AddSymbol(std::move(symbol));
    }

    return writer.Write(output, error);
}

} // namespace

int AsmJitX64Generator::GenerateModule(
    const Exir::Ir& module,
    const std::filesystem::path& output
)
{
    try
    {
        CodeHolder code;
        if (code.init(Environment(Arch::kX64)) != Error::kOk)
        {
            throw std::runtime_error("could not initialize the AsmJit code holder.");
        }

        x86::Assembler assembler(&code);

        Section* text = code.text_section();
        Section* data = nullptr;
        Section* rdata = nullptr;
        Section* bss = nullptr;

        if (code.new_section(Out(data), ".data", SIZE_MAX,
                SectionFlags::kNone, 8) != Error::kOk ||
            code.new_section(Out(rdata), ".rdata", SIZE_MAX,
                SectionFlags::kNone, 8) != Error::kOk ||
            code.new_section(Out(bss), ".bss", SIZE_MAX,
                SectionFlags::kZeroInitialized, 8) != Error::kOk)
        {
            throw std::runtime_error("could not create the AsmJit data sections.");
        }

        ModuleNames names;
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
            EmitFunction(emitter, *function, functionOffsets);
        }

        std::uint32_t bssSize = 0;

        for (const Exir::Global& global : module.Globals)
        {
            if (global.IsConst)
            {
                EMUX_ASM(assembler.section(rdata));
                const std::uint32_t offset =
                    static_cast<std::uint32_t>(rdata->buffer_size());
                if (!global.InitialData.empty())
                {
                    EMUX_ASM(assembler.embed(global.InitialData.data(),
                        global.InitialData.size()));
                }
                else
                {
                    // Como no NASM, uma const sem inicializador ocupa um byte.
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
                const std::uint32_t offset =
                    static_cast<std::uint32_t>(data->buffer_size());
                EMUX_ASM(assembler.embed(global.InitialData.data(),
                    global.InitialData.size()));
                globalValues.emplace(global.Name, offset);
                globalSections.emplace(global.Name, 2);
                continue;
            }

            const std::uint32_t bits = global.Ty.IsValid()
                ? global.Ty.Bits
                : 32;
            std::uint32_t bytes = 8;
            if (global.Ty.IsBuffer() || bits > 64)
            {
                bytes = std::max<std::uint32_t>(1, global.Ty.GetByteSize());
            }
            else if (bits <= 8)
            {
                bytes = 1;
            }
            else if (bits <= 16)
            {
                bytes = 2;
            }
            else if (bits <= 32)
            {
                bytes = 4;
            }

            globalValues.emplace(global.Name, bssSize);
            globalSections.emplace(global.Name, 4);
            bssSize += bytes;
        }

        if (bssSize > 0)
        {
            bss->set_virtual_size(bssSize);
        }

        // Modelo de objeto independente do formato: o mesmo lowering alimenta
        // o COFF (linker gcc) e o ELF (libtcc).
        std::vector<OutputSection> sections(4);
        sections[0].Name = ".text";
        sections[1].Name = ".data";
        sections[2].Name = m_ObjectFormat == ObjectFormat::Elf ? ".rodata" : ".rdata";
        sections[3].Name = ".bss";
        sections[3].VirtualSize = bssSize;

        std::vector<OutputSymbol> symbols;

        for (const auto& function : module.Functions)
        {
            if (!function) continue;

            const auto offsetIt = functionOffsets.find(function->Name);
            if (offsetIt == functionOffsets.end())
            {
                continue;
            }

            OutputSymbol symbol;
            symbol.Name = function->Name;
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
                    if (alias == function->Name)
                    {
                        continue;
                    }

                    OutputSymbol aliasSymbol;
                    aliasSymbol.Name = alias;
                    aliasSymbol.Section = 1;
                    aliasSymbol.Value = offsetIt->second;
                    aliasSymbol.IsFunction = true;
                    aliasSymbol.IsExported = true;
                    symbols.push_back(std::move(aliasSymbol));
                }
            }
        }

        for (const Exir::Global& global : module.Globals)
        {
            const auto valueIt = globalValues.find(global.Name);
            const auto sectionIt = globalSections.find(global.Name);
            if (valueIt == globalValues.end() || sectionIt == globalSections.end())
            {
                continue;
            }

            const bool exported =
                global.IsExported && !IsPrivateDataLabel(global.Name);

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
                    if (alias == global.Name)
                    {
                        continue;
                    }

                    OutputSymbol aliasSymbol;
                    aliasSymbol.Name = alias;
                    aliasSymbol.Section = static_cast<std::uint32_t>(sectionIt->second);
                    aliasSymbol.Value = valueIt->second;
                    aliasSymbol.IsExported = true;
                    symbols.push_back(std::move(aliasSymbol));
                }
            }
        }

        // Relocacoes das referencias a simbolos externos/definidos.
        for (const auto& [name, label] : emitter.Externals)
        {
            const LabelEntry& entry = code.label_entry_of(label);
            for (const Fixup* fixup = entry.unresolved_fixups(); fixup != nullptr; fixup = fixup->next)
            {
                if (fixup->section_id != text->section_id())
                {
                    continue;
                }

                OutputRelocation relocation;
                relocation.Offset = static_cast<std::uint32_t>(fixup->offset);
                relocation.Symbol = name;
                relocation.Width = fixup->format.value_size() == 8 ? 8 : 4;
                sections[0].Relocations.push_back(std::move(relocation));
            }
        }

        // A ordem dos fixups segue o mapa de nomes (nao ordenado); o objeto
        // tem de sair identico entre builds, por isso ordena-se por offset.
        std::sort(
            sections[0].Relocations.begin(),
            sections[0].Relocations.end(),
            [](const OutputRelocation& lhs, const OutputRelocation& rhs)
            {
                return lhs.Offset < rhs.Offset;
            });

        // Os externos vivem num unordered_map; ordenar os nomes garante que a
        // tabela de simbolos sai identica entre builds e implementacoes.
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
            sections[0].Data.assign(
                text->buffer().data(),
                text->buffer().data() + text->buffer_size());
        }
        if (data->buffer_size() > 0)
        {
            sections[1].Data.assign(
                data->buffer().data(),
                data->buffer().data() + data->buffer_size());
        }
        if (rdata->buffer_size() > 0)
        {
            sections[2].Data.assign(
                rdata->buffer().data(),
                rdata->buffer().data() + rdata->buffer_size());
        }

        std::string error;
        const bool written = m_ObjectFormat == ObjectFormat::Elf
            ? WriteElfObject(sections, symbols, output, error)
            : WriteCoffObject(sections, symbols, output, error);
        if (!written)
        {
            throw std::runtime_error(error);
        }

        return 0;
    }
    catch (const std::exception& ex)
    {
        std::ofstream log(output.string() + ".log", std::ios::trunc);
        if (log)
        {
            log << "asmjit x64 backend: " << ex.what() << "\n";
        }
        return 1;
    }
}

int AsmJitX64Generator::Generate(std::string_view, const std::filesystem::path&)
{
    return 1;
}

} // namespace Emux
