#include "Emux/Exir/ExirPrinter.hpp"

#include <iomanip>
#include <sstream>

namespace Emux::Exir
{

namespace
{

std::string_view OpCodeToString(OpCode op)
{
    switch (op)
    {
        case OpCode::Addr: return "addr";
        case OpCode::Alloca: return "alloca";
        case OpCode::Load: return "load";
        case OpCode::Store: return "store";
        case OpCode::Gep: return "gep";
        case OpCode::Memcpy: return "memcpy";
        case OpCode::Memset: return "memset";
        case OpCode::Memcmp: return "memcmp";

        case OpCode::Add: return "add";
        case OpCode::Sub: return "sub";
        case OpCode::Mul: return "mul";
        case OpCode::UDiv: return "udiv";
        case OpCode::SDiv: return "sdiv";
        case OpCode::URem: return "urem";
        case OpCode::SRem: return "srem";
        case OpCode::And: return "and";
        case OpCode::Or: return "or";
        case OpCode::Xor: return "xor";
        case OpCode::Shl: return "shl";
        case OpCode::LShr: return "lshr";
        case OpCode::AShr: return "ashr";

        case OpCode::Neg: return "neg";
        case OpCode::Not: return "not";

        case OpCode::CmpEq: return "cmp eq";
        case OpCode::CmpNe: return "cmp ne";
        case OpCode::CmpUlt: return "cmp ult";
        case OpCode::CmpSlt: return "cmp slt";
        case OpCode::CmpUle: return "cmp ule";
        case OpCode::CmpSle: return "cmp sle";
        case OpCode::CmpUgt: return "cmp ugt";
        case OpCode::CmpSgt: return "cmp sgt";
        case OpCode::CmpUge: return "cmp uge";
        case OpCode::CmpSge: return "cmp sge";

        case OpCode::Trunc: return "trunc";
        case OpCode::ZExt: return "zext";
        case OpCode::SExt: return "sext";
        case OpCode::BitCast: return "bitcast";
        case OpCode::Conv: return "conv";

        case OpCode::Extract: return "extract";
        case OpCode::Insert: return "insert";

        case OpCode::AtomicLoad: return "atomic_load";
        case OpCode::AtomicStore: return "atomic_store";
        case OpCode::AtomicExchange: return "atomic_exchange";
        case OpCode::AtomicCas: return "atomic_cas";
        case OpCode::Fence: return "fence";

        case OpCode::Br: return "br";
        case OpCode::CBr: return "cbr";
        case OpCode::Switch: return "switch";
        case OpCode::Select: return "select";
        case OpCode::Ret: return "ret";
        case OpCode::Unreachable: return "unreachable";

        case OpCode::Call: return "call";
        case OpCode::CallPtr: return "call_ptr";
        case OpCode::Asm: return "asm";
        case OpCode::Trap: return "trap";
    }
    return "unknown";
}

} // namespace

void Printer::Print(const Value& val, std::ostream& out)
{
    switch (val.Kind)
    {
        case ValueKind::None:
            out << "none";
            break;
        case ValueKind::Temp:
            out << "%t" << val.Id;
            break;
        case ValueKind::Constant:
            if (val.Ty.IsSigned())
            {
                out << val.SImm;
            }
            else
            {
                out << val.Imm;
            }
            break;
        case ValueKind::GlobalRef:
            out << "@global_" << val.Id;
            break;
        case ValueKind::External:
            out << "@external_" << val.Id;
            break;
        case ValueKind::LocalSlot:
            out << '%' << "local_" << val.Id;
            break;
        case ValueKind::BlockRef:
            out << "label %bb_" << val.Id;
            break;
    }
}

void Printer::Print(const Instruction& inst, std::ostream& out)
{
    // Se a instrucao produz um destino (%tN = ...)
    if (inst.ResultTy.IsValid() && inst.Op != OpCode::Store &&
        inst.Op != OpCode::AtomicStore &&
        inst.Op != OpCode::Memcpy && inst.Op != OpCode::Memset &&
        !inst.IsTerminator())
    {
        out << "%t" << inst.DstId << " = ";
    }

    out << OpCodeToString(inst.Op);

    // Qualificador de acesso volatil para loads/stores.
    if ((inst.Op == OpCode::Load || inst.Op == OpCode::Store) &&
        inst.Extra && inst.Extra->IsVolatile)
    {
        out << " volatile";
    }

    // Tipo de resultado quando aplicavel
    if (inst.ResultTy.IsValid())
    {
        out << ' ' << inst.ResultTy.ToString();
    }

    // Impressao de operandos por opcode
    switch (inst.Op)
    {
        case OpCode::Br:
            out << " label %bb_" << inst.Operands[0].Id;
            break;

        case OpCode::CBr:
            out << " u1 ";
            Print(inst.Operands[0], out);
            out << ", label %bb_" << inst.Operands[1].Id
                << ", label %bb_" << inst.Operands[2].Id;
            break;

        case OpCode::Ret:
            if (inst.Operands[0].Kind != ValueKind::None)
            {
                out << ' ';
                Print(inst.Operands[0], out);
            }
            break;

        case OpCode::Store:
            out << ' ';
            Print(inst.Operands[0], out); // valor
            out << ", ";
            Print(inst.Operands[1], out); // destino
            break;

        case OpCode::Load:
            out << ", ";
            Print(inst.Operands[0], out); // ponteiro
            break;

        case OpCode::Gep:
            out << ' ';
            Print(inst.Operands[0], out); // base
            out << ", ";
            Print(inst.Operands[1], out); // indice em elementos
            out << ", ";
            Print(inst.Operands[2], out); // bytes por elemento
            break;

        case OpCode::Memcpy:
        case OpCode::Memcmp:
            out << ' ';
            Print(inst.Operands[0], out);
            out << ", ";
            Print(inst.Operands[1], out);
            out << ", ";
            Print(inst.Operands[2], out);
            break;

        case OpCode::Memset:
            out << ' ';
            Print(inst.Operands[0], out);
            out << ", ";
            Print(inst.Operands[1], out);
            out << ", ";
            Print(inst.Operands[2], out);
            break;

        // Conversoes: o tipo de origem pertence a instrucao. O resultado so
        // diz para onde se vai, e entre classes numericas isso nao se deduz.
        case OpCode::Trunc:
        case OpCode::ZExt:
        case OpCode::SExt:
        case OpCode::BitCast:
        case OpCode::Conv:
            if (inst.Operands[0].Kind != ValueKind::None)
            {
                out << ' ' << inst.Operands[0].Ty.ToString() << ' ';
                Print(inst.Operands[0], out);
            }
            break;

        case OpCode::Call:
            if (inst.Extra)
            {
                out << " @" << inst.Extra->Text << " (";
                for (std::size_t i = 0; i < inst.Extra->Arguments.size(); ++i)
                {
                    if (i > 0) out << ", ";
                    out << inst.Extra->Arguments[i].Ty.ToString() << ' ';
                    Print(inst.Extra->Arguments[i], out);
                }
                out << ')';
            }
            break;

        case OpCode::CallPtr:
            out << ' ';
            Print(inst.Operands[0], out); // ponteiro do callee
            if (inst.Extra)
            {
                out << " (";
                for (std::size_t i = 0; i < inst.Extra->Arguments.size(); ++i)
                {
                    if (i > 0) out << ", ";
                    out << inst.Extra->Arguments[i].Ty.ToString() << ' ';
                    Print(inst.Extra->Arguments[i], out);
                }
                out << ')';
            }
            break;

        case OpCode::Addr:
            if (inst.Extra && !inst.Extra->Text.empty())
            {
                out << " @" << inst.Extra->Text;
            }
            else if (inst.Operands[0].Kind != ValueKind::None)
            {
                out << ' ';
                Print(inst.Operands[0], out);
            }
            break;

        case OpCode::AtomicCas:
            out << ' ';
            Print(inst.Operands[0], out); // ponteiro
            out << ", ";
            Print(inst.Operands[1], out); // esperado
            out << ", ";
            Print(inst.Operands[2], out); // desejado
            break;

        case OpCode::Select:
            out << ' ';
            Print(inst.Operands[0], out); // condicao
            out << ", ";
            Print(inst.Operands[1], out); // valor verdadeiro
            out << ", ";
            Print(inst.Operands[2], out); // valor falso
            break;

        case OpCode::Switch:
            out << ' ';
            Print(inst.Operands[0], out); // seletor
            out << ", label %bb_" << inst.Operands[1].Id; // destino por omissao
            if (inst.Extra)
            {
                const auto& args = inst.Extra->Arguments;
                for (std::size_t i = 0; i + 1 < args.size(); i += 2)
                {
                    out << ", ";
                    Print(args[i], out);
                    out << " -> label %bb_" << args[i + 1].Id;
                }
            }
            break;

        case OpCode::Asm:
            if (inst.Extra && !inst.Extra->Text.empty())
            {
                out << " " << inst.Extra->Text;
            }
            break;

        default:
            // Binarias normais: op <T> %a, %b
            if (inst.Operands[0].Kind != ValueKind::None)
            {
                out << ' ';
                Print(inst.Operands[0], out);
            }
            if (inst.Operands[1].Kind != ValueKind::None)
            {
                out << ", ";
                Print(inst.Operands[1], out);
            }
            break;
    }

    if (inst.SourceLine > 0)
    {
        out << "  ; !dbg line " << inst.SourceLine;
    }
}

void Printer::Print(const BasicBlock& block, std::ostream& out)
{
    out << "bb_" << block.Id;
    if (!block.Name.empty())
    {
        out << " ; " << block.Name;
    }
    out << ":\n";

    for (const auto& inst : block.Instructions)
    {
        out << "    ";
        Print(inst, out);
        out << '\n';
    }

    // Terminador obrigatorio
    out << "    ";
    Print(block.Terminator, out);
    out << '\n';
}

void Printer::Print(const Function& function, std::ostream& out)
{
    out << "func @" << function.Name << " : " << function.ReturnType.ToString() << " (";
    for (std::size_t i = 0; i < function.Parameters.size(); ++i)
    {
        if (i > 0) out << ", ";
        out << function.Parameters[i].Ty.ToString() << " %" << function.Parameters[i].Name;
    }
    out << ") {\n";

    // Declaracao dos slots locais
    for (const auto& local : function.Locals)
    {
        out << "    local %local_" << local.Id << " : " << local.Ty.ToString()
            << " ; " << local.Name << '\n';
    }

    if (!function.Locals.empty() && !function.Blocks.empty())
    {
        out << '\n';
    }

    // Blocos basicos
    for (const auto& block : function.Blocks)
    {
        if (block)
        {
            Print(*block, out);
        }
    }

    out << "}\n";
}

void Printer::Print(const Ir& ir, std::ostream& out)
{
    out << "; Ir: " << ir.Name << " (pointer_bits=" << ir.TargetPointerBits << ")\n\n";

    for (const auto& import : ir.Imports)
    {
        out << "import " << import.Name << " = \"" << import.Symbol << "\"\n";
    }

    for (const auto& global : ir.Globals)
    {
        out << (global.IsConst ? "const " : "global ")
            << "@global_" << global.Id << " (" << global.Name << ") : "
            << global.Ty.ToString();
        if (!global.InitialData.empty())
        {
            out << " [ " << global.InitialData.size() << " bytes ]";
        }
        out << '\n';
    }

    for (const auto& external : ir.ExternalFunctions)
    {
        out << "extern " << external << '\n';
    }

    if (!ir.Globals.empty() || !ir.Imports.empty() ||
        !ir.ExternalFunctions.empty())
    {
        out << '\n';
    }

    for (const auto& function : ir.Functions)
    {
        if (function)
        {
            Print(*function, out);
            out << '\n';
        }
    }
}

std::string Printer::ToString(const Ir& ir)
{
    std::ostringstream ss;
    Print(ir, ss);
    return ss.str();
}

std::string Printer::ToString(const Function& function)
{
    std::ostringstream ss;
    Print(function, ss);
    return ss.str();
}

std::string Printer::ToString(const BasicBlock& block)
{
    std::ostringstream ss;
    Print(block, ss);
    return ss.str();
}

std::string Printer::ToString(const Instruction& inst)
{
    std::ostringstream ss;
    Print(inst, ss);
    return ss.str();
}

std::string Printer::ToString(const Value& val)
{
    std::ostringstream ss;
    Print(val, ss);
    return ss.str();
}

} // namespace Emux::Exir
