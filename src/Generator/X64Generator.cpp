#include "Emux/Generator/X64Generator.hpp"
#include "Emux/Generator/NasmUtils.hpp"
#include "Emux/Lowering/LoweringContext.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

namespace
{

// As rotinas do runtime recebem enderecos, nunca valores: um imediato tem de
// ser materializado em memoria antes da chamada. Dois slots chegam porque o
// operando ja materializado nunca e reescrito dentro da mesma instrucao.
constexpr std::uint32_t kScratchIdBase = 0xF0000000u;
constexpr std::size_t kScratchCount = 2;

// Ponto fixo partilha o comportamento inteiro com sinal; float e um padrao de
// bits que nao se estende.
bool SignedLike(const Exir::Type& type)
{
    const Exir::Type repr = type.Representation();
    return repr.IsSigned() || repr.IsFixed();
}

// Acima de 8 bytes o valor nao cabe num slot: vive numa regiao de
// ceil(bytes/8) e so e tocado por 'lea' mais as rotinas multi-limb.
bool IsRegion(const Exir::Type& type)
{
    const Exir::Type repr = type.Representation();
    return repr.IsValid() && repr.GetByteSize() > 8;
}

std::uint32_t StorageBytes(const Exir::Type& type)
{
    const Exir::Type repr = type.Representation();
    if (!repr.IsValid())
    {
        return 8;
    }

    return std::max<std::uint32_t>(repr.GetByteSize(), 1);
}

std::uint32_t SlotBytes(const Exir::Type& type)
{
    const std::uint32_t bytes = StorageBytes(type);
    return bytes <= 8 ? 8 : ((bytes + 7) & ~7u);
}

// Larguras que uma instrucao x86 consegue ler/escrever e que um LOCK
// CMPXCHG consegue comparar sem partir o acesso em varios pedacos.
std::uint32_t AtomicBytes(const Exir::Type& type)
{
    if (!type.IsValid() || IsRegion(type))
    {
        throw std::runtime_error("Backend x64: tipo invalido ou largo demais para operacao atomica.");
    }

    const std::uint32_t bytes = StorageBytes(type);
    if (bytes != 1 && bytes != 2 && bytes != 4 && bytes != 8)
    {
        throw std::runtime_error(
            "Backend x64: largura atomica de " + std::to_string(bytes) +
            " bytes nao e suportada (use 1, 2, 4 ou 8)."
        );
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
    if (const std::shared_ptr<Exir::Type> pointee = inst.Operands[0].Ty.Pointee())
    {
        return *pointee;
    }

    throw std::runtime_error("Backend x64: tipo do valor atomico desconhecido.");
}

const char* OpName(Exir::OpCode op)
{
    switch (op)
    {
        case Exir::OpCode::Add: return "add";
        case Exir::OpCode::Sub: return "sub";
        case Exir::OpCode::Mul: return "mul";
        case Exir::OpCode::UDiv: return "udiv";
        case Exir::OpCode::SDiv: return "sdiv";
        case Exir::OpCode::URem: return "urem";
        case Exir::OpCode::SRem: return "srem";
        case Exir::OpCode::Shl: return "shl";
        case Exir::OpCode::LShr: return "lshr";
        case Exir::OpCode::AShr: return "ashr";
        case Exir::OpCode::Neg: return "neg";
        case Exir::OpCode::Not: return "not";
        case Exir::OpCode::Conv: return "conv";
        case Exir::OpCode::Trunc: return "trunc";
        case Exir::OpCode::SExt: return "sext";
        case Exir::OpCode::ZExt: return "zext";
        case Exir::OpCode::BitCast: return "bitcast";
        case Exir::OpCode::AtomicLoad: return "atomicload";
        case Exir::OpCode::AtomicStore: return "atomicstore";
        case Exir::OpCode::AtomicExchange: return "atomicexchange";
        case Exir::OpCode::AtomicCas: return "atomiccas";
        case Exir::OpCode::Fence: return "fence";
        default: return "?";
    }
}

std::string Hex64(std::uint64_t value)
{
    static constexpr char digits[] = "0123456789ABCDEF";

    std::string body(16, '0');
    for (int i = 15; i >= 0; --i)
    {
        body[static_cast<std::size_t>(i)] = digits[value & 0xFu];
        value >>= 4;
    }

    std::size_t start = 0;
    while (start + 1 < body.size() && body[start] == '0')
    {
        ++start;
    }

    return "0x" + body.substr(start);
}

// Padrao de 64 bits que um slot guarda para este tipo: sinal replicado nos
// inteiros assinados, zeros acima dos bytes de armazenamento no float.
std::uint64_t Canonicalize(std::uint64_t imm, const Exir::Type& type)
{
    const Exir::Type repr = type.Representation();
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

std::string RegName(std::string_view reg64, std::uint32_t bits)
{
    struct Register
    {
        const char* r64;
        const char* r32;
        const char* r16;
        const char* r8;
    };

    static const Register registers[] = {
        { "rax", "eax", "ax", "al" },
        { "rcx", "ecx", "cx", "cl" },
        { "rdx", "edx", "dx", "dl" },
        { "rbx", "ebx", "bx", "bl" },
        { "rsi", "esi", "si", "sil" },
        { "rdi", "edi", "di", "dil" },
        { "r8", "r8d", "r8w", "r8b" },
        { "r9", "r9d", "r9w", "r9b" },
        { "r10", "r10d", "r10w", "r10b" },
        { "r11", "r11d", "r11w", "r11b" }
    };

    for (const Register& reg : registers)
    {
        if (reg64 == reg.r64)
        {
            if (bits <= 8) return reg.r8;
            if (bits <= 16) return reg.r16;
            if (bits <= 32) return reg.r32;
            return reg.r64;
        }
    }

    return std::string(reg64);
}

// [rbp] ou [rsp] quando o deslocamento e zero: "[rbp + 0]" nao e valido.
std::string MemAt(int offset, int frameSize, StackSlots::FrameMode mode)
{
    if (mode == StackSlots::FrameMode::StackPointer)
    {
        const int rspOffset = frameSize + offset;
        if (rspOffset == 0) return "[rsp]";
        return rspOffset < 0
            ? "[rsp - " + std::to_string(-rspOffset) + "]"
            : "[rsp + " + std::to_string(rspOffset) + "]";
    }

    if (offset == 0)
    {
        return "[rbp]";
    }

    return offset < 0
        ? "[rbp - " + std::to_string(-offset) + "]"
        : "[rbp + " + std::to_string(offset) + "]";
}

std::string MemAt(StackSlots& slots, std::uint32_t id, std::uint32_t bytes, int frameSize)
{
    return MemAt(slots.AllocateTemp(id, static_cast<int>(bytes)), frameSize, slots.Mode);
}

std::string ScratchMemory(StackSlots& slots, std::size_t index, int frameSize)
{
    return MemAt(slots, kScratchIdBase + static_cast<std::uint32_t>(index), 8, frameSize);
}

std::string AddOffset(const std::string& mem, std::uint32_t extra)
{
    if (extra == 0)
    {
        return mem;
    }

    return mem.substr(0, mem.size() - 1) + " + " + std::to_string(extra) + "]";
}

void EmitImmediate(std::ostringstream& out, std::uint64_t imm, const char* reg)
{
    const std::int64_t signedValue = static_cast<std::int64_t>(imm);

    if (signedValue >= std::numeric_limits<std::int32_t>::min() &&
        signedValue <= std::numeric_limits<std::int32_t>::max())
    {
        out << "    mov " << reg << ", " << signedValue << "\n";
        return;
    }

    out << "    mov " << reg << ", " << Hex64(imm) << "\n";
}

// Pedacos de 8, 4, 2 ou 1 byte na ordem maxima que nao ultrapassa o valor,
// porque o x64 so le e escreve em larguras de registo.
void EmitExactLoad(std::ostringstream& out, const std::string& mem, std::uint32_t bytes, std::string_view reg)
{
    if (bytes >= 8)
    {
        out << "    mov " << reg << ", qword " << mem << "\n";
        return;
    }

    const std::string scratch = reg == "r11" ? "r10" : "r11";

    out << "    xor " << RegName(reg, 32) << ", " << RegName(reg, 32) << "\n";

    std::uint32_t offset = 0;
    while (bytes > 0)
    {
        const std::uint32_t chunk = bytes >= 4 ? 4 : bytes >= 2 ? 2 : 1;

        if (chunk == 4)
        {
            out << "    mov " << RegName(scratch, 32) << ", dword "
                << AddOffset(mem, offset) << "\n";
        }
        else
        {
            out << "    movzx " << RegName(scratch, 32) << ", "
                << NasmUtils::NasmSize(static_cast<int>(chunk * 8)) << " "
                << AddOffset(mem, offset) << "\n";
        }

        if (offset > 0)
        {
            out << "    shl " << scratch << ", " << (offset * 8) << "\n";
        }

        out << "    or " << reg << ", " << scratch << "\n";

        offset += chunk;
        bytes -= chunk;
    }
}

void EmitExactStore(std::ostringstream& out, const std::string& mem, std::uint32_t bytes, std::string_view reg)
{
    if (bytes == 0)
    {
        return;
    }

    if (bytes >= 8)
    {
        out << "    mov qword " << mem << ", " << reg << "\n";
        return;
    }

    const std::string scratch = reg == "r10" ? "r11" : "r10";
    bool shifted = false;
    std::uint32_t offset = 0;

    while (bytes > 0)
    {
        const std::uint32_t chunk = bytes >= 4 ? 4 : bytes >= 2 ? 2 : 1;
        const std::string source = shifted
            ? RegName(scratch, chunk * 8)
            : RegName(reg, chunk * 8);

        out << "    mov " << NasmUtils::NasmSize(static_cast<int>(chunk * 8)) << " "
            << AddOffset(mem, offset) << ", " << source << "\n";

        offset += chunk;
        bytes -= chunk;

        if (bytes > 0)
        {
            out << "    mov " << scratch << ", " << reg << "\n";
            out << "    shr " << scratch << ", " << (offset * 8) << "\n";
            shifted = true;
        }
    }
}

// Vaivem shl/sar (ou shl/shr) que deixa no registo apenas os Bits uteis. O
// float usa a variante que zera: e um padrao de bits, nunca se estende.
void EmitIsolate(std::ostringstream& out, std::string_view reg, const Exir::Type& type)
{
    const Exir::Type repr = type.Representation();
    if (!repr.IsValid() || repr.Bits == 0 || repr.Bits >= 64)
    {
        return;
    }

    const std::uint32_t shift = 64 - repr.Bits;
    out << "    shl " << reg << ", " << shift << "\n";
    out << (SignedLike(repr) ? "    sar " : "    shr ") << reg << ", " << shift << "\n";
}

// Leitura de uma memoria com a largura exacta do tipo: slots de locais (que o
// Store escreve pela mesma medida) e memoria apontada por um ponteiro.
void EmitTypedLoad(std::ostringstream& out, const std::string& mem, const Exir::Type& type, std::string_view reg)
{
    EmitExactLoad(out, mem, std::min<std::uint32_t>(StorageBytes(type), 8), reg);
    EmitIsolate(out, reg, type);
}

// Leitura do slot de 8 bytes de um temporario, sempre no padrao canonico.
void EmitSlotLoad(std::ostringstream& out, const std::string& mem, const Exir::Type& type, std::string_view reg)
{
    out << "    mov " << reg << ", qword " << mem << "\n";
    EmitIsolate(out, reg, type);
}

const char* ComparisonSetcc(Exir::OpCode op, bool isSigned)
{
    switch (op)
    {
        case Exir::OpCode::CmpEq: return "sete";
        case Exir::OpCode::CmpNe: return "setne";
        case Exir::OpCode::CmpSlt: case Exir::OpCode::CmpUlt: return isSigned ? "setl" : "setb";
        case Exir::OpCode::CmpSgt: case Exir::OpCode::CmpUgt: return isSigned ? "setg" : "seta";
        case Exir::OpCode::CmpSle: case Exir::OpCode::CmpUle: return isSigned ? "setle" : "setbe";
        case Exir::OpCode::CmpSge: case Exir::OpCode::CmpUge: return isSigned ? "setge" : "setae";
        default: return "sete";
    }
}

} // namespace

X64Generator::X64Generator()
    : NasmGeneratorBase(Architecture::X86_64)
{
}

std::string X64Generator::SlotMemory(StackSlots& slots, std::uint32_t id, std::uint32_t bytes)
{
    return MemAt(slots, id, bytes, m_FrameSize);
}

std::string X64Generator::ScratchMemory(StackSlots& slots, std::size_t index)
{
    return ::Emux::ScratchMemory(slots, index, m_FrameSize);
}

std::string X64Generator::NewLabel(std::string_view prefix)
{
    return ".L" + std::string(prefix) + "_" + std::to_string(m_LabelCounter++);
}

void X64Generator::EmitOperand(
    std::ostringstream& out,
    const Exir::Value& value,
    const Exir::Type& type,
    const char* reg,
    StackSlots& slots
)
{
    switch (value.Kind)
    {
        case Exir::ValueKind::Constant:
            EmitImmediate(out, Canonicalize(value.Imm, type), reg);
            return;

        case Exir::ValueKind::GlobalRef:
        case Exir::ValueKind::External:
            EmitTypedLoad(out, "[" + GlobalLabel(value) + "]", type, reg);
            return;

        case Exir::ValueKind::Temp:
            EmitSlotLoad(out, MemAt(slots.GetTemp(value.Id), m_FrameSize, slots.Mode), type, reg);
            return;

        case Exir::ValueKind::LocalSlot:
            EmitTypedLoad(out, MemAt(slots.GetLocal(value.Id), m_FrameSize, slots.Mode), type, reg);
            return;

        default:
            throw std::runtime_error(
                "Backend x64: operando sem leitura escalar para o tipo '" +
                type.ToString() + "'."
            );
    }
}

void X64Generator::EmitPointer(
    std::ostringstream& out,
    const Exir::Value& value,
    const char* reg,
    StackSlots& slots
)
{
    switch (value.Kind)
    {
        case Exir::ValueKind::Constant:
            EmitImmediate(out, value.Imm, reg);
            return;

        case Exir::ValueKind::GlobalRef:
        case Exir::ValueKind::External:
            out << "    lea " << reg << ", [" << GlobalLabel(value) << "]\n";
            return;

        case Exir::ValueKind::Temp:
            out << "    mov " << reg << ", qword " << MemAt(slots.GetTemp(value.Id), m_FrameSize, slots.Mode) << "\n";
            return;

        case Exir::ValueKind::LocalSlot:
            out << "    mov " << reg << ", qword " << MemAt(slots.GetLocal(value.Id), m_FrameSize, slots.Mode) << "\n";
            return;

        case Exir::ValueKind::BlockRef:
            out << "    lea " << reg << ", [.bb_" << value.Id << "]\n";
            return;

        default:
            throw std::runtime_error("Backend x64: ponteiro a partir de um operando vazio.");
    }
}

void X64Generator::EmitOperandAddress(
    std::ostringstream& out,
    const Exir::Value& value,
    StackSlots& slots,
    const char* reg,
    std::size_t scratchIndex
)
{
    switch (value.Kind)
    {
        case Exir::ValueKind::GlobalRef:
        case Exir::ValueKind::External:
            out << "    lea " << reg << ", [" << GlobalLabel(value) << "]\n";
            return;

        case Exir::ValueKind::Temp:
            out << "    lea " << reg << ", " << MemAt(slots.GetTemp(value.Id), m_FrameSize, slots.Mode) << "\n";
            return;

        case Exir::ValueKind::LocalSlot:
            out << "    lea " << reg << ", " << MemAt(slots.GetLocal(value.Id), m_FrameSize, slots.Mode) << "\n";
            return;

        case Exir::ValueKind::Constant:
        {
            if (StorageBytes(value.Ty) > 8)
            {
                throw std::runtime_error(
                    "Backend x64: constante larga sem blob de dados; o lowering "
                    "deve internala na .rdata."
                );
            }

            const std::string scratch = ScratchMemory(slots, scratchIndex);
            EmitImmediate(out, Canonicalize(value.Imm, value.Ty), "r11");
            out << "    mov qword " << scratch << ", r11\n";
            out << "    lea " << reg << ", " << scratch << "\n";
            return;
        }

        default:
            throw std::runtime_error("Backend x64: endereco de um operando sem storage.");
    }
}

// ---------------------------------------------------------------------------
// Pre-alocacao de temporarios
// ---------------------------------------------------------------------------

static bool IsResultProducer(Exir::OpCode op)
{
    return op != Exir::OpCode::Store
        && op != Exir::OpCode::AtomicStore
        && op != Exir::OpCode::Memcpy
        && op != Exir::OpCode::Memset;
}

static bool IsTerminator(Exir::OpCode op)
{
    return op == Exir::OpCode::Br
        || op == Exir::OpCode::CBr
        || op == Exir::OpCode::Ret;
}

static void PreAllocateTemps(StackSlots& slots, const Exir::Function& function)
{
    PreAllocateTempsWithReuse(
        slots,
        function,
        [](const Exir::Instruction& inst) {
            return IsResultProducer(inst.Op) && !IsTerminator(inst.Op);
        },
        [](const Exir::Type& ty) { return SlotBytes(ty); }
    );
}

// ---------------------------------------------------------------------------
// Funcao
// ---------------------------------------------------------------------------

void X64Generator::EmitFunction(std::ostringstream& text, const Exir::Function& function)
{
    m_CurrentFunction = &function;
    m_LabelCounter = 0;

    StackSlots slots;
    const auto liveLocals = CollectReferencedLocalIds(function);
    for (const Exir::LocalSlot& local : function.Locals)
    {
        if (liveLocals.contains(local.Id))
        {
            slots.AllocateLocal(local.Id, static_cast<int>(local.AllocBytes()));
        }
    }

    for (std::size_t i = 0; i < kScratchCount; ++i)
    {
        ScratchMemory(slots, i);
    }

    // Pre-alocar todos os temporarios de todos os blocos para garantir que
    // blocos inseridos por inlining (que podem aparecer em qualquer ordem)
    // tenham os seus slots disponiveis antes da emissao.
    PreAllocateTemps(slots, function);

    // Modo frameless quando [[noframe]] esta ativo e nao ha parametros
    // empilhados (6+ no SysV, 5+ no Win64): paramentros 6+ sao lidos acima do
    // endereco de retorno, o que exige saber o rsp do chamador - nao suportado
    // sem salvar rsp num registrador. Nesses casos usamos frame pointer.
    const bool isSysV = function.Convention == Abi::SysV ||
        (function.Convention == Abi::Cdecl && m_ObjectFormat == ObjectFormat::Elf);
    const int sysvParamRegCount = 6;
    const int win64ParamRegCount = 4;
    const int maxParamRegs = isSysV ? sysvParamRegCount : win64ParamRegCount;
    const bool frameless = function.IsNoFrame &&
        !function.HasDynamicAlloca &&
        function.Parameters.size() <= static_cast<std::size_t>(maxParamRegs);
    slots.Mode = frameless ? StackSlots::FrameMode::StackPointer : StackSlots::FrameMode::FramePointer;

    // Tamanho total da frame: locais + shadow space (32) apenas para Win64.
    // No SysV nao ha shadow space; apenas alinhamento de 16 bytes.
    const std::uint32_t shadowBytes = isSysV ? 0u : 32u;
    const std::uint32_t frameSize =
        (static_cast<std::uint32_t>(slots.Used) + shadowBytes + 15) & ~15u;
    m_FrameSize = static_cast<int>(frameSize);
    if (frameless && m_FrameSize % 16 == 0)
    {
        // Sem push rbp para desalinhar rsp em 8: compensar com 8 bytes.
        m_FrameSize += 8;
    }

    text << function.Name << ":\n";
    if (frameless)
    {
        text << "    sub rsp, " << m_FrameSize << "\n";
    }
    else
    {
        text << "    push rbp\n";
        text << "    mov rbp, rsp\n";
        text << "    sub rsp, " << m_FrameSize << "\n";
    }

    std::ostringstream body;
    for (const std::unique_ptr<Exir::BasicBlock>& block : function.Blocks)
    {
        if (!block)
        {
            continue;
        }

        body << ".bb_" << block->Id << ":\n";
        for (const Exir::Instruction& inst : block->Instructions)
        {
            EmitInstruction(body, inst, slots);
        }

        EmitTerminator(body, block->Terminator, slots);
    }

    if (function.Parameters.size() > function.Locals.size())
    {
        throw std::runtime_error("Backend x64: parametros sem slot local reservado.");
    }

    // Os parametros partilham o espaco dos locais. Em SysV os primeiros seis
    // inteiros vao em rdi, rsi, rdx, rcx, r8, r9; no Win64 os primeiros quatro
    // vao em rcx, rdx, r8, r9. Os restantes ja estao acima do retorno.
    static const char* const sysvParamRegs[6] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };
    static const char* const win64ParamRegs[4] = { "rcx", "rdx", "r8", "r9" };
    const char* const* paramRegs = isSysV ? sysvParamRegs : win64ParamRegs;
    const int paramRegCount = isSysV ? sysvParamRegCount : win64ParamRegCount;
    for (std::size_t i = 0; i < function.Parameters.size(); ++i)
    {
        const std::string mem = MemAt(slots.GetLocal(function.Locals[i].Id), m_FrameSize, slots.Mode);

        if (i < static_cast<std::size_t>(paramRegCount))
        {
            text << "    mov qword " << mem << ", " << paramRegs[i] << "\n";
            continue;
        }

        // Argumentos empilhados: acima do endereco de retorno (8), do
        // push rbp (8, quando nao frameless) e do shadow space de 32 bytes
        // exigido pelo Win64.
        const std::uint32_t shadowArgBytes = isSysV ? 0u : 32u;
        const std::uint32_t stackOffset = (frameless ? 8u : 16u) +
            shadowArgBytes + 8u * static_cast<std::uint32_t>(i - paramRegCount);
        const std::string baseReg = frameless ? "rsp" : "rbp";
        text << "    mov rax, [" << baseReg << " + " << stackOffset << "]\n";
        text << "    mov qword " << mem << ", rax\n";
    }

    text << body.str();
}

// ---------------------------------------------------------------------------
// Instrucoes
// ---------------------------------------------------------------------------

void X64Generator::EmitInstruction(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    switch (inst.Op)
    {
        case Exir::OpCode::Trap:
            // UD2 aborta com SIGILL/illegal instruction, como um trap explicito.
            out << "    ud2\n";
            return;

        case Exir::OpCode::Addr:
        {
            const Exir::Value& base = inst.Operands[0];
            const std::string mem = SlotMemory(slots, inst.DstId, 8);

            // Endereco de funcao por simbolo: 'lea rax, [simbolo]'.
            // Operando vazio (None) com Extra->Text contendo o simbolo.
            if (base.Kind == Exir::ValueKind::None &&
                inst.Extra && !inst.Extra->Text.empty())
            {
                std::string symbol =
                    LoweringContext::ReplaceDoublePoints(inst.Extra->Text);
                out << "    lea rax, [" << GlobalSymbol(symbol) << "]\n";
                out << "    mov qword " << mem << ", rax\n";
                return;
            }

            if (base.Kind == Exir::ValueKind::GlobalRef ||
                base.Kind == Exir::ValueKind::External)
            {
                out << "    lea rax, [" << GlobalLabel(base) << "]\n";
            }
            else if (base.Kind == Exir::ValueKind::LocalSlot)
            {
                out << "    lea rax, " << MemAt(slots.GetLocal(base.Id), m_FrameSize, slots.Mode) << "\n";
            }
            else if (base.Kind == Exir::ValueKind::Temp)
            {
                out << "    lea rax, " << MemAt(slots.GetTemp(base.Id), m_FrameSize, slots.Mode) << "\n";
            }
            else
            {
                throw std::runtime_error("Backend x64: addr de um operando sem storage.");
            }

            out << "    mov qword " << mem << ", rax\n";
            return;
        }

        case Exir::OpCode::Alloca:
        {
            const bool isSysV = m_CurrentFunction &&
                (m_CurrentFunction->Convention == Abi::SysV ||
                 (m_CurrentFunction->Convention == Abi::Cdecl &&
                  m_ObjectFormat == ObjectFormat::Elf));
            EmitOperand(out, inst.Operands[0], inst.Operands[0].Ty, "rax", slots);
            out << "    add rax, 15\n";
            out << "    and rax, -16\n";
            if (!isSysV)
            {
                // Reserva 32 bytes de shadow space abaixo da VLA para que calls
                // subsequentes em Win64 nao sobrescrevam o inicio do buffer.
                out << "    add rax, 32\n";
            }
            out << "    sub rsp, rax\n";
            if (isSysV)
            {
                out << "    mov rax, rsp\n";
            }
            else
            {
                out << "    lea rax, [rsp + 32]\n";
            }
            out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
            return;
        }

        case Exir::OpCode::Gep:
        {
            // base + index * elementSize. O indice conta elementos e pode ser
            // negativo em complemento para dois; a escala vem do operando 2.
            EmitPointer(out, inst.Operands[0], "rax", slots);
            EmitOperand(out, inst.Operands[1], inst.Operands[1].Ty, "rcx", slots);

            if (inst.Operands[2].Kind == Exir::ValueKind::Constant)
            {
                const std::uint64_t scale = inst.Operands[2].Imm;
                if (scale != 1)
                {
                    out << "    imul rcx, rcx, " << scale << "\n";
                }
            }
            else
            {
                const Exir::Type scaleTy = inst.Operands[2].Ty.IsValid()
                    ? inst.Operands[2].Ty
                    : Exir::Type::MakeUnsigned(64);
                EmitOperand(out, inst.Operands[2], scaleTy, "rdx", slots);
                out << "    imul rcx, rdx\n";
            }
            out << "    add rax, rcx\n";
            out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
            return;
        }

        case Exir::OpCode::Load:
        {
            const Exir::Type& type = inst.ResultTy;
            EmitPointer(out, inst.Operands[0], "rsi", slots);

            if (IsRegion(type))
            {
                EmitWideCopy(out, inst.Operands[0], inst.DstId, StorageBytes(type), slots, true);
                return;
            }

            EmitTypedLoad(out, "[rsi]", type, "rax");
            out << "    mov qword " << SlotMemory(slots, inst.DstId, StorageBytes(type)) << ", rax\n";
            return;
        }

        case Exir::OpCode::Store:
        {
            const Exir::Type& type = inst.ResultTy;
            const Exir::Value& value = inst.Operands[0];

            if (IsRegion(type))
            {
                // A regiao de destino pode ser mais larga que o valor (um i72
                // guardado num i128): os bytes que faltam recebem a extensao de
                // sinal da origem, nunca o lixo do slot.
                const std::uint32_t dstBytes = StorageBytes(type);

                std::uint32_t filled = 8;
                if (IsRegion(value.Ty))
                {
                    const std::uint32_t srcBytes = StorageBytes(value.Ty);

                    // A morada da origem vem primeiro: para constantes largas
                    // ela usa r11 como scratch e destruiria o destino.
                    EmitOperandAddress(out, value, slots, "r10", 0);
                    EmitPointer(out, inst.Operands[1], "r11", slots);
                    out << "    mov rcx, r11\n";
                    out << "    mov rdx, r10\n";
                    out << "    mov r8d, " << std::min(srcBytes, dstBytes) << "\n";
                    out << "    call " << GetRuntimeFunctionName("__emux_wcopy") << "\n";

                    if (srcBytes >= dstBytes)
                    {
                        return;
                    }

                    // r10/r11 sao volateis: a chamada anterior destruiu-os.
                    // Recalcular depois da chamada mantem as moradas certas
                    // para o byte de sinal e para o loop de preenchimento.
                    EmitOperandAddress(out, value, slots, "r10", 0);
                    EmitPointer(out, inst.Operands[1], "r11", slots);
                    out << "    movzx eax, byte [r10+" << (srcBytes - 1) << "]\n";
                    out << (SignedLike(value.Ty) ? "    sar al, 7\n" : "    xor eax, eax\n");
                    filled = srcBytes;
                }
                else
                {
                    EmitOperand(out, value, value.Ty, "rax", slots);
                    EmitPointer(out, inst.Operands[1], "r11", slots);
                    out << "    mov qword [r11], rax\n";
                    out << "    mov rdx, rax\n";
                    out << (SignedLike(value.Ty) ? "    sar rdx, 63\n" : "    xor edx, edx\n");
                    out << "    mov rax, rdx\n";
                }

                const std::string loop = NewLabel("wstore");
                const std::string done = NewLabel("wstored");

                out << "    mov ecx, " << filled << "\n";
                out << loop << ":\n";
                out << "    cmp ecx, " << dstBytes << "\n";
                out << "    jae " << done << "\n";
                out << "    mov [r11+rcx], al\n";
                out << "    inc ecx\n";
                out << "    jmp " << loop << "\n";
                out << done << ":\n";
                return;
            }

            EmitOperand(out, inst.Operands[0], type, "rax", slots);
            EmitPointer(out, inst.Operands[1], "rdx", slots);
            EmitExactStore(out, "[rdx]", StorageBytes(type), "rax");
            return;
        }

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
            EmitArithmetic(out, inst, slots);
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
            EmitCompare(out, inst, slots);
            return;

        case Exir::OpCode::Neg:
        case Exir::OpCode::Not:
            EmitUnary(out, inst, slots);
            return;

        case Exir::OpCode::Conv:
            EmitConv(out, inst, slots);
            return;

        case Exir::OpCode::Trunc:
        case Exir::OpCode::ZExt:
        case Exir::OpCode::SExt:
        case Exir::OpCode::BitCast:
            EmitCast(out, inst, slots);
            return;

        case Exir::OpCode::Call:
        {
            const bool isSysV = (inst.Extra && inst.Extra->CallConv == Abi::SysV) ||
                ((!inst.Extra || inst.Extra->CallConv == Abi::Cdecl) &&
                 m_ObjectFormat == ObjectFormat::Elf);
            static const char* const sysvArgRegs[6] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };
            static const char* const win64ArgRegs[4] = { "rcx", "rdx", "r8", "r9" };
            const char* const* argRegs = isSysV ? sysvArgRegs : win64ArgRegs;
            const int argRegCount = isSysV ? 6 : 4;

            if (!inst.Extra || inst.Extra->Text.empty())
            {
                throw std::runtime_error("Backend x64: call sem simbolo de destino.");
            }

            // A conversao de cada argumento ja e IR explicita ('conv'), emitida
            // pelo lowering a partir da assinatura do callee. O backend limita-se
            // a carregar os valores finais para os registos/stack.
            const std::vector<Exir::Value>& coerced = inst.Extra->Arguments;

            const std::size_t count = coerced.size();
            const std::size_t stackCount = count > static_cast<std::size_t>(argRegCount)
                ? count - static_cast<std::size_t>(argRegCount)
                : 0;

            // No SysV nao ha shadow space; apenas alinhamento de 16 bytes.
            // No Win64: 32 bytes de shadow space + argumentos na pilha.
            const std::uint32_t shadowBytes = isSysV ? 0u : 32u;
            const std::uint32_t reserved =
                (shadowBytes + static_cast<std::uint32_t>(stackCount) * 8 + 15) & ~15u;

            const bool callerIsSysV = m_CurrentFunction &&
                (m_CurrentFunction->Convention == Abi::SysV ||
                 (m_CurrentFunction->Convention == Abi::Cdecl &&
                  m_ObjectFormat == ObjectFormat::Elf));
            const bool needStackAlloc = stackCount > 0 || (callerIsSysV && !isSysV);
            if (needStackAlloc)
            {
                out << "    sub rsp, " << reserved << "\n";
            }

            const bool isVariadic = inst.Extra->IsVariadic;
            std::uint8_t sysvXmmUsed = 0;

            for (std::size_t i = 0; i < count; ++i)
            {
                const Exir::Value& argument = coerced[i];
                const Exir::Type& type = argument.Ty;

                if (IsRegion(type))
                {
                    throw std::runtime_error(
                        "Backend x64: argumento de mais de 64 bits em chamada: '" +
                        type.ToString() + "'."
                    );
                }

                if (i < static_cast<std::size_t>(argRegCount))
                {
                    EmitOperand(out, argument, type, argRegs[i], slots);
                    if (isVariadic && type.IsFloat())
                    {
                        if (!isSysV)
                        {
                            // Win64 variadico: float/double precisa estar em GP e XMM.
                            out << "    movq xmm" << i << ", " << argRegs[i] << "\n";
                        }
                        else if (sysvXmmUsed < 8)
                        {
                            ++sysvXmmUsed;
                        }
                    }
                    continue;
                }

                // Argumentos na pilha: em SysV começam em [rsp]; em Win64
                // depois do shadow space (32 bytes). rsp ja foi baixado acima.
                const std::uint32_t stackOffset = shadowBytes +
                    static_cast<std::uint32_t>(8 * (i - argRegCount));
                EmitOperand(out, argument, type, "rax", slots);
                out << "    mov qword [rsp + " << stackOffset << "], rax\n";
            }

            if (isVariadic && isSysV)
            {
                // System V AMD64 variadico: AL indica o numero de registradores XMM usados.
                out << "    mov eax, " << static_cast<unsigned>(sysvXmmUsed) << "\n";
            }

            out << "    call " << inst.Extra->Text << "\n";

            if (needStackAlloc)
            {
                out << "    add rsp, " << reserved << "\n";
            }

            if (inst.ResultTy.IsValid() && !inst.ResultTy.IsVoid())
            {
                if (IsRegion(inst.ResultTy))
                {
                    throw std::runtime_error(
                        "Backend x64: retorno de mais de 64 bits: '" +
                        inst.ResultTy.ToString() + "'."
                    );
                }

                out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
                EmitNormalizeSlot(out, inst.DstId, inst.ResultTy, slots);
            }
            return;
        }

        case Exir::OpCode::CallPtr:
        {
            const bool isSysV = (inst.Extra && inst.Extra->CallConv == Abi::SysV) ||
                ((!inst.Extra || inst.Extra->CallConv == Abi::Cdecl) &&
                 m_ObjectFormat == ObjectFormat::Elf);
            static const char* const sysvArgRegs[6] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };
            static const char* const win64ArgRegs[4] = { "rcx", "rdx", "r8", "r9" };
            const char* const* argRegs = isSysV ? sysvArgRegs : win64ArgRegs;
            const int argRegCount = isSysV ? 6 : 4;

            if (!inst.Extra)
            {
                throw std::runtime_error("Backend x64: callptr sem argumentos.");
            }

            const std::vector<Exir::Value>& coerced = inst.Extra->Arguments;

            const std::size_t count = coerced.size();
            const std::size_t stackCount = count > static_cast<std::size_t>(argRegCount)
                ? count - static_cast<std::size_t>(argRegCount)
                : 0;

            // No SysV nao ha shadow space; apenas alinhamento de 16 bytes.
            // No Win64: 32 bytes de shadow space + argumentos na pilha.
            const std::uint32_t shadowBytes = isSysV ? 0u : 32u;
            const std::uint32_t reserved =
                (shadowBytes + static_cast<std::uint32_t>(stackCount) * 8 + 15) & ~15u;

            const bool callerIsSysV = m_CurrentFunction &&
                (m_CurrentFunction->Convention == Abi::SysV ||
                 (m_CurrentFunction->Convention == Abi::Cdecl &&
                  m_ObjectFormat == ObjectFormat::Elf));
            const bool needStackAlloc = stackCount > 0 || (callerIsSysV && !isSysV);
            if (needStackAlloc)
            {
                out << "    sub rsp, " << reserved << "\n";
            }

            for (std::size_t i = 0; i < count; ++i)
            {
                const Exir::Value& argument = coerced[i];
                const Exir::Type& type = argument.Ty;

                if (IsRegion(type))
                {
                    throw std::runtime_error(
                        "Backend x64: argumento de mais de 64 bits em chamada: '" +
                        type.ToString() + "'."
                    );
                }

                if (i < static_cast<std::size_t>(argRegCount))
                {
                    EmitOperand(out, argument, type, argRegs[i], slots);
                    continue;
                }

                const std::uint32_t stackOffset = shadowBytes +
                    static_cast<std::uint32_t>(8 * (i - argRegCount));
                EmitOperand(out, argument, type, "rax", slots);
                out << "    mov qword [rsp + " << stackOffset << "], rax\n";
            }

            // Carrega o ponteiro da funcao num registo caller-saved livre e
            // chama indiretamente. r10 e r11 sao caller-saved tanto em SysV
            // quanto em Win64.
            EmitPointer(out, inst.Operands[0], "r11", slots);
            out << "    call r11\n";

            if (needStackAlloc)
            {
                out << "    add rsp, " << reserved << "\n";
            }

            if (inst.ResultTy.IsValid() && !inst.ResultTy.IsVoid())
            {
                if (IsRegion(inst.ResultTy))
                {
                    throw std::runtime_error(
                        "Backend x64: retorno de mais de 64 bits: '" +
                        inst.ResultTy.ToString() + "'."
                    );
                }

                out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
                EmitNormalizeSlot(out, inst.DstId, inst.ResultTy, slots);
            }
            return;
        }

        case Exir::OpCode::Memcpy:
        case Exir::OpCode::Memset:
        {
            // rep movsb/stosb usa rsi e rdi, callee-saved no Win64.
            out << "    push rsi\n";
            out << "    push rdi\n";
            EmitPointer(out, inst.Operands[0], "rdi", slots);

            if (inst.Op == Exir::OpCode::Memcpy)
            {
                EmitPointer(out, inst.Operands[1], "rsi", slots);
            }
            else if (inst.Operands[1].Kind == Exir::ValueKind::Constant)
            {
                out << "    mov al, " << (inst.Operands[1].Imm & 0xFF) << "\n";
            }
            else
            {
                const Exir::Type valTy = inst.Operands[1].Ty.IsValid()
                    ? inst.Operands[1].Ty
                    : Exir::Type::MakeUnsigned(8);
                EmitOperand(out, inst.Operands[1], valTy, "rax", slots);
            }

            if (inst.Operands[2].Kind == Exir::ValueKind::Constant)
            {
                out << "    mov rcx, " << inst.Operands[2].Imm << "\n";
            }
            else
            {
                const Exir::Type sizeTy = inst.Operands[2].Ty.IsValid()
                    ? inst.Operands[2].Ty
                    : Exir::Type::MakeUnsigned(64);
                EmitOperand(out, inst.Operands[2], sizeTy, "rcx", slots);
            }
            out << "    rep " << (inst.Op == Exir::OpCode::Memcpy ? "movsb" : "stosb") << "\n";
            out << "    pop rdi\n";
            out << "    pop rsi\n";
            return;
        }

        case Exir::OpCode::Memcmp:
        {
            const std::string eq = NewLabel("cmpmem_eq");
            const std::string end = NewLabel("cmpmem_end");

            out << "    push rsi\n";
            out << "    push rdi\n";
            EmitPointer(out, inst.Operands[0], "rsi", slots);
            EmitPointer(out, inst.Operands[1], "rdi", slots);
            if (inst.Operands[2].Kind == Exir::ValueKind::Constant)
            {
                out << "    mov rcx, " << inst.Operands[2].Imm << "\n";
            }
            else
            {
                const Exir::Type sizeTy = inst.Operands[2].Ty.IsValid()
                    ? inst.Operands[2].Ty
                    : Exir::Type::MakeUnsigned(64);
                EmitOperand(out, inst.Operands[2], sizeTy, "rcx", slots);
            }
            out << "    test rcx, rcx\n";
            out << "    je " << eq << "\n";
            out << "    repe cmpsb\n";
            out << "    je " << eq << "\n";
            // repe para no primeiro par de bytes diferentes: CF diz se o
            // primeiro bloco e o menor.
            out << "    mov eax, 1\n";
            out << "    mov edx, -1\n";
            out << "    cmovc eax, edx\n";
            out << "    jmp " << end << "\n";
            out << eq << ":\n";
            out << "    xor eax, eax\n";
            out << end << ":\n";
            out << "    movsxd rax, eax\n";
            out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
            out << "    pop rdi\n";
            out << "    pop rsi\n";
            return;
        }

        case Exir::OpCode::AtomicLoad:
            EmitAtomicLoad(out, inst, slots);
            return;

        case Exir::OpCode::AtomicStore:
            EmitAtomicStore(out, inst, slots);
            return;

        case Exir::OpCode::AtomicExchange:
            EmitAtomicExchange(out, inst, slots);
            return;

        case Exir::OpCode::AtomicCas:
            EmitAtomicCas(out, inst, slots);
            return;

        case Exir::OpCode::Fence:
            out << "    mfence\n";
            return;

        case Exir::OpCode::Select:
        {
            const Exir::Type& type = inst.ResultTy;
            const Exir::Type condType = inst.Operands[0].Ty.IsValid()
                ? inst.Operands[0].Ty
                : Exir::Type::MakeUnsigned(8);
            if (IsRegion(type))
            {
                const std::string useFalse = NewLabel("sel_false");
                const std::string done = NewLabel("sel_done");
                EmitOperand(out, inst.Operands[0], condType, "rdx", slots);
                out << "    test rdx, rdx\n";
                out << "    je " << useFalse << "\n";
                EmitWideCopy(out, inst.Operands[1], inst.DstId, StorageBytes(type), slots, false);
                out << "    jmp " << done << "\n";
                out << useFalse << ":\n";
                EmitWideCopy(out, inst.Operands[2], inst.DstId, StorageBytes(type), slots, false);
                out << done << ":\n";
                return;
            }
            EmitOperand(out, inst.Operands[0], condType, "rdx", slots);
            EmitOperand(out, inst.Operands[1], type, "rax", slots);
            EmitOperand(out, inst.Operands[2], type, "rcx", slots);
            out << "    test rdx, rdx\n";
            out << "    cmovne rax, rcx\n";
            out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
            EmitNormalizeSlot(out, inst.DstId, type, slots);
            return;
        }

        default:
            throw std::runtime_error(
                std::string("Backend x64: opcode sem baixagem (") + OpName(inst.Op) + ")."
            );
    }
}

// ---------------------------------------------------------------------------
// Operacoes atomicas
// ---------------------------------------------------------------------------

void X64Generator::EmitAtomicLoad(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type& type = inst.ResultTy;
    AtomicBytes(type);

    // Uma leitura alinhada de 1/2/4/8 bytes e atomica no x86-64; o LOCK so
    // existe para read-modify-write e o 'mov' nao o aceita.
    EmitPointer(out, inst.Operands[0], "rsi", slots);
    EmitTypedLoad(out, "[rsi]", type, "rax");
    out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
}

void X64Generator::EmitAtomicStore(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type& type = inst.ResultTy;
    const std::uint32_t bytes = AtomicBytes(type);

    // Escrita exacta numa unica instrucao; sem LOCK (LOCK MOV e #UD).
    EmitOperand(out, inst.Operands[0], type, "rax", slots);
    EmitPointer(out, inst.Operands[1], "rdx", slots);
    EmitExactStore(out, "[rdx]", bytes, "rax");
}

void X64Generator::EmitAtomicExchange(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type type = inst.ResultTy;
    const std::uint32_t bytes = AtomicBytes(type);

    // XCHG mem, reg e implicitamente atomico (asserta LOCK#); o registo
    // recebe o valor antigo da memoria.
    EmitPointer(out, inst.Operands[0], "rdx", slots);
    EmitOperand(out, inst.Operands[1], type, "rax", slots);
    const std::string swapReg = RegName("rax", bytes * 8);
    out << "    xchg " << NasmUtils::NasmSize(static_cast<int>(bytes * 8))
        << " [rdx], " << swapReg << "\n";
    EmitIsolate(out, "rax", type);
    out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
}

void X64Generator::EmitAtomicCas(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type valueType = AtomicValueType(inst);
    const std::uint32_t bytes = AtomicBytes(valueType);

    // CMPXCHG compara o acumulador (AL/AX/EAX/RAX) com a memoria e grava o
    // valor novo no segundo registo, com a mesma largura.
    EmitPointer(out, inst.Operands[0], "rsi", slots);
    EmitOperand(out, inst.Operands[1], valueType, "rax", slots);
    EmitOperand(out, inst.Operands[2], valueType, "rcx", slots);

    const std::string desired = RegName("rcx", bytes * 8);
    out << "    lock cmpxchg " << NasmUtils::NasmSize(static_cast<int>(bytes * 8))
        << " [rsi], " << desired << "\n";
    out << "    setz al\n";
    out << "    movzx eax, al\n";
    out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
}

// ---------------------------------------------------------------------------
// Aritmetica
// ---------------------------------------------------------------------------

void X64Generator::EmitArithmetic(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type& type = inst.ResultTy;
    const Exir::Value& left = inst.Operands[0];
    const Exir::Value& right = inst.Operands[1];

    // Float nao nativo, regioes largas e as restantes contas em ponto fixo sao
    // baixadas para o runtime antes do otimizador (NonNativeLowering).
    // f32/f64 IEEE-754 seguem pelo caminho nativo SSE2.
    const auto isNativeSseFloat = [](const Exir::Type& t) -> bool
    {
        const Exir::Type repr = t.Representation();
        if (!repr.IsFloat())
        {
            return false;
        }
        const std::uint32_t expBits = repr.FloatExponentBits();
        return (repr.Bits == 32 && expBits == 8) ||
            (repr.Bits == 64 && expBits == 11);
    };

    if (isNativeSseFloat(type))
    {
        const bool isF64 = type.Representation().Bits == 64;
        const char* op = nullptr;
        switch (inst.Op)
        {
            case Exir::OpCode::Add: op = isF64 ? "addsd" : "addss"; break;
            case Exir::OpCode::Sub: op = isF64 ? "subsd" : "subss"; break;
            case Exir::OpCode::Mul: op = isF64 ? "mulsd" : "mulss"; break;
            case Exir::OpCode::UDiv:
            case Exir::OpCode::SDiv: op = isF64 ? "divsd" : "divss"; break;
            default:
                throw std::runtime_error(
                    std::string("Backend x64: aritmetica float nao suportada (") +
                    OpName(inst.Op) + ")."
                );
        }

        EmitOperand(out, left, type, "rax", slots);
        EmitOperand(out, right, type, "rcx", slots);
        if (isF64)
        {
            out << "    movq xmm0, rax\n";
            out << "    movq xmm1, rcx\n";
            out << "    " << op << " xmm0, xmm1\n";
            out << "    movq rax, xmm0\n";
        }
        else
        {
            out << "    movd xmm0, eax\n";
            out << "    movd xmm1, ecx\n";
            out << "    " << op << " xmm0, xmm1\n";
            out << "    movd eax, xmm0\n";
        }
        out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
        return;
    }

    if (type.IsFloat() || IsRegion(type) || type.IsFixed())
    {
        const bool fixedAddSub = type.IsFixed() && !IsRegion(type) &&
            (inst.Op == Exir::OpCode::Add || inst.Op == Exir::OpCode::Sub);

        if (!fixedAddSub)
        {
            throw std::runtime_error(
                std::string("Backend x64: operacao nao nativa chegou ao gerador (") +
                OpName(inst.Op) + ")."
            );
        }

        EmitOperand(out, left, type, "rax", slots);
        EmitOperand(out, right, type, "rcx", slots);
        out << "    " << (inst.Op == Exir::OpCode::Sub ? "sub" : "add") << " rax, rcx\n";
        EmitIsolate(out, "rax", type);
        out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
        return;
    }

    const std::string dstMem = SlotMemory(slots, inst.DstId, 8);

    const char* mnemonic = nullptr;
    switch (inst.Op)
    {
        case Exir::OpCode::Add: mnemonic = "add"; break;
        case Exir::OpCode::Sub: mnemonic = "sub"; break;
        case Exir::OpCode::Mul: mnemonic = "imul"; break;
        case Exir::OpCode::And: mnemonic = "and"; break;
        case Exir::OpCode::Or: mnemonic = "or"; break;
        case Exir::OpCode::Xor: mnemonic = "xor"; break;
        default: break;
    }

    if (mnemonic != nullptr)
    {
        EmitOperand(out, left, type, "rax", slots);
        EmitOperand(out, right, type, "rcx", slots);
        out << "    " << mnemonic << " rax, rcx\n";
        EmitIsolate(out, "rax", type);
        out << "    mov qword " << dstMem << ", rax\n";
        return;
    }

    if (inst.Op == Exir::OpCode::Shl || inst.Op == Exir::OpCode::LShr ||
        inst.Op == Exir::OpCode::AShr)
    {
        const bool arithmetic = inst.Op == Exir::OpCode::AShr && SignedLike(type);
        const char* shift = inst.Op == Exir::OpCode::Shl
            ? "shl"
            : arithmetic ? "sar" : "shr";

        const std::uint64_t bits = type.Representation().Bits;

        if (right.Kind == Exir::ValueKind::Constant)
        {
            const std::uint64_t count = Canonicalize(right.Imm, right.Ty);

            if (count >= bits)
            {
                // Deslocar para fora da largura: zeros, ou o sinal repetido
                // quando a aritmetica e com sinal.
                if (arithmetic && (Canonicalize(left.Imm, type) & (1ull << (bits - 1))))
                {
                    out << "    mov rax, -1\n";
                }
                else
                {
                    out << "    xor eax, eax\n";
                }

                out << "    mov qword " << dstMem << ", rax\n";
                return;
            }

            EmitOperand(out, left, type, "rax", slots);
            out << "    " << shift << " rax, " << count << "\n";
            EmitIsolate(out, "rax", type);
            out << "    mov qword " << dstMem << ", rax\n";
            return;
        }

        EmitOperand(out, left, type, "rax", slots);
        EmitOperand(out, right, type, "rcx", slots);
        out << "    " << shift << " rax, cl\n";
        EmitIsolate(out, "rax", type);
        out << "    mov qword " << dstMem << ", rax\n";
        return;
    }

    // UDiv/SDiv/URem/SRem escalares. O padrao canonico do slot ja estende o
    // valor a 64 bits, pelo que a divisao de 64 por 64 e sempre correcta.
    const bool isSigned = inst.Op == Exir::OpCode::SDiv || inst.Op == Exir::OpCode::SRem;
    const bool wantsRemainder = inst.Op == Exir::OpCode::URem || inst.Op == Exir::OpCode::SRem;

    EmitOperand(out, left, type, "rax", slots);
    EmitOperand(out, right, type, "rcx", slots);

    // Semantica unica de divisao inteira: divisor zero e o overflow MIN / -1
    // terminam num trap explicito (ud2), nunca num SIGFPE silencioso. As
    // guardas sao omitidas quando um divisor constante prova que o caso e
    // impossivel, para nao penalizar o caso comum.
    const bool divisorKnown = right.Kind == Exir::ValueKind::Constant;
    const std::uint64_t divisorImm = Canonicalize(right.Imm, type);

    if (!divisorKnown || divisorImm == 0)
    {
        const std::string ok = NewLabel("divnz");
        out << "    test rcx, rcx\n";
        out << "    jnz " << ok << "\n";
        out << "    ud2\n";
        out << ok << ":\n";
    }

    if (isSigned && (!divisorKnown || divisorImm == ~0ull))
    {
        // Unico overflow da divisao com sinal truncada: MIN / -1.
        const std::uint32_t bits = type.Representation().Bits;
        const std::uint64_t minVal = Canonicalize(1ull << (bits - 1), type);
        const std::string ok = NewLabel("divov");
        out << "    cmp rcx, -1\n";
        out << "    jne " << ok << "\n";
        EmitImmediate(out, minVal, "r11");
        out << "    cmp rax, r11\n";
        out << "    jne " << ok << "\n";
        out << "    ud2\n";
        out << ok << ":\n";
    }

    out << (isSigned ? "    cqo\n" : "    xor edx, edx\n");
    out << (isSigned ? "    idiv rcx\n" : "    div rcx\n");

    if (wantsRemainder)
    {
        out << "    mov rax, rdx\n";
    }

    EmitIsolate(out, "rax", type);
    out << "    mov qword " << dstMem << ", rax\n";
}
// ---------------------------------------------------------------------------
// Comparacoes
// ---------------------------------------------------------------------------

void X64Generator::EmitCompare(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    Exir::Type valueType = inst.Operands[0].Ty;
    if (!valueType.IsValid() || valueType.IsVoid())
    {
        valueType = inst.Operands[1].Ty;
    }

    if (!valueType.IsValid() || valueType.IsVoid())
    {
        valueType = inst.ResultTy;
    }

    // Comparar dois escalares de largura diferente e trabalho do lowering: o
    // resultado do tipo mais largo decide sinal e numero de bytes.
    if (inst.Operands[1].Ty.IsValid() &&
        inst.Operands[1].Ty.Representation().GetByteSize() > valueType.Representation().GetByteSize())
    {
        valueType = inst.Operands[1].Ty.Representation();
    }

    const std::string dstMem = SlotMemory(slots, inst.DstId, 8);

    // Comparacoes de f32/f64 usam ucomiss/ucomisd com tratamento correto de NaN.
    const Exir::Type cmpRepr = valueType.Representation();
    const bool isNativeFloatCmp = cmpRepr.IsFloat() &&
        ((cmpRepr.Bits == 32 && cmpRepr.FloatExponentBits() == 8) ||
         (cmpRepr.Bits == 64 && cmpRepr.FloatExponentBits() == 11));
    if (isNativeFloatCmp)
    {
        const bool isF64 = cmpRepr.Bits == 64;
        const bool swapOperands =
            inst.Op == Exir::OpCode::CmpSlt || inst.Op == Exir::OpCode::CmpUlt ||
            inst.Op == Exir::OpCode::CmpSle || inst.Op == Exir::OpCode::CmpUle;

        EmitOperand(out, inst.Operands[swapOperands ? 1 : 0], valueType, "rax", slots);
        EmitOperand(out, inst.Operands[swapOperands ? 0 : 1], valueType, "rcx", slots);

        if (isF64)
        {
            out << "    movq xmm0, rax\n";
            out << "    movq xmm1, rcx\n";
            out << "    ucomisd xmm0, xmm1\n";
        }
        else
        {
            out << "    movd xmm0, eax\n";
            out << "    movd xmm1, ecx\n";
            out << "    ucomiss xmm0, xmm1\n";
        }

        switch (inst.Op)
        {
            case Exir::OpCode::CmpEq:
                out << "    sete al\n";
                out << "    setnp cl\n";
                out << "    and al, cl\n";
                break;
            case Exir::OpCode::CmpNe:
                out << "    setne al\n";
                out << "    setp cl\n";
                out << "    or al, cl\n";
                break;
            case Exir::OpCode::CmpSgt:
            case Exir::OpCode::CmpUgt:
            case Exir::OpCode::CmpSlt:
            case Exir::OpCode::CmpUlt:
                out << "    seta al\n";
                break;
            case Exir::OpCode::CmpSge:
            case Exir::OpCode::CmpUge:
            case Exir::OpCode::CmpSle:
            case Exir::OpCode::CmpUle:
                out << "    setae al\n";
                break;
            default:
                throw std::runtime_error(
                    std::string("Backend x64: comparacao float nao suportada (") +
                    OpName(inst.Op) + ")."
                );
        }

        out << "    movzx eax, al\n";
        out << "    mov qword " << dstMem << ", rax\n";
        return;
    }

    // Comparacoes de float nao nativo e de regioes largas sao baixadas para o
    // runtime; o caminho escalar cobre inteiros, ponteiros e ponto fixo (a
    // comparacao de ponto fixo e a comparacao inteira dos valores ja escalados).
    if (valueType.IsFloat() || IsRegion(valueType))
    {
        throw std::runtime_error(
            std::string("Backend x64: comparacao nao nativa chegou ao gerador (") +
            OpName(inst.Op) + ")."
        );
    }

    EmitOperand(out, inst.Operands[0], valueType, "rax", slots);
    EmitOperand(out, inst.Operands[1], valueType, "rcx", slots);

    const bool isSigned = SignedLike(valueType);
    out << "    cmp rax, rcx\n";
    out << "    " << ComparisonSetcc(inst.Op, isSigned) << " al\n";
    out << "    movzx eax, al\n";
    out << "    mov qword " << dstMem << ", rax\n";
}

// ---------------------------------------------------------------------------
// Unarios
// ---------------------------------------------------------------------------

void X64Generator::EmitUnary(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type& type = inst.ResultTy;

    // Negacao IEEE-754 de f32/f64 apenas inverte o bit de sinal.
    const Exir::Type unaryRepr = type.Representation();
    const bool isNativeFloatUnary = unaryRepr.IsFloat() &&
        ((unaryRepr.Bits == 32 && unaryRepr.FloatExponentBits() == 8) ||
         (unaryRepr.Bits == 64 && unaryRepr.FloatExponentBits() == 11));
    if (isNativeFloatUnary)
    {
        if (inst.Op != Exir::OpCode::Neg)
        {
            throw std::runtime_error(
                std::string("Backend x64: operacao unaria float nao suportada (") +
                OpName(inst.Op) + ")."
            );
        }

        EmitOperand(out, inst.Operands[0], type, "rax", slots);
        if (unaryRepr.Bits == 64)
        {
            EmitImmediate(out, 0x8000000000000000ull, "rcx");
            out << "    xor rax, rcx\n";
        }
        else
        {
            out << "    xor eax, 0x80000000\n";
        }
        out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
        return;
    }

    // Negacao de float nao nativo e de regiao larga sao baixadas para o
    // runtime; so os tipos escalares inteiros/ponto fixo chegam aqui.
    if (type.IsFloat() || IsRegion(type))
    {
        throw std::runtime_error(
            std::string("Backend x64: operacao unaria nao nativa chegou ao gerador (") +
            OpName(inst.Op) + ")."
        );
    }

    EmitOperand(out, inst.Operands[0], type, "rax", slots);

    if (inst.Op == Exir::OpCode::Neg)
    {
        out << "    neg rax\n";
    }
    else if (inst.Op == Exir::OpCode::Not)
    {
        out << "    not rax\n";
    }
    else
    {
        throw std::runtime_error(
            std::string("Backend x64: operacao unaria (") + OpName(inst.Op) + ")."
        );
    }

    EmitIsolate(out, "rax", type);
    out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
}

// ---------------------------------------------------------------------------
// Conversoes e casts
// ---------------------------------------------------------------------------

void X64Generator::EmitConv(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type dst = inst.ResultTy;
    const Exir::Type src = inst.Operands[0].Ty.IsValid() ? inst.Operands[0].Ty : dst;

    const Exir::Type dstRepr = dst.Representation();
    const Exir::Type srcRepr = src.Representation();

    // Inteiro <-> inteiro (ou ponteiro) e so uma mudanca de largura, com
    // extend-fill quando o destino e uma regiao larga.
    if (!dstRepr.IsFloat() && !dstRepr.IsFixed() &&
        !srcRepr.IsFloat() && !srcRepr.IsFixed())
    {
        EmitCast(out, inst, slots);
        return;
    }

    const auto isNativeSseFloat = [](const Exir::Type& t) -> bool
    {
        if (!t.IsFloat())
        {
            return false;
        }
        const std::uint32_t expBits = t.FloatExponentBits();
        return (t.Bits == 32 && expBits == 8) ||
            (t.Bits == 64 && expBits == 11);
    };
    const bool dstNativeFloat = isNativeSseFloat(dstRepr);
    const bool srcNativeFloat = isNativeSseFloat(srcRepr);

    if (dstNativeFloat && srcNativeFloat)
    {
        EmitOperand(out, inst.Operands[0], src, "rax", slots);
        if (srcRepr.Bits == 32 && dstRepr.Bits == 64)
        {
            out << "    movd xmm0, eax\n";
            out << "    cvtss2sd xmm0, xmm0\n";
            out << "    movq rax, xmm0\n";
        }
        else if (srcRepr.Bits == 64 && dstRepr.Bits == 32)
        {
            out << "    movq xmm0, rax\n";
            out << "    cvtsd2ss xmm0, xmm0\n";
            out << "    movd eax, xmm0\n";
        }
        out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
        return;
    }

    if (dstNativeFloat && !srcRepr.IsFloat() && !srcRepr.IsFixed() && srcRepr.IsValid() &&
        (srcRepr.IsSigned() ? srcRepr.Bits <= 64 : srcRepr.Bits < 64))
    {
        EmitOperand(out, inst.Operands[0], src, "rax", slots);
        if (dstRepr.Bits == 32)
        {
            out << "    cvtsi2ss xmm0, rax\n";
            out << "    movd eax, xmm0\n";
        }
        else
        {
            out << "    cvtsi2sd xmm0, rax\n";
            out << "    movq rax, xmm0\n";
        }
        out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
        return;
    }

    if (srcNativeFloat && !dstRepr.IsFloat() && !dstRepr.IsFixed() && dstRepr.IsValid() &&
        (dstRepr.IsSigned() ? dstRepr.Bits <= 64 : dstRepr.Bits <= 32))
    {
        EmitOperand(out, inst.Operands[0], src, "rax", slots);
        if (srcRepr.Bits == 32)
        {
            out << "    movd xmm0, eax\n";
            out << "    cvttss2si rax, xmm0\n";
        }
        else
        {
            out << "    movq xmm0, rax\n";
            out << "    cvttsd2si rax, xmm0\n";
        }
        EmitIsolate(out, "rax", dst);
        out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
        return;
    }

    throw std::runtime_error(
        std::string("Backend x64: conversao nao nativa chegou ao gerador (") +
        OpName(inst.Op) + ")."
    );
}

void X64Generator::EmitCast(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    const Exir::Type& dst = inst.ResultTy;
    const Exir::Type src = inst.Operands[0].Ty.IsValid() ? inst.Operands[0].Ty : dst;

    if (IsRegion(dst))
    {
        const bool signedFill = inst.Op != Exir::OpCode::ZExt && SignedLike(src);

        EmitWideExtendFill(
            out, inst.Operands[0], src, inst.DstId, StorageBytes(dst), signedFill, slots
        );
        EmitWideMask(out, inst.DstId, dst, slots);
        return;
    }

    // Destino escalonar: ler com o tipo do destino isola ja os bits uteis, e
    // quando a origem e uma regiao larga ficam os seus bytes baixos, que e a
    // truncacao pedida.
    EmitOperand(out, inst.Operands[0], dst, "rax", slots);
    out << "    mov qword " << SlotMemory(slots, inst.DstId, 8) << ", rax\n";
}

// ---------------------------------------------------------------------------
// Regioes largas
// ---------------------------------------------------------------------------

void X64Generator::EmitWideCopy(
    std::ostringstream& out,
    const Exir::Value& source,
    std::uint32_t dstId,
    std::uint32_t bytes,
    StackSlots& slots,
    bool sourceIsPointer
)
{
    if (sourceIsPointer)
    {
        // A origem e o conteudo de um ponteiro: e o proprio valor apontado.
        EmitPointer(out, source, "rdx", slots);
    }
    else
    {
        EmitOperandAddress(out, source, slots, "rdx", 0);
    }

    out << "    lea rcx, " << SlotMemory(slots, dstId, bytes) << "\n";
    out << "    mov r8d, " << bytes << "\n";
    out << "    call " << GetRuntimeFunctionName("__emux_wcopy") << "\n";
}

void X64Generator::EmitWideExtendFill(
    std::ostringstream& out,
    const Exir::Value& source,
    const Exir::Type& sourceType,
    std::uint32_t dstId,
    std::uint32_t dstBytes,
    bool signedFill,
    StackSlots& slots
)
{
    const std::string dstMem = SlotMemory(slots, dstId, dstBytes);

    if (IsRegion(sourceType))
    {
        const std::uint32_t srcBytes = StorageBytes(sourceType);
        const std::uint32_t copyBytes = std::min(srcBytes, dstBytes);

        EmitOperandAddress(out, source, slots, "rdx", 0);
        out << "    lea rcx, " << dstMem << "\n";
        out << "    mov r8d, " << copyBytes << "\n";
        out << "    call " << GetRuntimeFunctionName("__emux_wcopy") << "\n";

        if (srcBytes >= dstBytes)
        {
            return;
        }

        // Preencher acima do que foi copiado com o byte de sinal da origem.
        // rdx e volatil: a chamada a __emux_wcopy destruiu a morada da
        // origem, por isso ela e recalculada aqui.
        EmitOperandAddress(out, source, slots, "r10", 0);
        out << "    movzx eax, byte [r10+" << (srcBytes - 1) << "]\n";
        out << (signedFill ? "    sar al, 7\n" : "    xor eax, eax\n");
        out << "    lea r11, " << dstMem << "\n";

        const std::string loop = NewLabel("wfill");
        const std::string done = NewLabel("wfilld");

        out << "    mov ecx, " << srcBytes << "\n";
        out << loop << ":\n";
        out << "    cmp ecx, " << dstBytes << "\n";
        out << "    jae " << done << "\n";
        out << "    mov [r11+rcx], al\n";
        out << "    inc ecx\n";
        out << "    jmp " << loop << "\n";
        out << done << ":\n";
        return;
    }

    // Pequeno -> largo: os 8 bytes do padrao canonico cobrem a largura do
    // tipo de origem; o resto e replicado a partir do seu bit de sinal.
    EmitOperand(out, source, sourceType, "rax", slots);

    out << "    lea r11, " << dstMem << "\n";
    out << "    mov [r11], rax\n";
    out << "    mov rdx, rax\n";
    out << (signedFill ? "    sar rdx, 63\n" : "    xor edx, edx\n");

    const std::string loop = NewLabel("wext");
    const std::string done = NewLabel("wextd");

    out << "    mov ecx, 8\n";
    out << loop << ":\n";
    out << "    cmp ecx, " << dstBytes << "\n";
    out << "    jae " << done << "\n";
    out << "    mov [r11+rcx], dl\n";
    out << "    inc ecx\n";
    out << "    jmp " << loop << "\n";
    out << done << ":\n";
}

void X64Generator::EmitWideMask(
    std::ostringstream& out,
    std::uint32_t dstId,
    const Exir::Type& type,
    StackSlots& slots
)
{
    const Exir::Type repr = type.Representation();
    const std::uint32_t top = repr.Bits % 8;

    if (repr.Bits == 0 || top == 0)
    {
        return;
    }

    const std::uint32_t bytes = StorageBytes(type);
    const std::string mem = AddOffset(SlotMemory(slots, dstId, SlotBytes(type)), bytes - 1);

    const std::uint32_t mask = (1u << top) - 1;
    out << "    and byte " << mem << ", " << mask << "\n";

    if (!SignedLike(repr))
    {
        return;
    }

    const std::string done = NewLabel("wmask");
    out << "    test byte " << mem << ", " << (1u << (top - 1)) << "\n";
    out << "    jz " << done << "\n";
    out << "    or byte " << mem << ", " << (~mask & 0xFFu) << "\n";
    out << done << ":\n";
}

// Restaura o padrao canonico de um slot escalonar depois de uma chamada: o
// valor devolvido em rax pode trazer lixo acima dos bits uteis do tipo.
void X64Generator::EmitNormalizeSlot(
    std::ostringstream& out,
    std::uint32_t dstId,
    const Exir::Type& type,
    StackSlots& slots
)
{
    if (IsRegion(type))
    {
        return;
    }

    const std::string mem = SlotMemory(slots, dstId, 8);

    out << "    mov rax, qword " << mem << "\n";
    EmitIsolate(out, "rax", type);
    out << "    mov qword " << mem << ", rax\n";
}

// ---------------------------------------------------------------------------
// Terminadores
// ---------------------------------------------------------------------------

void X64Generator::EmitTerminator(
    std::ostringstream& out,
    const Exir::Instruction& inst,
    StackSlots& slots
)
{
    auto epilogue = [this, &out, &slots]() {
        if (slots.Mode == StackSlots::FrameMode::StackPointer)
        {
            out << "    add rsp, " << m_FrameSize << "\n";
        }
        else
        {
            out << "    mov rsp, rbp\n";
            out << "    pop rbp\n";
        }
        out << "    ret\n";
    };

    switch (inst.Op)
    {
        case Exir::OpCode::Br:
            out << "    jmp .bb_" << inst.Operands[0].Id << "\n";
            return;

        case Exir::OpCode::CBr:
        {
            const Exir::Value& cond = inst.Operands[0];

            if (cond.Kind == Exir::ValueKind::Constant)
            {
                if (cond.Imm != 0)
                {
                    out << "    jmp .bb_" << inst.Operands[1].Id << "\n";
                }
                else
                {
                    out << "    jmp .bb_" << inst.Operands[2].Id << "\n";
                }

                return;
            }

            EmitOperand(out, cond, cond.Ty.IsValid() ? cond.Ty : Exir::Type::MakeUnsigned(8), "rax", slots);
            out << "    test eax, eax\n";
            out << "    jnz .bb_" << inst.Operands[1].Id << "\n";
            out << "    jmp .bb_" << inst.Operands[2].Id << "\n";
            return;
        }

        case Exir::OpCode::Switch:
        {
            const Exir::Value& val = inst.Operands[0];
            const Exir::Type valTy = val.Ty.IsValid() ? val.Ty : Exir::Type::MakeUnsigned(64);
            EmitOperand(out, val, valTy, "rax", slots);
            if (inst.Extra)
            {
                const auto& args = inst.Extra->Arguments;
                for (std::size_t i = 0; i + 1 < args.size(); i += 2)
                {
                    if (args[i].Kind == Exir::ValueKind::Constant)
                    {
                        out << "    mov rcx, " << args[i].Imm << "\n";
                    }
                    else
                    {
                        EmitOperand(out, args[i], valTy, "rcx", slots);
                    }
                    out << "    cmp rax, rcx\n";
                    out << "    je .bb_" << args[i + 1].Id << "\n";
                }
            }
            out << "    jmp .bb_" << inst.Operands[1].Id << "\n";
            return;
        }

        case Exir::OpCode::Ret:
        {
            const Exir::Value& value = inst.Operands[0];

            if (value.Kind != Exir::ValueKind::None)
            {
                const Exir::Type type = value.Ty.IsValid() ? value.Ty : inst.ResultTy;

                if (IsRegion(type))
                {
                    throw std::runtime_error(
                        "Backend x64: retorno de um valor de mais de 64 bits: '" +
                        type.ToString() + "'."
                    );
                }

                EmitOperand(out, value, type, "rax", slots);
            }

            epilogue();
            return;
        }

        case Exir::OpCode::Unreachable:
            out << "    int3\n";
            return;

        default:
            throw std::runtime_error("Backend x64: terminador nao suportado.");
    }
}

// ---------------------------------------------------------------------------
// Rotinas multi-limb em NASM
//
// Convencoes (Win64: rcx, rdx, r8, r9, r10 para o quinto):
//   wcopy:        rcx=dst, rdx=src, r8d=n
//   add/sub/and/or/xor/mul: rcx=dst, rdx=a, r8=b, r9d=n
//   neg/not/lnot: rcx=dst, rdx=a, r8d=n
//   shl/shr/sar:  rcx=dst, rdx=a, r8d=contagem, r9d=n
//   cmp:          rcx=a, rdx=b, r8d=n, r9d=assinado -> eax = -1/0/+1
//   wudiv/wudivmod: ver abaixo; wsdiv e wsrem as variantes com sinal.
// n e sempre o numero de bytes do tipo (multiplo de 8 ou nao).
// ---------------------------------------------------------------------------

void X64Generator::EmitArchHelpers(std::ostringstream& text)
{
    text << R"ASM(
; __emux_wcmp: rcx=a, rdx=b, r8d=bytes, r9d=assinado -> eax = -1, 0 ou +1.
; Com sinal, o bit de sinal do byte mais significativo decide primeiro: se os
; sinais diferem, o negativo e o menor; se coincidem, a ordem unsigned e a
; mesma que a signed.
__emux_wcmp:
    test r9d, r9d
    jz .Lwcmp_unsigned
    mov r10d, r8d
    dec r10d
    mov al, [rcx+r10]
    xor al, [rdx+r10]
    test al, 0x80
    jz .Lwcmp_unsigned
    mov al, [rcx+r10]
    test al, 0x80
    jnz .Lwcmp_below
    mov eax, 1
    ret
.Lwcmp_unsigned:
    mov r10d, r8d
    dec r10d
.Lwcmp_loop:
    mov al, [rcx+r10]
    cmp al, [rdx+r10]
    je .Lwcmp_next
    jb .Lwcmp_below
    mov eax, 1
    ret
.Lwcmp_below:
    mov eax, -1
    ret
.Lwcmp_next:
    dec r10d
    jns .Lwcmp_loop
    xor eax, eax
    ret

__emux_wcopy:
    test r8d, r8d
    jz .Lwcopy_done
    xor r9d, r9d
.Lwcopy_loop:
    mov al, [rdx+r9]
    mov [rcx+r9], al
    inc r9d
    cmp r9d, r8d
    jb .Lwcopy_loop
.Lwcopy_done:
    ret

__emux_wadd:
    clc
    xor r10d, r10d
.Lwadd_loop:
    mov al, [rdx+r10]
    adc al, [r8+r10]
    mov [rcx+r10], al
    inc r10d
    dec r9d
    jnz .Lwadd_loop
    ret

__emux_wsub:
    clc
    xor r10d, r10d
.Lwsub_loop:
    mov al, [rdx+r10]
    sbb al, [r8+r10]
    mov [rcx+r10], al
    inc r10d
    dec r9d
    jnz .Lwsub_loop
    ret

__emux_wand:
    xor r10d, r10d
.Lwand_loop:
    mov al, [rdx+r10]
    and al, [r8+r10]
    mov [rcx+r10], al
    inc r10d
    dec r9d
    jnz .Lwand_loop
    ret

__emux_wor:
    xor r10d, r10d
.Lwor_loop:
    mov al, [rdx+r10]
    or al, [r8+r10]
    mov [rcx+r10], al
    inc r10d
    dec r9d
    jnz .Lwor_loop
    ret

__emux_wxor:
    xor r10d, r10d
.Lwxor_loop:
    mov al, [rdx+r10]
    xor al, [r8+r10]
    mov [rcx+r10], al
    inc r10d
    dec r9d
    jnz .Lwxor_loop
    ret

__emux_wneg:
    clc
    xor r10d, r10d
.Lwneg_loop:
    mov al, 0
    sbb al, [rdx+r10]
    mov [rcx+r10], al
    inc r10d
    dec r8d
    jnz .Lwneg_loop
    ret

__emux_wnot:
    xor r10d, r10d
.Lwnot_loop:
    mov al, [rdx+r10]
    not al
    mov [rcx+r10], al
    inc r10d
    dec r8d
    jnz .Lwnot_loop
    ret

__emux_wlnot:
    mov r9d, r8d
    xor eax, eax
    xor r10d, r10d
.Lwlnot_scan:
    or al, [rdx+r10]
    inc r10d
    cmp r10d, r9d
    jb .Lwlnot_scan
    test al, al
    setz al
    movzx eax, al
    xor r10d, r10d
.Lwlnot_fill:
    mov [rcx+r10], al
    inc r10d
    cmp r10d, r9d
    jb .Lwlnot_fill
    ret

__emux_wshl:
    push rbx
    push rsi
    push rdi
    mov rdi, rcx
    mov rsi, rdx
    mov eax, r9d
    shl eax, 3
    cmp r8d, eax
    jae .Lwshl_zeroall
    test r8d, r8d
    jz .Lwshl_copy
    mov r10d, r8d
    shr r10d, 3
    and r8d, 7
    mov bl, r8b
    lea r8d, [r9d-1]
.Lwshl_body:
    mov eax, r8d
    sub eax, r10d
    js .Lwshl_zero
    test eax, eax
    jz .Lwshl_first
    mov dx, [rsi+rax-1]
    mov cl, 8
    sub cl, bl
    shr dx, cl
    mov [rdi+r8], dl
    jmp .Lwshl_next
.Lwshl_first:
    mov cl, bl
    mov dl, [rsi]
    shl dl, cl
    mov [rdi+r8], dl
.Lwshl_next:
    dec r8d
    jns .Lwshl_body
    jmp .Lwshl_done
.Lwshl_zero:
    mov byte [rdi+r8], 0
    dec r8d
    jns .Lwshl_zero
    jmp .Lwshl_done
.Lwshl_zeroall:
    xor r10d, r10d
.Lwshl_zloop:
    mov byte [rdi+r10], 0
    inc r10d
    cmp r10d, r9d
    jb .Lwshl_zloop
    jmp .Lwshl_done
.Lwshl_copy:
    xor r10d, r10d
.Lwshl_cloop:
    mov al, [rsi+r10]
    mov [rdi+r10], al
    inc r10d
    cmp r10d, r9d
    jb .Lwshl_cloop
.Lwshl_done:
    pop rdi
    pop rsi
    pop rbx
    ret

__emux_wshr:
    push rbx
    push rsi
    push rdi
    mov rdi, rcx
    mov rsi, rdx
    mov eax, r9d
    shl eax, 3
    cmp r8d, eax
    jae .Lwshr_zeroall
    test r8d, r8d
    jz .Lwshr_copy
    mov r10d, r8d
    shr r10d, 3
    and r8d, 7
    mov bl, r8b
    lea r8d, [r9d-1]
.Lwshr_body:
    mov eax, r8d
    add eax, r10d
    cmp eax, r9d
    jae .Lwshr_zero
    mov edx, eax
    inc edx
    cmp edx, r9d
    jae .Lwshr_single
    mov dx, [rsi+rax]
    mov cl, bl
    shr dx, cl
    mov [rdi+r8], dl
    jmp .Lwshr_next
.Lwshr_single:
    mov cl, bl
    mov dl, [rsi+rax]
    shr dl, cl
    mov [rdi+r8], dl
.Lwshr_next:
    dec r8d
    jns .Lwshr_body
    jmp .Lwshr_done
.Lwshr_zero:
    mov byte [rdi+r8], 0
    jmp .Lwshr_next
.Lwshr_zeroall:
    xor r10d, r10d
.Lwshr_zloop:
    mov byte [rdi+r10], 0
    inc r10d
    cmp r10d, r9d
    jb .Lwshr_zloop
    jmp .Lwshr_done
.Lwshr_copy:
    xor r10d, r10d
.Lwshr_cloop:
    mov al, [rsi+r10]
    mov [rdi+r10], al
    inc r10d
    cmp r10d, r9d
    jb .Lwshr_cloop
.Lwshr_done:
    pop rdi
    pop rsi
    pop rbx
    ret

__emux_wsar:
    push rbx
    push rsi
    push rdi
    mov rdi, rcx
    mov rsi, rdx
    mov eax, r9d
    shl eax, 3
    cmp r8d, eax
    jae .Lwsar_signall
    test r8d, r8d
    jz .Lwsar_copy
    mov r10d, r8d
    shr r10d, 3
    and r8d, 7
    mov bl, r8b
    lea r8d, [r9d-1]
    mov al, [rsi+r8]
    sar al, 7
    mov r11b, al
.Lwsar_body:
    mov eax, r8d
    add eax, r10d
    cmp eax, r9d
    jae .Lwsar_zero
    mov edx, eax
    inc edx
    cmp edx, r9d
    jae .Lwsar_top
    mov dx, [rsi+rax]
    mov cl, bl
    shr dx, cl
    mov [rdi+r8], dl
    jmp .Lwsar_next
.Lwsar_top:
    mov cl, bl
    mov dl, [rsi+rax]
    shr dl, cl
    mov cl, 8
    sub cl, bl
    mov al, r11b
    shl al, cl
    or dl, al
    mov [rdi+r8], dl
.Lwsar_next:
    dec r8d
    jns .Lwsar_body
    jmp .Lwsar_done
.Lwsar_zero:
    mov [rdi+r8], r11b
    jmp .Lwsar_next
.Lwsar_signall:
    xor r10d, r10d
    mov al, [rsi+r9-1]
    sar al, 7
    mov r11b, al
.Lwsar_sloop:
    mov [rdi+r10], r11b
    inc r10d
    cmp r10d, r9d
    jb .Lwsar_sloop
    jmp .Lwsar_done
.Lwsar_copy:
    xor r10d, r10d
.Lwsar_cloop:
    mov al, [rsi+r10]
    mov [rdi+r10], al
    inc r10d
    cmp r10d, r9d
    jb .Lwsar_cloop
.Lwsar_done:
    pop rdi
    pop rsi
    pop rbx
    ret

__emux_wmul:
    push rbx
    push rsi
    push rdi
    mov rdi, rcx
    mov rsi, rdx
    mov rbx, r8
    xor r10d, r10d
.Lwmul_clear:
    mov byte [rdi+r10], 0
    inc r10d
    cmp r10d, r9d
    jb .Lwmul_clear
    xor r8d, r8d
.Lwmul_outer:
    xor r11d, r11d
    xor r10d, r10d
.Lwmul_inner:
    lea edx, [r8d+r10d]
    cmp edx, r9d
    jae .Lwmul_nexti
    movzx ecx, byte [rbx+r10]
    movzx eax, byte [rsi+r8]
    imul eax, ecx
    movzx ecx, byte [rdi+rdx]
    add eax, ecx
    add eax, r11d
    mov [rdi+rdx], al
    shr eax, 8
    mov r11d, eax
    inc r10d
    jmp .Lwmul_inner
.Lwmul_nexti:
    inc r8d
    cmp r8d, r9d
    jb .Lwmul_outer
    pop rdi
    pop rsi
    pop rbx
    ret

; __emux_wudivmod: rcx=quociente, rdx=resto (0 ou ponteiro),
;                  r8=a, r9=b, r10d=n
__emux_wudivmod:
    ; Divisor zero -> trap explicito (ideia 9). Cobre unsigned e o caminho de
    ; magnitudes da divisao com sinal.
    xor eax, eax
.Lwud_zchk:
    cmp byte [r9+rax], 0
    jne .Lwud_zok
    inc eax
    cmp eax, r10d
    jb .Lwud_zchk
    ud2
.Lwud_zok:
    push rbx
    push rsi
    push rdi
    mov rbx, rcx
    mov rdi, r8
    mov rsi, r9
    mov r11d, r10d
    mov rax, r11
    add rax, 7
    and rax, -8
    sub rsp, rax
    mov r10, rsp
    xor r8d, r8d
.Lwud_clearr:
    mov byte [r10+r8], 0
    inc r8d
    cmp r8d, r11d
    jb .Lwud_clearr
    xor r8d, r8d
.Lwud_clearq:
    mov byte [rbx+r8], 0
    inc r8d
    cmp r8d, r11d
    jb .Lwud_clearq
    mov r9d, r11d
    shl r9d, 3
    dec r9d
.Lwud_bit:
    clc
    xor r8d, r8d
    mov ecx, r11d
.Lwud_shl:
    rcl byte [r10+r8], 1
    inc r8d
    loop .Lwud_shl
    mov ecx, r9d
    bt [rdi], ecx
    adc byte [r10], 0
    mov r8d, r11d
.Lwud_cmp:
    dec r8d
    mov al, [r10+r8]
    cmp al, [rsi+r8]
    jb .Lwud_next
    ja .Lwud_sub
    test r8d, r8d
    jnz .Lwud_cmp
.Lwud_sub:
    clc
    xor r8d, r8d
    mov ecx, r11d
.Lwud_subloop:
    mov al, [rsi+r8]
    sbb [r10+r8], al
    inc r8d
    loop .Lwud_subloop
    mov ecx, r9d
    bts [rbx], ecx
.Lwud_next:
    dec r9d
    jns .Lwud_bit
    test rdx, rdx
    jz .Lwud_done
    xor r8d, r8d
.Lwud_rem:
    mov al, [r10+r8]
    mov [rdx+r8], al
    inc r8d
    cmp r8d, r11d
    jb .Lwud_rem
.Lwud_done:
    mov rax, r11
    add rax, 7
    and rax, -8
    add rsp, rax
    pop rdi
    pop rsi
    pop rbx
    ret

__emux_wudiv:
    mov r10d, r9d
    mov r9, r8
    mov r8, rdx
    xor edx, edx
    jmp __emux_wudivmod

; __emux_wurem: mesma ABI de 4 argumentos (rcx=dst, rdx=a, r8=b, r9d=n).
; Reaproveita __emux_wudivmod pedindo quociente e resto no mesmo destino.
__emux_wurem:
    mov r10d, r9d
    mov r9, r8
    mov r8, rdx
    mov rdx, rcx
    jmp __emux_wudivmod

; __emux_wsov: guarda de overflow MIN / -1 da divisao com sinal (ideia 9).
; rcx=dst (ignorado), rdx=a, r8=b, r9d=n. Preserva todos os argumentos; so
; usa registos volateis. Trap (ud2) quando b == -1 e a == MIN do tipo.
__emux_wsov:
    xor eax, eax
.Lwsov_b:
    cmp byte [r8+rax], 0xFF
    jne .Lwsov_ret
    inc eax
    cmp eax, r9d
    jb .Lwsov_b
    mov r10d, r9d
    dec r10d
    cmp byte [rdx+r10], 0x80
    jne .Lwsov_ret
    xor eax, eax
.Lwsov_a:
    cmp eax, r10d
    jae .Lwsov_trap
    cmp byte [rdx+rax], 0
    jne .Lwsov_ret
    inc eax
    jmp .Lwsov_a
.Lwsov_trap:
    ud2
.Lwsov_ret:
    ret

__emux_wsdiv:
    call __emux_wsov
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    mov rbx, rcx
    mov rsi, rdx
    mov rdi, r8
    mov r12d, r9d
    mov rax, r12
    shl rax, 1
    add rax, 7
    and rax, -8
    sub rsp, rax
    mov r15, rax
    mov rax, r12
    dec rax
    movzx r13d, byte [rsi+rax]
    movzx r14d, byte [rdi+rax]
    shr r13d, 7
    shr r14d, 7
    mov rcx, rsp
    mov rdx, rsi
    mov r8d, r12d
    call __emux_wcopy
    test r13d, r13d
    jz .Lwsdiv_absb
    mov rcx, rsp
    mov rdx, rsp
    mov r8d, r12d
    call __emux_wneg
.Lwsdiv_absb:
    mov rcx, rsp
    add rcx, r12
    mov rdx, rdi
    mov r8d, r12d
    call __emux_wcopy
    test r14d, r14d
    jz .Lwsdiv_div
    mov rcx, rsp
    add rcx, r12
    mov rdx, rcx
    mov r8d, r12d
    call __emux_wneg
.Lwsdiv_div:
    mov rcx, rbx
    xor edx, edx
    mov r8, rsp
    mov r9, rsp
    add r9, r12
    mov r10d, r12d
    call __emux_wudivmod
    mov eax, r13d
    xor eax, r14d
    test eax, eax
    jz .Lwsdiv_done
    mov rcx, rbx
    mov rdx, rbx
    mov r8d, r12d
    call __emux_wneg
.Lwsdiv_done:
    add rsp, r15
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret

; __emux_wsrem: rcx=dst (resto), rdx=a, r8=b, r9d=n
; O resto de inteiros com sinal segue o sinal do dividendo (como em C), por
; isso so o dividendo decide a negacao final.
__emux_wsrem:
    call __emux_wsov
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    mov rbx, rcx
    mov rsi, rdx
    mov rdi, r8
    mov r12d, r9d
    mov rax, r12
    shl rax, 1
    add rax, 7
    and rax, -8
    sub rsp, rax
    mov r15, rax
    mov rax, r12
    dec rax
    movzx r13d, byte [rsi+rax]
    movzx r14d, byte [rdi+rax]
    shr r13d, 7
    shr r14d, 7
    mov rcx, rsp
    mov rdx, rsi
    mov r8d, r12d
    call __emux_wcopy
    test r13d, r13d
    jz .Lwsrem_absb
    mov rcx, rsp
    mov rdx, rsp
    mov r8d, r12d
    call __emux_wneg
.Lwsrem_absb:
    mov rcx, rsp
    add rcx, r12
    mov rdx, rdi
    mov r8d, r12d
    call __emux_wcopy
    test r14d, r14d
    jz .Lwsrem_div
    mov rcx, rsp
    add rcx, r12
    mov rdx, rcx
    mov r8d, r12d
    call __emux_wneg
.Lwsrem_div:
    ; Quociente e resto partilham Dst: o resto e copiado por ultimo.
    mov rcx, rbx
    mov rdx, rbx
    mov r8, rsp
    mov r9, rsp
    add r9, r12
    mov r10d, r12d
    call __emux_wudivmod
    test r13d, r13d
    jz .Lwsrem_done
    mov rcx, rbx
    mov rdx, rbx
    mov r8d, r12d
    call __emux_wneg
.Lwsrem_done:
    add rsp, r15
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret

)ASM";
}

} // namespace Emux
