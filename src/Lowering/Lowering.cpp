#include "Emux/Lowering/Lowering.hpp"
#include "Emux/Lowering/ExpressionLowering.hpp"
#include "Emux/Core/Parallel.hpp"
#include "Emux/Compiler/AST/AssignmentNode.hpp"
#include "Emux/Compiler/AST/CastNode.hpp"
#include "Emux/Compiler/AST/ControlFlowNodes.hpp"
#include "Emux/Compiler/AST/DeclarationNode.hpp"
#include "Emux/Compiler/AST/EnumNode.hpp"
#include "Emux/Compiler/AST/FunctionNode.hpp"
#include "Emux/Compiler/AST/IndexNode.hpp"
#include "Emux/Compiler/AST/AggregateNode.hpp"
#include "Emux/Compiler/AST/LiteralNode.hpp"
#include "Emux/Compiler/AST/NodeType.hpp"
#include "Emux/Compiler/AST/Program.hpp"
#include "Emux/Compiler/AST/ReturnNode.hpp"
#include "Emux/Compiler/AST/UnaryNode.hpp"
#include "Emux/Compiler/AST/VariableCallNode.hpp"
#include "Emux/Compiler/AST/ConcurrencyNode.hpp"
#include "Emux/Compiler/AST/FunctionCallNode.hpp"
#include "Emux/Utilities/NumericLiteral.hpp"
#include "Emux/Exir/ExirPrinter.hpp"
#include "Emux/Compiler/Semantic/SemanticSupport.hpp"
#include "Emux/Compiler/Semantic/TypeExpressionParser.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <unordered_set>

namespace Emux
{

namespace
{

using LoweringDetail::ToExirPointer;
using LoweringDetail::ToExirType;

// Declaracoes de topo de um Program, atravessando as seccoes [Nome].
std::vector<const Node*> TopLevelNodes(const Program& program)
{
    std::vector<const Node*> nodes;
    for (const auto& child : program.Children)
    {
        if (!child) continue;
        if (child->GetType() == NodeType::Section)
        {
            for (const auto& declaration : child->Children)
            {
                if (declaration) nodes.push_back(declaration.get());
            }
        }
        else
        {
            nodes.push_back(child.get());
        }
    }
    return nodes;
}

// Bytes iniciais de uma declaracao com inicializador — [[const]] (.rdata) ou
// mutavel (.data): um literal de string num bloco b ocupa a capacidade toda,
// com o NUL e o resto a zero; um escalar ocupa o numero de bytes do tipo em
// little-endian. 'folded' substitui o literal quando o valor ja foi calculado
// pela analise semantica, como no auto-incremento de um enum.
std::vector<std::uint8_t> ConstInitialBytes(
    const Node* init,
    const Type& type,
    const std::optional<BigInt>& folded = std::nullopt)
{
    std::vector<std::uint8_t> bytes(type.GetByteSize(), 0);

    if (type.IsBuffer() || type.IsArray())
    {
        if (!init || init->GetType() != NodeType::Literal)
        {
            return bytes;
        }

        const auto& literal = static_cast<const LiteralNode&>(*init);
        if (literal.Value.Type != TokenType::String)
        {
            return bytes;
        }

        const std::size_t count = std::min<std::size_t>(bytes.size(), literal.Value.Text.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            bytes[i] = static_cast<std::uint8_t>(literal.Value.Text[i]);
        }

        return bytes;
    }

    std::optional<BigInt> value = folded;
    if (!value && init && init->GetType() == NodeType::Literal)
    {
        const auto& literal = static_cast<const LiteralNode&>(*init);
        if (literal.Value.Type != TokenType::Number)
        {
            return bytes;
        }

        int base = 10;
        std::string_view digits = literal.Value.Text;
        if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X'))
        {
            base = 16;
            digits = digits.substr(2);
        }
        else if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'b' || digits[1] == 'B'))
        {
            base = 2;
            digits = digits.substr(2);
        }

        value = BigInt::Parse(std::string(digits), base);
    }

    if (!value)
    {
        return bytes;
    }

    const std::size_t width = bytes.size() > 0 ? bytes.size() : 8;
    if (type.IsFixed())
    {
        value = NumericLiteral::FixedStorageValue(*value, type);
    }
    else if (type.IsFloat())
    {
        value = NumericLiteral::FloatStorageBits(*value, type);
    }

    const std::vector<std::uint8_t> stored = value->ToLittleEndianBytes(width);
    for (std::size_t i = 0; i < stored.size() && i < bytes.size(); ++i)
    {
        bytes[i] = stored[i];
    }

    return bytes;
}

// O endereco de um slot da frame ou de uma regiao estatica. Um bloco e
// apontado como u8*, porque a regiao nao e um valor com a forma do tipo.
Exir::Value EmitAddress(
    LoweringContext& ctx,
    const Exir::Value& target,
    const Type& pointee)
{
    const Type ptrTy = pointee.IsBuffer() || pointee.IsArray()
        ? Type::MakePointer(Type::MakeUnsigned(8), ctx.pointerBits)
        : Type::MakePointer(pointee, ctx.pointerBits);

    const std::uint32_t addrId = ctx.NewTempId();
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Addr;
    inst.ResultTy = ToExirType(ptrTy);
    inst.DstId = addrId;
    inst.Operands[0] = target;
    ctx.Emit(std::move(inst));

    return Exir::Value::MakeTemp(addrId, ToExirType(ptrTy));
}

// Copia e escrita de bytes de uma regiao: os operandos sao ponteiros ja
// materializados e a contagem e um imediato de compile-time.
void EmitBlockCopy(
    LoweringContext& ctx,
    const Exir::Value& dst,
    const Exir::Value& src,
    std::uint32_t bytes)
{
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Memcpy;
    inst.Operands[0] = dst;
    inst.Operands[1] = src;
    inst.Operands[2] = Exir::Value::MakeConstant(
        bytes, Exir::Type::MakeUnsigned(ctx.pointerBits));
    ctx.Emit(std::move(inst));
}

// Le um slot cujo tipo no IR ja e um ponteiro (parametro byval/sret): o slot
// guarda o valor do ponteiro, nao a regiao apontada.
Exir::Value LoadLocalPointer(
    LoweringContext& ctx,
    std::uint32_t slotId,
    const Exir::Type& pointerTy)
{
    const std::uint32_t addrId = ctx.NewTempId();
    Exir::Instruction addrInst;
    addrInst.Op = Exir::OpCode::Addr;
    addrInst.ResultTy = Exir::Type::MakePointer(pointerTy, ctx.pointerBits);
    addrInst.DstId = addrId;
    addrInst.Operands[0] = Exir::Value::MakeLocal(slotId, pointerTy);
    ctx.Emit(std::move(addrInst));

    const std::uint32_t valId = ctx.NewTempId();
    Exir::Instruction loadInst;
    loadInst.Op = Exir::OpCode::Load;
    loadInst.ResultTy = pointerTy;
    loadInst.DstId = valId;
    loadInst.Operands[0] = Exir::Value::MakeTemp(addrId, addrInst.ResultTy);
    ctx.Emit(std::move(loadInst));

    return Exir::Value::MakeTemp(valId, pointerTy);
}

void EmitBlockZero(LoweringContext& ctx, const Exir::Value& dst, std::uint32_t bytes)
{
    Exir::Instruction inst;
    inst.Op = Exir::OpCode::Memset;
    inst.Operands[0] = dst;
    inst.Operands[1] = Exir::Value::MakeConstant(0, Exir::Type::MakeUnsigned(8));
    inst.Operands[2] = Exir::Value::MakeConstant(
        bytes, Exir::Type::MakeUnsigned(ctx.pointerBits));
    ctx.Emit(std::move(inst));
}

// Materializa um literal agregado anonimo sobre a regiao de uma struct: cada
// elemento e escrito no offset do seu campo (a regiao ja nasceu zero, por isso
// os bytes de padding ficam a zero). Campos struct aninhados recursam; um campo
// struct inicializado por copia de outra struct compativel usa memcpy. Os
// offsets/tipos vem anotados pela analise semantica, sem aceder ao registo.
void EmitAggregateInit(
    LoweringContext& ctx,
    const Exir::Value& base,
    AggregateNode& node)
{
    for (std::size_t i = 0; i < node.Children.size(); ++i)
    {
        Node& element = *node.Children[i];
        const Type& fieldTy = node.FieldTypes[i];
        const std::uint32_t offset = node.FieldOffsets[i];

        const Type fieldPtrTy = fieldTy.IsBuffer()
            ? Type::MakePointer(Type::MakeUnsigned(8), ctx.pointerBits)
            : Type::MakePointer(fieldTy, ctx.pointerBits);

        Exir::Value fieldAddr = base;
        if (offset != 0)
        {
            // O offset de campo ja esta em bytes.
            fieldAddr = ExpressionLowering::EmitGep(
                ExpressionLowering::ExprResult{ base, false },
                ExpressionLowering::ExprResult{ Exir::Value::MakeConstant(
                    offset, Exir::Type::MakeUnsigned(ctx.pointerBits)), false },
                1,
                fieldPtrTy,
                ctx
            ).Val;
        }

        if (element.GetType() == NodeType::Aggregate)
        {
            EmitAggregateInit(ctx, fieldAddr, static_cast<AggregateNode&>(element));
            continue;
        }

        if (fieldTy.IsBuffer() || fieldTy.IsArray())
        {
            auto src = ExpressionLowering::GetValue(element, ctx);
            const std::uint32_t bytes = (element.EvaluatedType.IsBuffer() || element.EvaluatedType.IsArray())
                ? std::min(fieldTy.GetByteSize(), element.EvaluatedType.GetByteSize())
                : fieldTy.GetByteSize();
            EmitBlockCopy(ctx, fieldAddr, src.Val, bytes);
            continue;
        }

        auto val = ExpressionLowering::Coerce(
            ExpressionLowering::GetValue(element, ctx), fieldTy, ctx);

        Exir::Instruction storeInst;
        storeInst.Op = Exir::OpCode::Store;
        storeInst.ResultTy = ToExirType(fieldTy);
        storeInst.Operands[0] = val.Val;
        storeInst.Operands[1] = fieldAddr;
        ctx.Emit(std::move(storeInst));
    }
}

// Atribuicao para um escalar float/fixo: o numero tem de ser codificado, um
// imediato '10' cru num slot f32 nao e o 10.0f que o programa pediu. Entre
// inteiros (e para ponteiros/blocos) o padrao de bits nao muda, logo nao ha
// nada a converter -- e e justamente o caso que nao se pode transformar em
// instrucao nova, sob pena de o backend nao lhe alojar destino.
bool NeedsValueConversion(const Exir::Type& from, const Type& to)
{
    const Exir::Type fromRepr = from.Representation();
    const Exir::Type toRepr = ToExirType(to).Representation();

    if (fromRepr == toRepr)
    {
        return false;
    }

    const bool toNumericClass = toRepr.IsFloat() || toRepr.IsFixed();
    if (!toNumericClass)
    {
        return false;
    }

    const bool fromNumericClass = fromRepr.IsFloat() || fromRepr.IsFixed();

    return !fromNumericClass || fromRepr.Bits != toRepr.Bits || fromRepr.Scale != toRepr.Scale;
}

} // namespace

Lowering::Lowering()
    : m_Context(std::make_unique<LoweringContext>())
{
}

Lowering::~Lowering() = default;

void Lowering::Lower(Module& module, std::uint32_t pointerBits)
{
    if (!module.Frontend.AST)
    {
        throw std::runtime_error("Module '" + module.Name + "' has no AST.");
    }

    module.Ir = Exir::Ir{};
    module.Ir.Name = module.Name;
    module.Ir.TargetPointerBits = pointerBits;
    module.IrText.clear();

    m_Context->Begin(module.Ir, pointerBits);
    m_Context->globalTypes = &module.Semantic.Variables;
    m_Semantic = &module.Semantic;

    // A assinatura de cada funcao fica visivel ao lowering das chamadas para
    // que a conversao de argumentos seja IR explicita e nao uma invencao do
    // backend. Indexa-se pela forma escrita e pela forma IR do nome.
    for (const auto& [name, signature] : module.Semantic.Functions)
    {
        m_Context->functionSignatures[name] = &signature;
        m_Context->functionSignatures[LoweringContext::ReplaceDoublePoints(name)] = &signature;
        const std::size_t lastColon = name.rfind("::");
        if (lastColon != std::string::npos)
        {
            m_Context->functionSignatures[name.substr(lastColon + 2)] = &signature;
        }
    }

    // Registra os imports que restaram depois da poda feita pelo ExirOptimizer.
    // A chamada resolve-se para o simbolo nativo, por isso o mapeamento cobre
    // o nome IR, o nome escrito e o proprio simbolo.
    for (const auto& [name, info] : module.Semantic.Imports)
    {
        Exir::Import imp;
        imp.Name = LoweringContext::ReplaceDoublePoints(name);
        imp.Symbol = info.Symbol;
        imp.Convention = info.CallingConvention;

        m_Context->importSymbols[name] = info.Symbol;
        m_Context->importSymbols[imp.Name] = info.Symbol;
        m_Context->importSymbols[info.Symbol] = info.Symbol;

        m_Context->CurrentModule->Imports.push_back(std::move(imp));
    }

    const Program& program = *module.Frontend.AST;

    // Registra globais do AST.
    for (const Node* node : TopLevelNodes(program))
    {
        if (node->GetType() == NodeType::Declaration)
        {
            LowerDeclaration(static_cast<const DeclarationNode&>(*node));
        }
        else if (node->GetType() == NodeType::Enum)
        {
            LowerEnum(static_cast<const EnumNode&>(*node));
        }
    }

    // Constroi as funcoes. Declaracoes genericas nao tem tipos concretos: o
    // semantico ja inseriu no AST um clone por instanciacao, e so esses sao
    // traduzidos.
    for (const Node* node : TopLevelNodes(program))
    {
        if (node->GetType() == NodeType::Function)
        {
            const auto& function = static_cast<const FunctionNode&>(*node);
            if (function.IsTemplate() || function.IsImplicitTemplate)
            {
                continue;
            }

            LowerFunction(function);
        }
    }

    // Fecha a lista de simbolos externos: chamadas que nao pertencem a este
    // modulo nem sao imports nativos vem de outro ficheiro do projecto. A
    // ordem e ordenada para o texto .exir ficar estavel em cache.
    std::unordered_set<std::string> definedFunctions;
    for (const auto& function : m_Context->CurrentModule->Functions)
    {
        if (function)
        {
            definedFunctions.insert(function->Name);
        }
    }

    std::unordered_set<std::string> importSymbols;
    for (const auto& import : m_Context->CurrentModule->Imports)
    {
        importSymbols.insert(import.Symbol);
    }

    std::vector<std::string> externalFunctions;
    for (const std::string& callee : m_Context->calledFunctions)
    {
        // O nome em calledFunctions pode vir com '::' (ex.: Main::double_it)
        // enquanto definedFunctions usa nomes IR (ex.: Main_double_it).
        // Normaliza para comparacao correta.
        const std::string calleeIr = LoweringContext::ReplaceDoublePoints(callee);
        if (!definedFunctions.contains(calleeIr) && !importSymbols.contains(calleeIr))
        {
            externalFunctions.push_back(callee);
        }
    }
    std::sort(externalFunctions.begin(), externalFunctions.end());
    externalFunctions.erase(
        std::unique(externalFunctions.begin(), externalFunctions.end()),
        externalFunctions.end());
    m_Context->CurrentModule->ExternalFunctions = std::move(externalFunctions);

    module.IrText = Exir::Printer::ToString(module.Ir);
}

static std::string LowerSingleModule(Module& module, std::uint32_t pointerBits)
{
    if (module.FromCache) return {};
    if (!module.Frontend.AST) return "Module '" + module.Name + "' has no AST.";

    try
    {
        Lowering lowering;
        lowering.Lower(module, pointerBits);
        return {};
    }
    catch (const std::exception& e)
    {
        return "Module '" + module.Name + "': " + e.what();
    }
}

bool Lowering::LowerAll(
    std::vector<Module>& modules,
    std::uint32_t pointerBits,
    unsigned jobs,
    Diagnostics& diagnostics
)
{
    std::vector<std::string> failures(modules.size());
    Parallel::For(modules.size(), jobs, [&](std::size_t i)
    {
        failures[i] = LowerSingleModule(modules[i], pointerBits);
    });

    for (const std::string& failure : failures)
    {
        if (!failure.empty())
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, failure);
    }
    return !diagnostics.HasErrors();
}

void Lowering::LowerDeclaration(const DeclarationNode& node)
{
    if (node.Storage == StorageClass::Local)
    {
        const std::string name = node.Name.Text;
        const std::uint32_t slotId = m_Context->localCounter++;
        m_Context->localSlotIds[name] = slotId;
        m_Context->localTypes[name] = node.EvaluatedType;

        Exir::LocalSlot slot;
        slot.Id = slotId;
        slot.Name = name;
        slot.Ty = ToExirType(node.EvaluatedType);
        slot.ByteSize = node.EvaluatedType.IsValid()
            ? node.EvaluatedType.GetByteSize()
            : 0;
        slot.IsFramePinned = node.Attrs.Has(AttrId::Frame) &&
            !(node.Attrs.TypedValue(AttrId::Frame).ValKind == AttrValue::Kind::Bool &&
              !node.Attrs.TypedValue(AttrId::Frame).BoolVal);
        slot.IsVolatile = node.Attrs.Has(AttrId::Volatile);
        m_Context->CurrentFunction->Locals.push_back(std::move(slot));

        Node* init = node.Children.empty() || !node.Children[0]
            ? nullptr
            : node.Children[0].get();

        // VLA: local a : T[n] -> aloca n * sizeof(T) bytes na pilha com Alloca
        // e guarda o ponteiro resultante no slot local.
        if (node.VlaCountExpr)
        {
            m_Context->CurrentFunction->HasDynamicAlloca = true;
            const Type usizeTy = Type::MakeUnsigned(m_Context->pointerBits);
            const Exir::Type exirUsize = ToExirType(usizeTy);
            auto countRes = ExpressionLowering::Coerce(
                ExpressionLowering::GetValue(*node.VlaCountExpr, *m_Context),
                usizeTy, *m_Context);

            Exir::Value byteCount = countRes.Val;
            if (node.VlaElementBytes > 1)
            {
                const std::uint32_t mulId = m_Context->NewTempId();
                Exir::Instruction mulInst;
                mulInst.Op = Exir::OpCode::Mul;
                mulInst.ResultTy = exirUsize;
                mulInst.DstId = mulId;
                mulInst.Operands[0] = byteCount;
                mulInst.Operands[1] = Exir::Value::MakeConstant(node.VlaElementBytes, exirUsize);
                m_Context->Emit(std::move(mulInst));
                byteCount = Exir::Value::MakeTemp(mulId, exirUsize);
            }

            const Exir::Type ptrTy = ToExirType(node.EvaluatedType);
            const std::uint32_t allocaId = m_Context->NewTempId();
            Exir::Instruction allocaInst;
            allocaInst.Op = Exir::OpCode::Alloca;
            allocaInst.ResultTy = ptrTy;
            allocaInst.DstId = allocaId;
            allocaInst.Operands[0] = byteCount;
            m_Context->Emit(std::move(allocaInst));

            const Exir::Value dst = EmitAddress(
                *m_Context,
                Exir::Value::MakeLocal(slotId, ptrTy),
                node.EvaluatedType);

            Exir::Instruction storeInst;
            storeInst.Op = Exir::OpCode::Store;
            storeInst.ResultTy = ptrTy;
            storeInst.Operands[0] = Exir::Value::MakeTemp(allocaId, ptrTy);
            storeInst.Operands[1] = dst;
            m_Context->Emit(std::move(storeInst));

            // Guarda a contagem em runtime num slot local u64 para .length.
            const std::uint32_t lenSlotId = m_Context->localCounter++;
            const Exir::Type lenTy = Exir::Type::MakeUnsigned(64);
            Exir::LocalSlot lenSlot;
            lenSlot.Id = lenSlotId;
            lenSlot.Name = "__vla_len_" + std::to_string(lenSlotId);
            lenSlot.Ty = lenTy;
            lenSlot.ByteSize = 8;
            m_Context->CurrentFunction->Locals.push_back(std::move(lenSlot));

            const Exir::Value lenDst = EmitAddress(
                *m_Context,
                Exir::Value::MakeLocal(lenSlotId, lenTy),
                Type::MakeUnsigned(64));
            Exir::Value lenVal = countRes.Val;
            if (lenVal.Ty != lenTy)
            {
                lenVal = ExpressionLowering::Coerce(countRes, Type::MakeUnsigned(64), *m_Context).Val;
            }
            Exir::Instruction storeLen;
            storeLen.Op = Exir::OpCode::Store;
            storeLen.ResultTy = lenTy;
            storeLen.Operands[0] = lenVal;
            storeLen.Operands[1] = lenDst;
            m_Context->Emit(std::move(storeLen));

            m_Context->vlaLengthSlots[node.Name.Text] = lenSlotId;
            const auto sep = node.Name.Text.rfind("::");
            if (sep != std::string::npos)
            {
                m_Context->vlaLengthSlots[node.Name.Text.substr(sep + 2)] = lenSlotId;
            }
            return;
        }

        // Um bloco local ou array e uma regiao dentro do slot, nao um valor: o
        // arranque zero-a a capacidade e depois copia-lhe os bytes do
        // inicializador. A frame nao nasce limpa, ao contrario da .bss.
        if (node.EvaluatedType.IsBuffer() || node.EvaluatedType.IsArray())
        {
            const std::uint32_t capacity = node.EvaluatedType.GetByteSize();
            const Exir::Value dst = EmitAddress(
                *m_Context,
                Exir::Value::MakeLocal(slotId, ToExirType(node.EvaluatedType)),
                node.EvaluatedType);

            EmitBlockZero(*m_Context, dst, capacity);

            if (!init)
            {
                return;
            }

            if (init->GetType() == NodeType::Aggregate)
            {
                EmitAggregateInit(*m_Context, dst, static_cast<AggregateNode&>(*init));
                return;
            }

            auto src = ExpressionLowering::GetValue(*init, *m_Context);
            std::uint32_t bytes = capacity;

            if (init->GetType() == NodeType::Literal)
            {
                const auto& literal = static_cast<const LiteralNode&>(*init);
                bytes = static_cast<std::uint32_t>(
                    std::min<std::size_t>(capacity, literal.Value.Text.size()));
            }
            else if (init->EvaluatedType.IsBuffer())
            {
                bytes = std::min(capacity, init->EvaluatedType.GetByteSize());
            }

            EmitBlockCopy(*m_Context, dst, src.Val, bytes);
            return;
        }

        const Exir::Value dst = EmitAddress(
            *m_Context,
            Exir::Value::MakeLocal(slotId, ToExirType(node.EvaluatedType)),
            node.EvaluatedType);

        // Sem inicializador o slot tambem recebe zero: um 'local' nao e lido
        // antes de escrito, mas a frame partilha espaco com os temporarios.
        auto val = init
            ? ExpressionLowering::Coerce(
                  ExpressionLowering::GetValue(*init, *m_Context),
                  node.EvaluatedType, *m_Context)
            : ExpressionLowering::ExprResult{
                  Exir::Value::MakeConstant(0, ToExirType(node.EvaluatedType)), false };

        Exir::Instruction storeInst;
        storeInst.Op = Exir::OpCode::Store;
        storeInst.ResultTy = ToExirType(node.EvaluatedType);
        storeInst.Operands[0] = val.Val;
        storeInst.Operands[1] = dst;
        m_Context->Emit(std::move(storeInst));
        return;
    }

    Exir::Global g;
    g.Id = m_Context->globalCounter++;
    g.Name = LoweringContext::ReplaceDoublePoints(node.Name.Text);
    g.Ty = ToExirType(node.EvaluatedType);
    g.ByteSize = node.EvaluatedType.IsValid()
        ? node.EvaluatedType.GetByteSize()
        : 0;
    g.IsConst = node.Attrs.Has(AttrId::Const);
    g.IsExported = node.IsExported ||
        (m_Semantic && m_Semantic->FriendLinkableSymbols.contains(node.Name.Text));

    const Node* init = node.Children.empty() || !node.Children[0]
        ? nullptr
        : node.Children[0].get();

    // Um global mutavel sem inicializador nao precisa de bytes: vai para .bss,
    // reservado e zerado pelo loader. [[const]] sem inicializador continua a
    // imprimir o bloco de zeros, porque .rdata nao tem reserva estatica.
    if (node.EvaluatedType.IsValid() && (g.IsConst || init))
    {
        g.InitialData = ConstInitialBytes(init, node.EvaluatedType);
    }

    m_Context->globalIds[node.Name.Text] = g.Id;
    m_Context->globalIds[g.Name] = g.Id;
    auto lastColon = node.Name.Text.rfind("::");
    if (lastColon != std::string::npos)
    {
        m_Context->globalIds[node.Name.Text.substr(lastColon + 2)] = g.Id;
    }

    m_Context->CurrentModule->Globals.push_back(std::move(g));
}

void Lowering::LowerEnum(const EnumNode& node)
{
    // Elementos escalares dobram para a tabela de constantes e nao ocupam
    // memoria; os blocos b precisam de uma regiao, logo viram globais const.
    for (const auto& elem : node.Elements)
    {
        if (elem.Key.empty() || !elem.EvaluatedType.IsValid())
        {
            continue;
        }

        const std::string irName = LoweringContext::ReplaceDoublePoints(elem.Key);

        if (elem.EvaluatedType.IsBuffer() || elem.EvaluatedType.IsArray())
        {
            Exir::Global g;
            g.Id = m_Context->globalCounter++;
            g.Name = irName;
            g.Ty = ToExirType(elem.EvaluatedType);
            g.ByteSize = elem.EvaluatedType.GetByteSize();
            g.IsConst = true;
            g.InitialData = ConstInitialBytes(
                elem.Value.get(), elem.EvaluatedType, elem.FoldedValue);

            m_Context->globalIds[elem.Key] = g.Id;
            m_Context->globalIds[irName] = g.Id;
            auto lastColon = elem.Key.rfind("::");
            if (lastColon != std::string::npos)
            {
                m_Context->globalIds[elem.Key.substr(lastColon + 2)] = g.Id;
            }

            m_Context->CurrentModule->Globals.push_back(std::move(g));
            continue;
        }

        // Elementos escalares ja chegam ao lowering com FoldedValue preenchido
        // pela semantica; nao ha tabela paralela de constantes no IR.
    }
}

void Lowering::LowerFunction(const FunctionNode& node)
{
    // Se a função for importada, ela não tem corpo — é um símbolo nativo externo
    if (node.Attrs.Has(AttrId::DllImport))
    {
        return;
    }

    m_Context->ResetFunction();

    // Prologo e terminador implicito pertencem a assinatura da funcao; os
    // statements substituem esta localizacao a medida que sao construidos.
    m_Context->SetLocation(node.GetLocation());

    auto func = std::make_unique<Exir::Function>();
    func->Name = LoweringContext::ReplaceDoublePoints(node.Name.Text);
    // Agregados por valor: structs ate a palavra nativa usam o carrier inteiro;
    // structs maiores e arrays usam o ponteiro oculto (sret) fornecido pelo
    // chamador, pelo que a funcao devolve void na IR. O tipo do frontend fica
    // so na semantica e no acesso aos campos/elementos.
    const Exir::Type sretPtrTy = Exir::Type::MakePointer(
        Exir::Type::MakeUnsigned(8), m_Context->pointerBits);
    const bool hiddenRet = ExpressionLowering::AbiUsesPointer(
        node.EvaluatedType, m_Context->pointerBits);
    // ABI C (Win64 / SysV / i386): quando o retorno usa sret, o ponteiro e o
    // primeiro parametro oculto (rcx/rdi/[esp+4]) e tambem e devolvido em rax.
    func->ReturnType = hiddenRet
        ? sretPtrTy
        : ToExirType(
            ExpressionLowering::IsStructValue(node.EvaluatedType)
                ? ExpressionLowering::StructCarrier(m_Context->pointerBits)
                : node.EvaluatedType);
    func->IsExported = node.IsExported ||
        (m_Semantic && m_Semantic->FriendLinkableSymbols.contains(node.Name.Text));
    if (node.Attrs.Has(AttrId::Inline))
    {
        const AttrValue& val = node.Attrs.TypedValue(AttrId::Inline);
        if (val.ValKind == AttrValue::Kind::Bool)
        {
            func->Inline = val.BoolVal
                ? Exir::Function::InlineMode::Always
                : Exir::Function::InlineMode::Never;
        }
        else
        {
            func->Inline = Exir::Function::InlineMode::Auto;
        }
    }
    func->IsNoFrame = node.Attrs.Has(AttrId::Frame) &&
        node.Attrs.TypedValue(AttrId::Frame).ValKind == AttrValue::Kind::Bool &&
        !node.Attrs.TypedValue(AttrId::Frame).BoolVal;

    // A convencao decide, so em win32, quem limpa a pilha e como o simbolo se
    // decora. O conflito entre atributos ja foi validado na analise semantica.
    // '[[abi(...)]]' eh o unico atributo de ABI; stdcall/fastcall/cdecl como
    // atributos individuais foram removidos.
    func->Convention = AttributeAbi(node.Attrs);
    m_Context->CurrentFunction = func.get();

    // [[export("simbolo")]] da ao modulo o alias publico da funcao; o gerador
    // emite o 'global' e um segundo label, sem duplicar o corpo.
    if (node.Attrs.Has(AttrId::Export))
    {
        const std::string alias = std::string(node.Attrs.Value(AttrId::Export));
        if (!alias.empty())
        {
            Exir::Export exported;
            exported.Name = func->Name;
            exported.Alias = alias;
            m_Context->CurrentModule->Exports.push_back(std::move(exported));
        }
    }

    // Mapeia parâmetros como slots locais iniciais. Todos os slots ABI ficam
    // antes das regioes temporarias para que o prologo do gerador associe
    // function.Locals[i] a function.Parameters[i].
    struct ParamAbi
    {
        std::string Name;
        std::string ScopedName;
        std::string ModuleScopedName;
        Type FrontType;
        std::uint32_t AbiSlot = 0;
        bool ByPointer = false;
    };
    std::vector<ParamAbi> params;

    // Parametro oculto de retorno (ABI C): fica ANTES dos parametros do
    // utilizador (rcx em Win64, rdi em SysV, [esp+4] em i386).
    if (hiddenRet)
    {
        const std::uint32_t slotId = m_Context->localCounter++;

        Exir::LocalSlot slot;
        slot.Id = slotId;
        slot.Name = "__sret";
        slot.Ty = sretPtrTy;
        slot.ByteSize = m_Context->pointerBits / 8;
        func->Locals.push_back(std::move(slot));

        Exir::Parameter p;
        p.Name = "__sret";
        p.Ty = sretPtrTy;
        func->Parameters.push_back(std::move(p));

        m_Context->currentSretSlot = slotId;
        m_Context->currentSretBytes = node.EvaluatedType.GetByteSize();
        m_Context->currentSretType = node.EvaluatedType;
    }

    for (const auto& param : node.Parameters)
    {
        const std::string paramName = param.Name.Text;
        const std::string scopedName = node.Name.Text + "::" + paramName;

        const Type frontTy = param.EvaluatedType;
        const bool byPointer = ExpressionLowering::AbiUsesPointer(
            frontTy, m_Context->pointerBits);
        const Type abiTy = byPointer
            ? Type::MakePointer(Type::MakeUnsigned(8), m_Context->pointerBits)
            : (ExpressionLowering::IsStructValue(frontTy)
                ? ExpressionLowering::StructCarrier(m_Context->pointerBits)
                : frontTy);

        const std::uint32_t slotId = m_Context->localCounter++;
        const Exir::Type abiExirTy = ToExirType(abiTy);

        Exir::LocalSlot slot;
        slot.Id = slotId;
        slot.Name = paramName;
        slot.Ty = abiExirTy;
        slot.ByteSize = abiTy.IsValid() ? abiTy.GetByteSize() : 0;
        func->Locals.push_back(std::move(slot));

        Exir::Parameter p;
        p.Name = paramName;
        p.Ty = abiExirTy;
        func->Parameters.push_back(std::move(p));

        std::string moduleScopedName;
        const auto colonPos = node.Name.Text.rfind("::");
        if (colonPos != std::string::npos)
        {
            moduleScopedName = node.Name.Text.substr(0, colonPos) + "::" + paramName;
        }

        params.push_back(ParamAbi{
            paramName, scopedName, moduleScopedName, frontTy, slotId, byPointer });

        // Parametro variadico homogeneo T[...]: acrescenta o parametro oculto
        // de contagem (u64) imediatamente apos o ponteiro T*.
        const TypeExpression pExpr = TypeExpressionParser::Parse(param.Type.Text);
        if (pExpr.Kind == TypeExpressionKind::Array &&
            pExpr.ArrayKind == ArraySizeKind::Variadic)
        {
            const std::uint32_t lenSlotId = m_Context->localCounter++;
            const Exir::Type lenTy = Exir::Type::MakeUnsigned(64);

            Exir::LocalSlot lenSlot;
            lenSlot.Id = lenSlotId;
            lenSlot.Name = paramName + "__len";
            lenSlot.Ty = lenTy;
            lenSlot.ByteSize = 8;
            func->Locals.push_back(std::move(lenSlot));

            Exir::Parameter lenParam;
            lenParam.Name = paramName + "__len";
            lenParam.Ty = lenTy;
            func->Parameters.push_back(std::move(lenParam));

            m_Context->vlaLengthSlots[paramName] = lenSlotId;
            m_Context->vlaLengthSlots[scopedName] = lenSlotId;
            if (!moduleScopedName.empty())
            {
                m_Context->vlaLengthSlots[moduleScopedName] = lenSlotId;
            }
        }
    }

    // Associa os nomes do frontend ao slot que o corpo deve usar. Nos
    // parametros por ponteiro, o slot ABI so transporta o ponteiro; o corpo
    // trabalha sobre uma copia propria na frame.
    struct PendingCopy
    {
        std::uint32_t AbiSlot;
        std::uint32_t RegionSlot;
        std::uint32_t Bytes;
    };
    std::vector<PendingCopy> pendingCopies;

    for (const ParamAbi& param : params)
    {
        std::uint32_t slotId = param.AbiSlot;
        if (param.ByPointer)
        {
            slotId = m_Context->NewRegionLocal(param.FrontType.GetByteSize());
            pendingCopies.push_back(PendingCopy{
                param.AbiSlot, slotId, param.FrontType.GetByteSize() });
        }

        m_Context->localSlotIds[param.Name] = slotId;
        m_Context->localSlotIds[param.ScopedName] = slotId;
        m_Context->localTypes[param.Name] = param.FrontType;
        m_Context->localTypes[param.ScopedName] = param.FrontType;

        if (!param.ModuleScopedName.empty())
        {
            m_Context->localSlotIds[param.ModuleScopedName] = slotId;
            m_Context->localTypes[param.ModuleScopedName] = param.FrontType;
        }
    }

    // Cria bloco de entrada
    Exir::BasicBlock* entryBb = m_Context->CreateBlock("entry");
    m_Context->SetInsertPoint(entryBb);

    // Copia os agregados passados por ponteiro para a regiao local do callee.
    for (const PendingCopy& copy : pendingCopies)
    {
        const Exir::Value src = LoadLocalPointer(
            *m_Context,
            copy.AbiSlot,
            Exir::Type::MakePointer(
                Exir::Type::MakeUnsigned(8), m_Context->pointerBits));
        const auto dst = ExpressionLowering::AddressOfLocal(
            *m_Context, copy.RegionSlot, Type::MakeUnsigned(8));
        ExpressionLowering::EmitRegionCopy(*m_Context, dst.Val, src, copy.Bytes);
    }

    // Constrói statements
    LowerStatements(node.Children);

    // Se o bloco atual não tem terminador (ex: void sem ret explícito)
    if (m_Context->CurrentBlock && !m_Context->CurrentBlock->Terminator.IsTerminator())
    {
        Exir::Instruction retInst;
        retInst.Op = Exir::OpCode::Ret;
        m_Context->Emit(std::move(retInst));
    }

    m_Context->CurrentModule->Functions.push_back(std::move(func));
}

void Lowering::LowerStatements(const std::vector<NodePtr>& statements)
{
    for (const auto& stmt : statements)
    {
        if (!stmt) continue;

        m_Context->SetLocation(stmt->GetLocation());

        switch (stmt->GetType())
        {
            case NodeType::Return:
                LowerReturn(static_cast<const ReturnNode&>(*stmt));
                break;
            case NodeType::Declaration:
                LowerDeclaration(static_cast<const DeclarationNode&>(*stmt));
                break;
            case NodeType::Assign:
                LowerAssignment(static_cast<const AssignmentNode&>(*stmt));
                break;
            case NodeType::If:
                LowerIf(static_cast<const IfNode&>(*stmt));
                break;
            case NodeType::While:
                LowerWhile(static_cast<const WhileNode&>(*stmt));
                break;
            case NodeType::For:
                LowerFor(static_cast<const ForNode&>(*stmt));
                break;
            case NodeType::Break:
            case NodeType::Continue:
                LowerBreakContinue(*stmt);
                break;
            case NodeType::Block:
                LowerStatements(static_cast<const BlockNode&>(*stmt).Statements);
                break;
            case NodeType::Trap:
            {
                Exir::Instruction trapInst;
                trapInst.Op = Exir::OpCode::Trap;
                m_Context->Emit(std::move(trapInst));
                break;
            }

            case NodeType::Concurrency:
            {
                auto& concNode = static_cast<const ConcurrencyNode&>(*stmt);

                switch (concNode.GetKind())
                {
                    case ConcurrencyKind::Lock:
                    {
                        if (concNode.IsStructLock)
                        {
                            // Lock estrutural (decisao Q20):
                            //   lock expr { .metodo(...) }
                            // 1. Avalia o alvo (ponteiro ou valor).
                            Exir::Value lockArg;
                            if (concNode.LockTakesPointer)
                            {
                                lockArg = ExpressionLowering::GetAddress(*concNode.Children[0], *m_Context).Val;
                            }
                            else
                            {
                                lockArg = ExpressionLowering::GetValue(*concNode.Children[0], *m_Context).Val;
                            }

                            // 2. Chama expr.lock() e guarda o retorno (guard) se houver.
                            const bool hasGuard = concNode.GuardType.IsValid() && !concNode.GuardType.IsVoid();
                            Exir::Value guardLocalPtr;
                            if (hasGuard)
                            {
                                const std::uint32_t guardBytes = std::max<std::uint32_t>(
                                    concNode.GuardType.Representation().GetByteSize(), 1);
                                const std::uint32_t guardSlot = m_Context->NewRegionLocal(guardBytes);
                                m_Context->localSlotIds[concNode.GuardLocalName] = guardSlot;
                                m_Context->localTypes[concNode.GuardLocalName] = concNode.GuardType;
                                guardLocalPtr = ExpressionLowering::AddressOfLocal(
                                    *m_Context, guardSlot, concNode.GuardType).Val;

                                Exir::Instruction lockCall;
                                lockCall.Op = Exir::OpCode::Call;
                                lockCall.Extra = std::make_unique<Exir::InstructionExtra>();
                                lockCall.Extra->Text = LoweringContext::ReplaceDoublePoints(concNode.LockFuncName);
                                if (ExpressionLowering::AbiUsesPointer(concNode.GuardType, m_Context->pointerBits))
                                {
                                    lockCall.ResultTy = Exir::Type::MakeVoid();
                                    lockCall.DstId = m_Context->NewTempId();
                                    lockCall.Extra->Arguments.push_back(guardLocalPtr);
                                    lockCall.Extra->Arguments.push_back(lockArg);
                                    m_Context->Emit(std::move(lockCall));
                                }
                                else
                                {
                                    const Exir::Type exirRet = ToExirType(concNode.GuardType);
                                    const std::uint32_t retId = m_Context->NewTempId();
                                    lockCall.ResultTy = exirRet;
                                    lockCall.DstId = retId;
                                    lockCall.Extra->Arguments.push_back(lockArg);
                                    m_Context->Emit(std::move(lockCall));

                                    Exir::Instruction storeGuard;
                                    storeGuard.Op = Exir::OpCode::Store;
                                    storeGuard.ResultTy = exirRet;
                                    storeGuard.Operands[0] = Exir::Value::MakeTemp(retId, exirRet);
                                    storeGuard.Operands[1] = guardLocalPtr;
                                    m_Context->Emit(std::move(storeGuard));
                                }
                            }
                            else
                            {
                                Exir::Instruction lockCall;
                                lockCall.Op = Exir::OpCode::Call;
                                lockCall.ResultTy = Exir::Type::MakeVoid();
                                lockCall.DstId = m_Context->NewTempId();
                                lockCall.Extra = std::make_unique<Exir::InstructionExtra>();
                                lockCall.Extra->Text = LoweringContext::ReplaceDoublePoints(concNode.LockFuncName);
                                lockCall.Extra->Arguments.push_back(lockArg);
                                m_Context->Emit(std::move(lockCall));
                            }

                            // 3. Registra cleanup para return / break / continue / fim do bloco.
                            LoweringContext::LockCleanup cleanup;
                            cleanup.UnlockFuncName = LoweringContext::ReplaceDoublePoints(concNode.UnlockFuncName);
                            cleanup.TakesPointer = concNode.UnlockTakesPointer;
                            if (concNode.UnlockOnGuard && hasGuard)
                            {
                                cleanup.Arg = guardLocalPtr;
                            }
                            else
                            {
                                cleanup.Arg = lockArg;
                            }
                            m_Context->lockCleanupStack.push_back(cleanup);

                            // 4. Executa o bloco.
                            LowerStatements(static_cast<const BlockNode&>(*concNode.Children[1]).Statements);

                            // 5. Emite unlock() se o bloco nao terminou por return/break/continue.
                            m_Context->lockCleanupStack.pop_back();
                            if (m_Context->CurrentBlock && !m_Context->CurrentBlock->Terminator.IsTerminator())
                            {
                                Exir::Instruction unlockCall;
                                unlockCall.Op = Exir::OpCode::Call;
                                unlockCall.ResultTy = Exir::Type::MakeVoid();
                                unlockCall.DstId = m_Context->NewTempId();
                                unlockCall.Extra = std::make_unique<Exir::InstructionExtra>();
                                unlockCall.Extra->Text = cleanup.UnlockFuncName;
                                unlockCall.Extra->Arguments.push_back(cleanup.Arg);
                                m_Context->Emit(std::move(unlockCall));
                            }
                            break;
                        }

                        // lock mtx { bloco }
                        // 1. Obtem o endereco do mutex.
                        ExpressionLowering::ExprResult mtxAddr = ExpressionLowering::GetAddress(*concNode.Children[0], *m_Context);

                        // 2. Chama __emux_mutex_lock(mtx).
                        const std::uint32_t lockId = m_Context->NewTempId();
                        Exir::Instruction lockCall;
                        lockCall.Op = Exir::OpCode::Call;
                        lockCall.ResultTy = Exir::Type::MakeVoid();
                        lockCall.DstId = lockId;
                        lockCall.Extra = std::make_unique<Exir::InstructionExtra>();
                        lockCall.Extra->Text = "__emux_mutex_lock";
                        {
                            std::vector<Exir::Value> args;
                            args.push_back(mtxAddr.Val);
                            lockCall.Extra->Arguments = std::move(args);
                        }
                        m_Context->Emit(std::move(lockCall));

                        // 3. Executa o bloco.
                        LowerStatements(static_cast<const BlockNode&>(*concNode.Children[1]).Statements);

                        // 4. Chama __emux_mutex_unlock(mtx).
                        const std::uint32_t unlockId = m_Context->NewTempId();
                        Exir::Instruction unlockCall;
                        unlockCall.Op = Exir::OpCode::Call;
                        unlockCall.ResultTy = Exir::Type::MakeVoid();
                        unlockCall.DstId = unlockId;
                        unlockCall.Extra = std::make_unique<Exir::InstructionExtra>();
                        unlockCall.Extra->Text = "__emux_mutex_unlock";
                        {
                            std::vector<Exir::Value> args;
                            args.push_back(mtxAddr.Val);
                            unlockCall.Extra->Arguments = std::move(args);
                        }
                        m_Context->Emit(std::move(unlockCall));
                        break;
                    }

                    case ConcurrencyKind::Unlock:
                    {
                        // unlock mtx
                        ExpressionLowering::ExprResult mtxAddr = ExpressionLowering::GetAddress(*concNode.Children[0], *m_Context);

                        const std::uint32_t unlockId = m_Context->NewTempId();
                        Exir::Instruction unlockCall;
                        unlockCall.Op = Exir::OpCode::Call;
                        unlockCall.ResultTy = Exir::Type::MakeVoid();
                        unlockCall.DstId = unlockId;
                        unlockCall.Extra = std::make_unique<Exir::InstructionExtra>();
                        unlockCall.Extra->Text = "__emux_mutex_unlock";
                        {
                            std::vector<Exir::Value> args;
                            args.push_back(mtxAddr.Val);
                            unlockCall.Extra->Arguments = std::move(args);
                        }
                        m_Context->Emit(std::move(unlockCall));
                        break;
                    }

                    case ConcurrencyKind::ThreadSpawn:
                    {
                        // thread f(args): o lowering partilhado aloca o estado,
                        // gera o thunk e lanca a thread; como statement o
                        // future devolvido e descartado.
                        ExpressionLowering::LowerThreadSpawn(concNode, *m_Context);
                        break;
                    }

                    case ConcurrencyKind::Yield:
                    {
                        // yield: cede o controle ao scheduler via runtime helper.
                        Exir::Instruction yieldInst;
                        yieldInst.Op = Exir::OpCode::Call;
                        yieldInst.ResultTy = Exir::Type::MakeVoid();
                        yieldInst.DstId = m_Context->NewTempId();
                        yieldInst.Extra = std::make_unique<Exir::InstructionExtra>();
                        yieldInst.Extra->Text = "__emux_thread_yield";
                        m_Context->Emit(std::move(yieldInst));
                        break;
                    }
                }
                break;
            }

            default:
                LowerExpression(*stmt);
                break;
        }
    }
}

// A declaracao local foi absorvida por LowerDeclaration (StorageClass::Local).

namespace
{

// 'alvo op= rhs' = 'alvo = alvo op rhs'. Os dois lados sao normalizados para o
// tipo do alvo e o deslocamento de 'p += n' e escalado por sizeof(pointee).
ExpressionLowering::ExprResult ApplyCompound(
    const ExpressionLowering::ExprResult& current,
    const ExpressionLowering::ExprResult& rhs,
    BinaryOperation operation,
    const Type& type,
    LoweringContext& ctx
)
{
    ExpressionLowering::ExprResult value = rhs;

    if ((operation == BinaryOperation::Add || operation == BinaryOperation::Sub) &&
        type.IsPointer())
    {
        // 'p += n' e 'p -= n' sao 'gep' com o sinal aplicado ao indice; a
        // subtracao recua sem materializar um 'sub' de ponteiros.
        const ExpressionLowering::ExprResult left =
            ExpressionLowering::Coerce(current, type, ctx);
        return ExpressionLowering::EmitGep(
            left,
            value,
            ExpressionLowering::PointerElementSize(type),
            type,
            ctx,
            operation == BinaryOperation::Sub);
    }

    const ExpressionLowering::ExprResult left = ExpressionLowering::Coerce(current, type, ctx);
    value = ExpressionLowering::Coerce(value, type, ctx);

    return ExpressionLowering::EmitBinaryInst(
        ExpressionLowering::MapBinaryOp(operation, type), left, value, type, ctx
    );
}

} // namespace

void Lowering::LowerAssignment(const AssignmentNode& node)
{
    if (node.Children.empty() || !node.Children[0]) return;

    const Type addrType = Type::MakeUnsigned(m_Context->pointerBits);

    // O endereco do alvo calcula-se uma unica vez: a leitura do valor actual
    // (atribuicao composta) e a escrita tem de cair no mesmo sítio.
    Exir::Value addr;
    Type elemType;
    bool coerceValue = false;

    // O alvo e sempre uma expressao lvalue. A forma do no escolhe o caminho
    // de endereco: indice, deref, campo ou variavel.
    if (!node.Target)
    {
        return;
    }

    const NodeType targetKind = node.Target->GetType();
    const bool isDereference =
        targetKind == NodeType::Unary &&
        static_cast<const UnaryNode&>(*node.Target).Operation == UnaryOperation::Deref;

    // Atribuição indexada: arr[i] = val
    if (targetKind == NodeType::Index)
    {
        auto& indexNode = static_cast<IndexNode&>(*node.Target);

        // Indexacao por bit explicita: b[indice...tipo] = valor escreve M bits
        // a partir do bit indice * M, preservando os bits vizinhos.
        if (indexNode.BitType.has_value())
        {
            ExpressionLowering::ExprResult baseVal =
                ExpressionLowering::GetValue(*indexNode.Children[0], *m_Context);
            auto idxVal = ExpressionLowering::GetValue(*indexNode.Children[1], *m_Context);
            idxVal = ExpressionLowering::Coerce(idxVal, addrType, *m_Context);

            Type bitType = indexNode.EvaluatedType;
            if (!bitType.IsValid()) bitType = Type::MakeUnsigned(8);
            const std::uint32_t width = bitType.Representation().Bits;
            const bool isSigned = bitType.IsSigned();

            // bitOffset = indice * largura (em u64).
            const std::uint32_t bitOffsetId = m_Context->NewTempId();
            Exir::Instruction bitOffsetInst;
            bitOffsetInst.Op = Exir::OpCode::Mul;
            bitOffsetInst.ResultTy = ToExirType(addrType);
            bitOffsetInst.DstId = bitOffsetId;
            bitOffsetInst.Operands[0] = idxVal.Val;
            bitOffsetInst.Operands[1] = Exir::Value::MakeConstant(
                static_cast<std::uint64_t>(width), ToExirType(addrType));
            m_Context->Emit(std::move(bitOffsetInst));
            ExpressionLowering::ExprResult bitOffset{
                Exir::Value::MakeTemp(bitOffsetId, ToExirType(addrType)), false };

            // Valor a escrever: coerce para o tipo alvo (mascara implicitamente).
            ExpressionLowering::ExprResult val =
                ExpressionLowering::GetValue(*node.Children[0], *m_Context);
            val = ExpressionLowering::Coerce(val, bitType, *m_Context);

            if (node.CompoundOp)
            {
                // Ler valor atual, aplicar composto, escrever de volta.
                ExpressionLowering::ExprResult current;
                if (width <= 64)
                {
                    const Type u64Type = Type::MakeUnsigned(64);
                    const bool hiddenRet = ExpressionLowering::AbiUsesPointer(
                        u64Type, m_Context->pointerBits);
                    std::uint32_t sretSlotId = 0;
                    Exir::Value sretAddr = Exir::Value::MakeNone();
                    if (hiddenRet)
                    {
                        sretSlotId = m_Context->NewRegionLocal(8);
                        const Exir::Type sretPtrTy = Exir::Type::MakePointer(
                            Exir::Type::MakeUnsigned(8), m_Context->pointerBits);
                        const std::uint32_t addrId = m_Context->NewTempId();
                        Exir::Instruction addrInst;
                        addrInst.Op = Exir::OpCode::Addr;
                        addrInst.ResultTy = sretPtrTy;
                        addrInst.DstId = addrId;
                        addrInst.Operands[0] = Exir::Value::MakeLocal(
                            sretSlotId, ToExirType(Type::MakeUnsigned(8)));
                        m_Context->Emit(std::move(addrInst));
                        sretAddr = Exir::Value::MakeTemp(addrId, sretPtrTy);
                    }

                    const std::uint32_t loadId = m_Context->NewTempId();
                    Exir::Instruction callInst;
                    callInst.Op = Exir::OpCode::Call;
                    callInst.ResultTy = hiddenRet
                        ? Exir::Type::MakePointer(
                            Exir::Type::MakeUnsigned(8), m_Context->pointerBits)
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
                    m_Context->Emit(std::move(callInst));
                    if (hiddenRet)
                    {
                        const std::uint32_t valId = m_Context->NewTempId();
                        Exir::Instruction loadInst;
                        loadInst.Op = Exir::OpCode::Load;
                        loadInst.ResultTy = Exir::Type::MakeUnsigned(64);
                        loadInst.DstId = valId;
                        loadInst.Operands[0] = sretAddr;
                        m_Context->Emit(std::move(loadInst));
                        current = ExpressionLowering::ExprResult{
                            Exir::Value::MakeTemp(valId, Exir::Type::MakeUnsigned(64)), false };
                    }
                    else
                    {
                        current = ExpressionLowering::ExprResult{
                            Exir::Value::MakeTemp(loadId, Exir::Type::MakeUnsigned(64)), false };
                    }
                    current = ExpressionLowering::Coerce(current, bitType, *m_Context);
                }
                else
                {
                    const std::uint32_t scratchBytes = (width + 7) / 8;
                    const std::uint32_t slotId =
                        m_Context->NewRegionLocal(scratchBytes);
                    ExpressionLowering::ExprResult scratchAddr =
                        ExpressionLowering::AddressOfLocal(*m_Context, slotId, bitType);

                    Exir::Instruction readInst;
                    readInst.Op = Exir::OpCode::Call;
                    readInst.ResultTy = Exir::Type::MakeVoid();
                    readInst.Extra = std::make_unique<Exir::InstructionExtra>();
                    readInst.Extra->Text = "rt_bits_read";
                    {
                        std::vector<Exir::Value> args;
                        args.push_back(scratchAddr.Val);
                        args.push_back(Exir::Value::MakeConstant(scratchBytes, Exir::Type::MakeUnsigned(32)));
                        args.push_back(baseVal.Val);
                        args.push_back(bitOffset.Val);
                        args.push_back(Exir::Value::MakeConstant(width, Exir::Type::MakeUnsigned(32)));
                        args.push_back(Exir::Value::MakeConstant(isSigned ? 1u : 0u, Exir::Type::MakeUnsigned(32)));
                        readInst.Extra->Arguments = std::move(args);
                    }
                    m_Context->Emit(std::move(readInst));

                    const std::uint32_t valId = m_Context->NewTempId();
                    Exir::Instruction loadInst;
                    loadInst.Op = Exir::OpCode::Load;
                    loadInst.ResultTy = ToExirType(bitType);
                    loadInst.DstId = valId;
                    loadInst.Operands[0] = scratchAddr.Val;
                    m_Context->Emit(std::move(loadInst));
                    current = ExpressionLowering::ExprResult{
                        Exir::Value::MakeTemp(valId, ToExirType(bitType)), false };
                }

                val = ApplyCompound(
                    current, val, *node.CompoundOp, bitType, *m_Context);
            }

            if (width <= 64)
            {
                // rt_bits_store64(base, bitOffset, width, value)
                Exir::Instruction callInst;
                callInst.Op = Exir::OpCode::Call;
                callInst.ResultTy = Exir::Type::MakeVoid();
                callInst.Extra = std::make_unique<Exir::InstructionExtra>();
                callInst.Extra->Text = "rt_bits_store64";
                {
                    std::vector<Exir::Value> args;
                    args.push_back(baseVal.Val);
                    args.push_back(bitOffset.Val);
                    args.push_back(Exir::Value::MakeConstant(width, Exir::Type::MakeUnsigned(32)));
                    if (ExpressionLowering::AbiUsesPointer(
                            Type::MakeUnsigned(64), m_Context->pointerBits))
                    {
                        val = ExpressionLowering::Coerce(
                            val, Type::MakeUnsigned(64), *m_Context);
                        args.push_back(
                            ExpressionLowering::AddressOfValue(val, *m_Context).Val);
                    }
                    else
                    {
                        args.push_back(val.Val);
                    }
                    callInst.Extra->Arguments = std::move(args);
                }
                m_Context->Emit(std::move(callInst));
            }
            else
            {
                // Escreve o valor na regiao de scratch e copia para o buffer bit a bit.
                const std::uint32_t scratchBytes = (width + 7) / 8;
                const std::uint32_t slotId =
                    m_Context->NewRegionLocal(scratchBytes);
                ExpressionLowering::ExprResult scratchAddr =
                    ExpressionLowering::AddressOfLocal(*m_Context, slotId, bitType);

                Exir::Instruction storeInst;
                storeInst.Op = Exir::OpCode::Store;
                storeInst.ResultTy = ToExirType(bitType);
                storeInst.Operands[0] = val.Val;
                storeInst.Operands[1] = scratchAddr.Val;
                m_Context->Emit(std::move(storeInst));

                Exir::Instruction writeInst;
                writeInst.Op = Exir::OpCode::Call;
                writeInst.ResultTy = Exir::Type::MakeVoid();
                writeInst.Extra = std::make_unique<Exir::InstructionExtra>();
                writeInst.Extra->Text = "rt_bits_write";
                {
                    std::vector<Exir::Value> args;
                    args.push_back(baseVal.Val);
                    args.push_back(bitOffset.Val);
                    args.push_back(Exir::Value::MakeConstant(width, Exir::Type::MakeUnsigned(32)));
                    args.push_back(scratchAddr.Val);
                    writeInst.Extra->Arguments = std::move(args);
                }
                m_Context->Emit(std::move(writeInst));
            }

            return;
        }

        // Um bloco ja decai para o endereco do primeiro byte em contexto de
        // valor; um ponteiro T* e lido e o indice escala por sizeof(T).
        ExpressionLowering::ExprResult baseVal =
            ExpressionLowering::GetValue(*indexNode.Children[0], *m_Context);

        auto idxVal = ExpressionLowering::GetValue(*indexNode.Children[1], *m_Context);

        idxVal = ExpressionLowering::Coerce(idxVal, addrType, *m_Context);

        elemType = indexNode.EvaluatedType;
        if (!elemType.IsValid())
        {
            elemType = Type::MakeUnsigned(8);
        }

        addr = ExpressionLowering::EmitGep(
            baseVal,
            idxVal,
            elemType.GetByteSize(),
            Type::MakePointer(elemType, m_Context->pointerBits),
            *m_Context
        ).Val;
        coerceValue = true;
    }
    // Atribuição por dereferência: *ptr = val
    else if (isDereference)
    {
        auto& unary = static_cast<const UnaryNode&>(*node.Target);
        addr = ExpressionLowering::GetValue(*unary.Children[0], *m_Context).Val;
        elemType = node.EvaluatedType;
        coerceValue = true;
    }
    // Atribuição a campo: s.field = val (o endereco ja inclui o offset)
    else if (targetKind == NodeType::MemberAccess)
    {
        addr = ExpressionLowering::GetAddress(*node.Target, *m_Context).Val;
        elemType = node.Target->EvaluatedType;
        if (!elemType.IsValid())
        {
            elemType = Type::MakeUnsigned(8);
        }
        coerceValue = true;
    }
    // Atribuicao através de um cast: static_cast<T>(buf + K) = v
    // ou static_cast<T*>(buf + K) = v. O endereco e o do operando do cast
    // (o buffer decai para o endereco do primeiro byte).
    else if (targetKind == NodeType::Cast)
    {
        auto& cast = static_cast<const CastNode&>(*node.Target);
        addr = ExpressionLowering::GetValue(*cast.Children[0], *m_Context).Val;

        if (cast.EvaluatedType.IsPointer())
        {
            if (auto pointee = cast.EvaluatedType.Pointee(); pointee && !pointee->IsVoid())
            {
                elemType = *pointee;
            }
            else
            {
                elemType = Type::MakeUnsigned(8);
            }
        }
        else
        {
            elemType = cast.EvaluatedType;
        }
        coerceValue = true;
    }
    else
    {
        const std::string name =
            static_cast<const VariableCallNode&>(*node.Target).Name.Text;

        if (auto slotOpt = m_Context->FindLocalSlot(name); slotOpt.has_value())
        {
            const std::uint32_t slotId = *slotOpt;
            elemType = m_Context->FindLocalType(name);
            if (!elemType.IsValid())
            {
                elemType = node.EvaluatedType;
            }
            if (!elemType.IsValid())
            {
                elemType = Type::MakeUnsigned(8);
            }
            m_Context->localTypes[name] = elemType;

            addr = EmitAddress(
                *m_Context,
                Exir::Value::MakeLocal(slotId, ToExirType(elemType)),
                elemType);
        }
        else
        {
            elemType = node.EvaluatedType;

            // Um 'var' de bloco e uma regiao: o tipo declarado da analise e que
            // diz se a atribuicao copia bytes, nao o tipo do valor a direita.
            if (auto declared = m_Context->LookupType(name);
                declared.has_value() && declared->IsBuffer())
            {
                elemType = *declared;
            }

            if (!elemType.IsValid())
            {
                elemType = Type::MakeUnsigned(8);
            }
            m_Context->localTypes[name] = elemType;

            const std::uint32_t globalId = m_Context->FindOrImportGlobal(name).value_or(0);
            addr = EmitAddress(
                *m_Context,
                m_Context->MakeGlobalValue(globalId, elemType),
                elemType);
        }
    }

    if (!elemType.IsValid())
    {
        elemType = Type::MakeUnsigned(8);
    }

    // Literal agregado anonimo sobre uma struct: materializa cada campo no seu
    // offset, sem passar por GetValue (um agregado nao e um valor nativo).
    if (node.Children[0]->GetType() == NodeType::Aggregate && elemType.IsBuffer())
    {
        EmitAggregateInit(
            *m_Context, addr, static_cast<AggregateNode&>(*node.Children[0]));
        return;
    }

    auto val = ExpressionLowering::GetValue(*node.Children[0], *m_Context);

    // Atribuicao de bloco: o destino e uma regiao, por isso copiam-se bytes
    // da fonte em vez de armazenar um valor no endereco.
    if ((elemType.IsBuffer() || elemType.IsArray()) && targetKind != NodeType::Index && !isDereference)
    {
        const Node& valueNode = *node.Children[0];
        const std::uint32_t capacity = elemType.GetByteSize();
        std::uint32_t bytes = capacity;
        Exir::Value source = val.Val;

        if (valueNode.GetType() == NodeType::Literal)
        {
            const auto& literal = static_cast<const LiteralNode&>(valueNode);
            if (literal.Value.Type != TokenType::String)
            {
                return; // O diagnostico ja pertence a analise semantica.
            }

            bytes = static_cast<std::uint32_t>(
                std::min<std::size_t>(capacity, literal.Value.Text.size()));
        }
        else if (valueNode.EvaluatedType.IsBuffer() || valueNode.EvaluatedType.IsArray())
        {
            bytes = std::min(capacity, valueNode.EvaluatedType.GetByteSize());
        }
        else
        {
            return;
        }

        EmitBlockCopy(*m_Context, addr, source, bytes);
        return;
    }

    // Tipo de armazenamento: para atomic<T>, armazena-se o subtipo T.
    const Type storeTy = elemType.IsAtomic() && elemType.SubType && elemType.SubType->IsValid()
        ? *elemType.SubType : elemType;

    if (node.CompoundOp)
    {
        const std::uint32_t currentId = m_Context->NewTempId();
        Exir::Instruction loadInst;
        loadInst.Op = elemType.IsAtomic() ? Exir::OpCode::AtomicLoad : Exir::OpCode::Load;
        loadInst.ResultTy = ToExirType(storeTy);
        loadInst.DstId = currentId;
        loadInst.Operands[0] = addr;
        m_Context->Emit(std::move(loadInst));

        val = ApplyCompound(
            ExpressionLowering::ExprResult{ Exir::Value::MakeTemp(currentId, ToExirType(storeTy)), false },
            val,
            *node.CompoundOp,
            storeTy,
            *m_Context
        );
    }
    else if (coerceValue || NeedsValueConversion(val.Val.Ty, storeTy))
    {
        val = ExpressionLowering::Coerce(val, storeTy, *m_Context);
    }

    Exir::Instruction storeInst;
    storeInst.Op = elemType.IsAtomic() ? Exir::OpCode::AtomicStore : Exir::OpCode::Store;
    storeInst.ResultTy = ToExirType(storeTy);
    storeInst.Operands[0] = val.Val;
    storeInst.Operands[1] = addr;
    m_Context->Emit(std::move(storeInst));
}

void Lowering::LowerReturn(const ReturnNode& node)
{
    Exir::Instruction retInst;
    retInst.Op = Exir::OpCode::Ret;

    if (!node.Children.empty() && node.Children[0])
    {
        auto val = ExpressionLowering::GetValue(*node.Children[0], *m_Context);

        // Emite unlock() de todos os locks estruturais ativos antes do return.
        for (auto it = m_Context->lockCleanupStack.rbegin();
             it != m_Context->lockCleanupStack.rend(); ++it)
        {
            Exir::Instruction unlockCall;
            unlockCall.Op = Exir::OpCode::Call;
            unlockCall.ResultTy = Exir::Type::MakeVoid();
            unlockCall.DstId = m_Context->NewTempId();
            unlockCall.Extra = std::make_unique<Exir::InstructionExtra>();
            unlockCall.Extra->Text = it->UnlockFuncName;
            unlockCall.Extra->Arguments.push_back(it->Arg);
            m_Context->Emit(std::move(unlockCall));
        }

        // Retorno por ponteiro oculto (sret): GetValue devolve o endereco da
        // regiao de origem; copia os bytes para o destino do chamador e
        // termina com 'ret void'.
        if (m_Context->currentSretSlot)
        {
            // Um escalar pode chegar com uma representacao mais estreita do que
            // o tipo declarado (um literal, por exemplo). A copia e feita com a
            // largura do retorno, por isso converte-se primeiro.
            if (m_Context->currentSretType.IsValid() &&
                !ExpressionLowering::IsAggregateValue(m_Context->currentSretType) &&
                val.Val.Ty != ToExirType(m_Context->currentSretType))
            {
                val = ExpressionLowering::Coerce(
                    val, m_Context->currentSretType, *m_Context);
            }

            const Exir::Value dst = LoadLocalPointer(
                *m_Context,
                *m_Context->currentSretSlot,
                Exir::Type::MakePointer(
                    Exir::Type::MakeUnsigned(8), m_Context->pointerBits));

            // Agregados ja chegam como ponteiro para a regiao de origem; um
            // escalar largo e uma regiao e precisa do endereco do seu slot.
            Exir::Value src = val.Val;
            if (m_Context->currentSretType.IsValid() &&
                !ExpressionLowering::IsAggregateValue(m_Context->currentSretType))
            {
                src = ExpressionLowering::AddressOfValue(val, *m_Context).Val;
            }

            ExpressionLowering::EmitRegionCopy(
                *m_Context, dst, src, m_Context->currentSretBytes);

            // ABI C: funcoes com sret devolvem o proprio ponteiro sret em rax.
            retInst.ResultTy = dst.Ty;
            retInst.Operands[0] = dst;
            m_Context->Emit(std::move(retInst));
            return;
        }

        // Struct pequena por valor: GetValue devolve o endereco da regiao; le
        // os bytes crus como carrier inteiro e retorna-os no registo.
        if (ExpressionLowering::IsStructValue(node.Children[0]->EvaluatedType))
        {
            val = ExpressionLowering::LoadStructCarrier(
                val.Val, node.Children[0]->EvaluatedType, *m_Context);
        }

        retInst.ResultTy = val.Val.Ty;
        retInst.Operands[0] = val.Val;
    }

    m_Context->Emit(std::move(retInst));
}

void Lowering::LowerIf(const IfNode& node)
{
    if (node.ComptimeTaken.has_value())
    {
        Node* branch = *node.ComptimeTaken ? node.Then.get() : node.Else.get();
        if (branch)
        {
            LowerStatements(static_cast<const BlockNode&>(*branch).Statements);
        }
        if (m_Context->CurrentBlock && m_Context->CurrentBlock->Terminator.IsTerminator())
        {
            Exir::BasicBlock* afterBb = m_Context->CreateBlock("if.comptime_after");
            m_Context->SetInsertPoint(afterBb);
        }
        return;
    }

    auto cond = ExpressionLowering::GetValue(*node.Condition, *m_Context);

    Exir::BasicBlock* thenBb = m_Context->CreateBlock("if.then");
    Exir::BasicBlock* elseBb = node.Else ? m_Context->CreateBlock("if.else") : nullptr;
    Exir::BasicBlock* mergeBb = m_Context->CreateBlock("if.merge");

    // cbr u1 %cond, label %then, label %else_or_merge
    Exir::Instruction cbrInst;
    cbrInst.Op = Exir::OpCode::CBr;
    cbrInst.Operands[0] = cond.Val;
    cbrInst.Operands[1] = Exir::Value::MakeBlock(thenBb->Id);
    cbrInst.Operands[2] = Exir::Value::MakeBlock(elseBb ? elseBb->Id : mergeBb->Id);
    m_Context->Emit(std::move(cbrInst));

    // Then
    m_Context->SetInsertPoint(thenBb);
    if (node.Then)
    {
        LowerStatements(static_cast<const BlockNode&>(*node.Then).Statements);
    }
    if (m_Context->CurrentBlock && !m_Context->CurrentBlock->Terminator.IsTerminator())
    {
        Exir::Instruction brInst;
        brInst.Op = Exir::OpCode::Br;
        brInst.Operands[0] = Exir::Value::MakeBlock(mergeBb->Id);
        m_Context->Emit(std::move(brInst));
    }

    // Else (se houver)
    if (elseBb)
    {
        m_Context->SetInsertPoint(elseBb);
        if (node.Else)
        {
            LowerStatements(static_cast<const BlockNode&>(*node.Else).Statements);
        }
        if (m_Context->CurrentBlock && !m_Context->CurrentBlock->Terminator.IsTerminator())
        {
            Exir::Instruction brInst;
            brInst.Op = Exir::OpCode::Br;
            brInst.Operands[0] = Exir::Value::MakeBlock(mergeBb->Id);
            m_Context->Emit(std::move(brInst));
        }
    }

    m_Context->SetInsertPoint(mergeBb);
}

void Lowering::LowerWhile(const WhileNode& node)
{
    Exir::BasicBlock* condBb = m_Context->CreateBlock("while.cond");
    Exir::BasicBlock* bodyBb = m_Context->CreateBlock("while.body");
    Exir::BasicBlock* exitBb = m_Context->CreateBlock("while.exit");

    // br label %cond
    Exir::Instruction brInst;
    brInst.Op = Exir::OpCode::Br;
    brInst.Operands[0] = Exir::Value::MakeBlock(condBb->Id);
    m_Context->Emit(std::move(brInst));

    // Cond
    m_Context->SetInsertPoint(condBb);
    auto cond = ExpressionLowering::GetValue(*node.Condition, *m_Context);
    Exir::Instruction cbrInst;
    cbrInst.Op = Exir::OpCode::CBr;
    cbrInst.Operands[0] = cond.Val;
    cbrInst.Operands[1] = Exir::Value::MakeBlock(bodyBb->Id);
    cbrInst.Operands[2] = Exir::Value::MakeBlock(exitBb->Id);
    m_Context->Emit(std::move(cbrInst));

    // Body
    m_Context->loopStack.push_back({ exitBb, condBb });
    m_Context->SetInsertPoint(bodyBb);
    if (node.Body)
    {
        LowerStatements(static_cast<const BlockNode&>(*node.Body).Statements);
    }
    if (m_Context->CurrentBlock && !m_Context->CurrentBlock->Terminator.IsTerminator())
    {
        Exir::Instruction loopBr;
        loopBr.Op = Exir::OpCode::Br;
        loopBr.Operands[0] = Exir::Value::MakeBlock(condBb->Id);
        m_Context->Emit(std::move(loopBr));
    }
    m_Context->loopStack.pop_back();

    m_Context->SetInsertPoint(exitBb);
}

void Lowering::LowerFor(const ForNode& node)
{
    if (node.Init)
    {
        std::vector<NodePtr> initStmts;
        initStmts.push_back(NodePtr(const_cast<Node*>(node.Init.get())));
        LowerStatements(initStmts);
        initStmts[0].release();
    }

    Exir::BasicBlock* condBb = m_Context->CreateBlock("for.cond");
    Exir::BasicBlock* bodyBb = m_Context->CreateBlock("for.body");
    Exir::BasicBlock* stepBb = m_Context->CreateBlock("for.step");
    Exir::BasicBlock* exitBb = m_Context->CreateBlock("for.exit");

    Exir::Instruction brInst;
    brInst.Op = Exir::OpCode::Br;
    brInst.Operands[0] = Exir::Value::MakeBlock(condBb->Id);
    m_Context->Emit(std::move(brInst));

    // Cond
    m_Context->SetInsertPoint(condBb);
    if (node.Condition)
    {
        auto cond = ExpressionLowering::GetValue(*node.Condition, *m_Context);
        Exir::Instruction cbrInst;
        cbrInst.Op = Exir::OpCode::CBr;
        cbrInst.Operands[0] = cond.Val;
        cbrInst.Operands[1] = Exir::Value::MakeBlock(bodyBb->Id);
        cbrInst.Operands[2] = Exir::Value::MakeBlock(exitBb->Id);
        m_Context->Emit(std::move(cbrInst));
    }
    else
    {
        Exir::Instruction loopBr;
        loopBr.Op = Exir::OpCode::Br;
        loopBr.Operands[0] = Exir::Value::MakeBlock(bodyBb->Id);
        m_Context->Emit(std::move(loopBr));
    }

    // Body
    m_Context->loopStack.push_back({ exitBb, stepBb, m_Context->lockCleanupStack.size() });
    m_Context->SetInsertPoint(bodyBb);
    if (node.Body)
    {
        LowerStatements(static_cast<const BlockNode&>(*node.Body).Statements);
    }
    if (m_Context->CurrentBlock && !m_Context->CurrentBlock->Terminator.IsTerminator())
    {
        Exir::Instruction brStep;
        brStep.Op = Exir::OpCode::Br;
        brStep.Operands[0] = Exir::Value::MakeBlock(stepBb->Id);
        m_Context->Emit(std::move(brStep));
    }
    m_Context->loopStack.pop_back();

    // Step
    m_Context->SetInsertPoint(stepBb);
    if (node.Step)
    {
        std::vector<NodePtr> stepStmts;
        stepStmts.push_back(NodePtr(const_cast<Node*>(node.Step.get())));
        LowerStatements(stepStmts);
        stepStmts[0].release();
    }
    Exir::Instruction brCond;
    brCond.Op = Exir::OpCode::Br;
    brCond.Operands[0] = Exir::Value::MakeBlock(condBb->Id);
    m_Context->Emit(std::move(brCond));

    m_Context->SetInsertPoint(exitBb);
}

void Lowering::LowerBreakContinue(const Node& node)
{
    // O alvo nao vive no no, vive na pilha de loops do lowering: 'break' salta
    // para a saida do loop mais interno, 'continue' para o passo (for) ou para
    // a reavaliacao da condicao (while).
    const LoweringContext::LoopTargets* loop = m_Context->InnerLoop();
    if (!loop)
    {
        return;
    }

    Exir::BasicBlock* target = node.GetType() == NodeType::Break ? loop->BreakBlock : loop->ContinueBlock;
    if (!target)
    {
        return;
    }

    // Emite unlock() para locks estruturais abertos dentro do loop antes de
    // saltar com break/continue (sem alterar a pilha para os ramos seguintes).
    for (std::size_t i = m_Context->lockCleanupStack.size(); i > loop->LockDepth; --i)
    {
        const auto& cleanup = m_Context->lockCleanupStack[i - 1];
        Exir::Instruction unlockCall;
        unlockCall.Op = Exir::OpCode::Call;
        unlockCall.ResultTy = Exir::Type::MakeVoid();
        unlockCall.DstId = m_Context->NewTempId();
        unlockCall.Extra = std::make_unique<Exir::InstructionExtra>();
        unlockCall.Extra->Text = cleanup.UnlockFuncName;
        unlockCall.Extra->Arguments.push_back(cleanup.Arg);
        m_Context->Emit(std::move(unlockCall));
    }

    Exir::Instruction brInst;
    brInst.Op = Exir::OpCode::Br;
    brInst.Operands[0] = Exir::Value::MakeBlock(target->Id);
    m_Context->Emit(std::move(brInst));

    // O bloco ficou fechado e o backend emite as instrucoes antes do terminator:
    // o que se seguir ao salt tem de cair num bloco novo, senao executava-se
    // antes do proprio salt.
    m_Context->SetInsertPoint(m_Context->CreateBlock("dead"));
}

void Lowering::LowerExpression(Node& node)
{
    ExpressionLowering::GetValue(node, *m_Context);
}

} // namespace Emux
