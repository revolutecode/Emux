#pragma once

#include "Emux/Core/Abi.hpp"
#include "Emux/Exir/ExirType.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Emux::Exir
{

// Opcodes canonicos e ortogonais da Exir.
enum class OpCode : std::uint8_t
{
    // Memoria e Ponteiros
    Addr,        // %dst = addr ptr, @simbolo_global ou %nome_local
    Alloca,      // %dst = alloca ptr, %bytes (alocacao dinamica na pilha / VLA)
    Load,        // %dst = load [volatile] <T>, %ptr
    Store,       // store [volatile] <T> %val, %ptr
    // %dst = gep <T_dst> %base, %index, %pointee_bytes
    // Endereco base + index * pointee_bytes. Index negativo (complemento para
    // dois) recua; a escala e explicita para servir tanto T* como offsets byte.
    Gep,
    Memcpy,      // memcpy %dst, %src, %bytes
    Memset,      // memset %dst, u8 %val, %bytes
    Memcmp,      // %dst = memcmp %ptr1, %ptr2, %bytes -> i32

    // Aritmetica e Logica Binaria (ambos operandos do mesmo tipo T)
    Add, Sub, Mul,
    UDiv, SDiv, URem, SRem,
    And, Or, Xor,
    Shl, LShr, AShr,

    // Unarios
    Neg, Not,

    // Comparacoes Relacionais (ambos T, devolvem u1 / u8)
    CmpEq, CmpNe,
    CmpUlt, CmpSlt,
    CmpUle, CmpSle,
    CmpUgt, CmpSgt,
    CmpUge, CmpSge,

    // Casts Estritos. Ponteiro <-> inteiro tambem e uma reinterpretacao de
    // bits, logo usa BitCast: nao existem opcodes dedicados.
    Trunc, ZExt, SExt, BitCast,
    // Conversao numerica: muda classe (inteiro, float, fixo) ou escala, pelo
    // que NAO preserva o padrao de bits. BitCast e so reinterpretacao.
    Conv,

    // Tuplas e Agregados (Multiplos Retornos)
    Extract, Insert,

    // Operacoes Atomicas
    AtomicLoad, AtomicStore, AtomicExchange, AtomicCas, Fence,

    // Controle de Fluxo / Terminadores de Bloco Basico
    Br,          // Salto incondicional: br label %target
    CBr,         // Salto condicional: cbr u1 %cond, label %true, label %false
    Switch,      // Despacho O(1): switch <T> %val, default %bb [ val: %bb, ... ]
    Select,      // Condicional funcional (CMOV): select u1 %c, <T> %t, <T> %f
    Ret,         // Retorno de funcao: ret <T> %val ou ret void
    Unreachable, // Ponto morto

    // Chamadas e Sistema
    Call,        // %dst = call @symbol(args) — chamada direta por simbolo
    CallPtr,     // %dst = callptr %ptr(args) — chamada indireta por ponteiro de funcao
    Asm,
    Trap
};

enum class ValueKind : std::uint8_t
{
    None,
    Temp,        // Temporario virtual numérico (%t0, %t1...)
    Constant,    // Literal inteiro/imediato (0, 42, -1)
    GlobalRef,   // Referencia a uma global definida neste modulo (@nome)
    External,    // Referencia a uma global definida noutro modulo
    LocalSlot,   // Slot virtual de pilha de uma variavel 'local'
    BlockRef     // Referencia a um BasicBlock alvo de branch (label)
};

// Um operando de instrucao compacto (sem alocacao de strings na heap).
struct Value
{
    ValueKind Kind = ValueKind::None;
    Type Ty;

    union
    {
        std::uint32_t Id = 0;   // Temp ID, Local Slot ID, Global ID ou Block ID
        std::uint64_t Imm;      // Imediato sem sinal
        std::int64_t SImm;      // Imediato com sinal
    };

    static Value MakeNone() { return Value{}; }

    static Value MakeTemp(std::uint32_t id, Type ty)
    {
        Value v;
        v.Kind = ValueKind::Temp;
        v.Ty = ty;
        v.Id = id;
        return v;
    }

    static Value MakeConstant(std::uint64_t val, Type ty)
    {
        Value v;
        v.Kind = ValueKind::Constant;
        v.Ty = ty;
        v.Imm = val;
        return v;
    }

    static Value MakeLocal(std::uint32_t slotId, Type ty)
    {
        Value v;
        v.Kind = ValueKind::LocalSlot;
        v.Ty = ty;
        v.Id = slotId;
        return v;
    }

    static Value MakeGlobal(std::uint32_t globalId, Type ty)
    {
        Value v;
        v.Kind = ValueKind::GlobalRef;
        v.Ty = ty;
        v.Id = globalId;
        return v;
    }

    static Value MakeExternal(std::uint32_t globalId, Type ty)
    {
        Value v;
        v.Kind = ValueKind::External;
        v.Ty = ty;
        v.Id = globalId;
        return v;
    }

    static Value MakeBlock(std::uint32_t blockId)
    {
        Value v;
        v.Kind = ValueKind::BlockRef;
        v.Id = blockId;
        return v;
    }
};

// Dados extras sob demanda para instrucoes de tamanho variavel (calls, switches, asm)
struct InstructionExtra
{
    bool IsVolatile = false;
    bool IsVariadic = false;
    Abi CallConv = Abi::Cdecl;
    std::string Text;             // Simbolo de call, texto de inline asm ou label
    std::vector<Value> Arguments; // Argumentos excedentes de chamadas ou casos de switch
};

// Uma instrucao Three-Address Code (TAC) canonica.
struct Instruction
{
    OpCode Op = OpCode::Trap;
    Type ResultTy;
    std::uint32_t DstId = 0;      // ID do temporario resultado quando produz valor

    // Operandos fixos (cobrem mais de 90% das instrucoes de computacao e terminadores)
    Value Operands[3];

    // Metadados opcionais para chamadas, inline asm e dados adicionais
    std::unique_ptr<InstructionExtra> Extra;

    // Rastreamento de debug
    std::uint32_t SourceLine = 0;
    std::uint32_t SourceCol = 0;

    bool IsTerminator() const
    {
        return Op == OpCode::Br || Op == OpCode::CBr ||
               Op == OpCode::Switch || Op == OpCode::Ret ||
               Op == OpCode::Unreachable;
    }

    // Deep clone: copia todos os campos, incluindo Extra (se existir).
    Instruction Clone() const
    {
        Instruction copy;
        copy.Op = Op;
        copy.ResultTy = ResultTy;
        copy.DstId = DstId;
        copy.Operands[0] = Operands[0];
        copy.Operands[1] = Operands[1];
        copy.Operands[2] = Operands[2];
        copy.SourceLine = SourceLine;
        copy.SourceCol = SourceCol;
        if (Extra)
        {
            copy.Extra = std::make_unique<InstructionExtra>(*Extra);
        }
        return copy;
    }
};

struct BasicBlock
{
    std::uint32_t Id = 0;
    std::string Name;             // Nome amigavel de debug (ex: "entry", "loop.cond")

    std::vector<Instruction> Instructions; // Instrucoes lineares
    Instruction Terminator;               // Ultima instrucao obrigatoria (br, cbr, ret, etc.)

    // Arestas do Grafo de Controle de Fluxo (CFG)
    std::vector<BasicBlock*> Predecessors;
    std::vector<BasicBlock*> Successors;

    // Deep clone: copia instrucoes e terminador. Os ponteiros CFG sao limpos
    // e devem ser reconstruidos apos a clonagem (o otimizador faz isso).
    std::unique_ptr<BasicBlock> Clone() const
    {
        auto copy = std::make_unique<BasicBlock>();
        copy->Id = Id;
        copy->Name = Name;
        copy->Instructions.reserve(Instructions.size());
        for (const auto& inst : Instructions)
        {
            copy->Instructions.push_back(inst.Clone());
        }
        copy->Terminator = Terminator.Clone();
        // Predecessors e Successors sao limpos - serao reconstruidos
        return copy;
    }
};

struct LocalSlot
{
    std::uint32_t Id = 0;
    std::string Name;             // Nome original no codigo Emux para depuracao
    Type Ty;
    std::size_t Alignment = 0;
    bool IsFramePinned = false;   // [[frame]]: slot fixo na stack, nunca eliminado/coalescido
    bool IsVolatile = false;      // [[volatile]]: leituras/escritas nao podem ser elididas
    // Tamanho real da regiao quando o slot guarda uma struct/array do
    // frontend (o tipo escalar do IR nao carrega essa informacao).
    std::uint32_t ByteSize = 0;

    std::uint32_t AllocBytes() const
    {
        return RegionBytes(ByteSize, Ty);
    }
};

struct Parameter
{
    std::string Name;
    Type Ty;
};

struct Function
{
    std::string Name;
    Type ReturnType;
    Abi Convention = Abi::Cdecl;
    bool IsExported = true;
    enum class InlineMode : uint8_t
    {
        Auto,   // [[inline]] (Kind::None) ou ausente
        Always, // [[inline(on)]] / [[inline(true)]]
        Never   // [[inline(off)]] / [[inline(false)]]
    };
    InlineMode Inline = InlineMode::Auto;
    bool IsNoFrame = false;       // [[frame(off)]]
    bool HasDynamicAlloca = false; // Contem OpCode::Alloca (exige frame pointer)

    std::vector<Parameter> Parameters;
    std::vector<LocalSlot> Locals;
    std::vector<std::unique_ptr<BasicBlock>> Blocks;

    BasicBlock* GetEntryBlock() const
    {
        return Blocks.empty() ? nullptr : Blocks[0].get();
    }

    // Deep clone: copia todos os campos e clona os blocos basicos.
    std::unique_ptr<Function> Clone() const
    {
        auto copy = std::make_unique<Function>();
        copy->Name = Name;
        copy->ReturnType = ReturnType;
        copy->Convention = Convention;
        copy->IsExported = IsExported;
        copy->Inline = Inline;
        copy->IsNoFrame = IsNoFrame;
        copy->HasDynamicAlloca = HasDynamicAlloca;
        copy->Parameters = Parameters;
        copy->Locals = Locals;
        copy->Blocks.reserve(Blocks.size());
        for (const auto& block : Blocks)
        {
            if (block)
            {
                copy->Blocks.push_back(block->Clone());
            }
        }
        return copy;
    }
};

struct Import
{
    std::string Name;             // Nome IR
    std::string Symbol;           // Simbolo nativo externo
    Abi Convention = Abi::Cdecl;
};

struct Global
{
    std::uint32_t Id = 0;
    std::string Name;
    Type Ty;
    bool IsConst = false;
    bool IsExported = true;
    std::vector<std::uint8_t> InitialData; // Bytes literais (.data / .rdata)
    // Tamanho reservado em .bss quando o global e uma regiao do frontend
    // (struct/array) ou quando InitialData nao o declara.
    std::uint32_t ByteSize = 0;

    std::uint32_t AllocBytes() const
    {
        if (!InitialData.empty())
        {
            return static_cast<std::uint32_t>(InitialData.size());
        }

        return RegionBytes(ByteSize, Ty);
    }
};

struct Export
{
    std::string Name;
    std::string Alias;
};

// Representacao Exir de um modulo. O Module (Emux::Module) e a unidade de
// compilacao; esta estrutura e apenas a IR que o Lowering produz para ele.
struct Ir
{
    std::string Name;
    std::uint32_t TargetPointerBits = 64;

    std::vector<Import> Imports;
    std::vector<Global> Globals;
    // Globais definidos noutro modulo do projecto: so nome e tipo, porque a
    // reserva de memoria pertence ao ficheiro que os declara.
    std::vector<Global> ExternalGlobals;
    // Funcoes chamadas mas nao definidas neste modulo (outro ficheiro do
    // projecto). O Lowering descobre-as; o gerador apenas as formata no bloco
    // 'extern' da arquitetura alvo.
    std::vector<std::string> ExternalFunctions;
    std::vector<Export> Exports;
    std::vector<std::unique_ptr<Function>> Functions;
};

} // namespace Emux::Exir
