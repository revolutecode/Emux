#pragma once

#include "Emux/Exir/Exir.hpp"
#include "Emux/Generator/IGenerator.hpp"
#include "Emux/Core/Arch.hpp"

#include <cstdint>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <vector>

namespace Emux
{

struct StackSlots
{
    enum class FrameMode
    {
        FramePointer,   // [rbp/ebp - N] (comportamento atual)
        StackPointer    // [rsp/esp + frameSize + offset] (sem frame pointer)
    };

    int Used = 0;
    int FrameSize = 0;
    FrameMode Mode = FrameMode::FramePointer;
    std::unordered_map<std::uint32_t, int> LocalOffsets; // Mapeia por Local Slot ID
    std::unordered_map<std::uint32_t, int> TempOffsets;  // Mapeia por Temp ID

    int AllocateLocal(std::uint32_t id, int bytes = 8)
    {
        if (auto it = LocalOffsets.find(id); it != LocalOffsets.end())
        {
            return it->second;
        }

        const int size = bytes > 8 ? ((bytes + 7) & ~7) : 8;
        Used += size;
        const int offset = -Used;
        LocalOffsets[id] = offset;
        return offset;
    }

    int AllocateTemp(std::uint32_t id, int bytes = 8)
    {
        if (auto it = TempOffsets.find(id); it != TempOffsets.end())
        {
            return it->second;
        }

        const int size = bytes > 8 ? ((bytes + 7) & ~7) : 8;
        Used += size;
        const int offset = -Used;
        TempOffsets[id] = offset;
        return offset;
    }

    int Allocate(std::uint32_t id, int bytes = 8)
    {
        return AllocateTemp(id, bytes);
    }

    int GetLocal(std::uint32_t id) const
    {
        if (auto it = LocalOffsets.find(id); it != LocalOffsets.end())
        {
            return it->second;
        }
        return 0;
    }

    int GetTemp(std::uint32_t id) const
    {
        if (auto it = TempOffsets.find(id); it != TempOffsets.end())
        {
            return it->second;
        }
        return 0;
    }

    int Get(std::uint32_t id) const
    {
        return GetTemp(id);
    }

    int GetValue(const Exir::Value& val) const
    {
        if (val.Kind == Exir::ValueKind::LocalSlot)
        {
            return GetLocal(val.Id);
        }
        return GetTemp(val.Id);
    }

    // Operando de memória para um deslocamento negativo (local/temp).
    // `frameSize` é o tamanho total da frame (incluindo shadow space).
    // Em StackPointer, o deslocamento é relativo a rsp: [rsp + frameSize + offset].
    std::string MemAt(int offset, int frameSize) const
    {
        if (Mode == FrameMode::StackPointer)
        {
            const int rspOffset = frameSize + offset;
            if (rspOffset == 0) return "[rsp]";
            return rspOffset < 0
                ? "[rsp - " + std::to_string(-rspOffset) + "]"
                : "[rsp + " + std::to_string(rspOffset) + "]";
        }

        if (offset == 0) return "[rbp]";
        return offset < 0
            ? "[rbp - " + std::to_string(-offset) + "]"
            : "[rbp + " + std::to_string(offset) + "]";
    }
};

// Coleta os IDs de LocalSlot que realmente precisam de armazenamento na stack
// (parametros de entrada, [[frame]] e slots referenciados na Exir restante).
std::unordered_set<std::uint32_t> CollectReferencedLocalIds(const Exir::Function& function);

class NasmGeneratorBase : public IGenerator
{
public:
    explicit NasmGeneratorBase(Architecture arch);
    ~NasmGeneratorBase() override = default;

    int GenerateModule(const Exir::Ir& module, const std::filesystem::path& output) override;
    int Generate(std::string_view code, const std::filesystem::path& output) override;

    void SetOptLevel(unsigned level) override { m_OptLevel = level; }

    virtual std::string TranslateModule(const Exir::Ir& module);

protected:
    virtual void EmitFunction(std::ostringstream& text, const Exir::Function& function) = 0;
    virtual void EmitArchHelpers(std::ostringstream& text) = 0;

    // Símbolo de dados/função/alias com a decoração da arquitetura.
    std::string GlobalSymbol(std::string_view name) const;

    // Label de um GlobalRef: @global_<id> para os definidos neste módulo,
    // símbolo decorado para os que vêm de outro ficheiro do projeto.
    std::string GlobalLabel(const Exir::Value& value) const;

    // Símbolo de que o código gerado precisa mas que o módulo não define:
    // as rotinas do runtime numérico entram assim no bloco 'extern'.
    void AddExtern(std::string_view symbol);

    // Busca o nome real de uma função de runtime no módulo atual.
    // Se a função existir no módulo (injetada), retorna o nome com sufixo do módulo.
    // Caso contrário, retorna o nome base (para compatibilidade).
    std::string GetRuntimeFunctionName(std::string_view baseName) const;

    Architecture m_Arch;
    std::uint32_t m_PointerBits;
    unsigned m_OptLevel = 0;
    const Exir::Ir* m_CurrentModule = nullptr;
    const Exir::Function* m_CurrentFunction = nullptr;

private:
    std::set<std::string> m_AutoExterns;
    std::set<std::string> m_DefinedSymbols; // Simbolos definidos neste modulo
    bool m_RuntimeInjected = false;         // Flag: runtime Emux injetado
};

} // namespace Emux
