#pragma once

#include "Emux/Compiler/Semantic/FunctionSignature.hpp"
#include "Emux/Compiler/SourceLocation.hpp"
#include "Emux/Compiler/Semantic/Type.hpp"
#include "Emux/Exir/Exir.hpp"
#include "Emux/Lowering/ExirTypeAdapter.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

class LoweringContext
{
public:
    std::uint32_t pointerBits = 64;

    // IR do Module sob construcao. O Lowering escreve diretamente no
    // Module::Ir, sem uma copia intermedia.
    Exir::Ir* CurrentModule = nullptr;

    // Prepara o contexto para construir a IR de um modulo, limpando todo o
    // estado de modulo e de funcao antes de o Lowering comecar.
    void Begin(Exir::Ir& ir, std::uint32_t bits)
    {
        CurrentModule = &ir;
        pointerBits = bits;
        CurrentFunction = nullptr;
        CurrentBlock = nullptr;
        tempCounter = 0;
        blockCounter = 0;
        localCounter = 0;
        globalCounter = 0;
        currentLocation = SourceLocation{};
        currentLocation.Line = 0;
        currentLocation.Column = 0;
        loopStack.clear();
        funcName.clear();
        funcRet = Type{};
        currentSretSlot.reset();
        currentSretBytes = 0;
        currentSretType = Type::MakeInvalid();
        globalTypes = nullptr;
        functionSignatures.clear();
        localSlotIds.clear();
        localTypes.clear();
        vlaLengthSlots.clear();
        globalIds.clear();
        externGlobalIds.clear();
        externalGlobalIdSet.clear();
        externGlobalCounter = 0;
        calledFunctions.clear();
        threadThunkCounter = 0;
        importSymbols.clear();
        stringLabels.clear();
        wideConstantIds.clear();
    }

    // Funcao e bloco basico atuais
    Exir::Function* CurrentFunction = nullptr;
    Exir::BasicBlock* CurrentBlock = nullptr;

    std::uint32_t tempCounter = 0;
    std::uint32_t blockCounter = 0;
    std::uint32_t localCounter = 0;
    std::uint32_t globalCounter = 0;

    // Localizacao do statement em construcao. Cada instrucao emitida herda-a
    // quando nao traz uma localizacao propria, o que da ao sidecar .exir o
    // rasto minimo ate ao codigo-fonte.
    SourceLocation currentLocation;

    void SetLocation(const SourceLocation& location)
    {
        currentLocation = location;
    }

    // Alvos de break/continue para loops (BasicBlock pointers)
    struct LoopTargets
    {
        Exir::BasicBlock* BreakBlock = nullptr;
        Exir::BasicBlock* ContinueBlock = nullptr;
        std::size_t LockDepth = 0;
    };
    std::vector<LoopTargets> loopStack;

    // Pilha de locks estruturais ativos para emitir unlock() em
    // return / break / continue / fim do bloco (decisao Q20).
    struct LockCleanup
    {
        std::string UnlockFuncName;
        Exir::Value Arg;
        bool TakesPointer = false;
    };
    std::vector<LockCleanup> lockCleanupStack;

    const LoopTargets* InnerLoop() const
    {
        return loopStack.empty() ? nullptr : &loopStack.back();
    }

    std::string funcName;
    Type funcRet;

    const std::unordered_map<std::string, Type>* globalTypes = nullptr;
    std::unordered_map<std::string, const FunctionSignature*> functionSignatures;

    // Mapeamento de nomes de variaveis locais para seus IDs de slot e tipos
    std::unordered_map<std::string, std::uint32_t> localSlotIds;
    std::unordered_map<std::string, Type> localTypes;

    // Mapeamento de nomes de variaveis globais para seus IDs
    std::unordered_map<std::string, std::uint32_t> globalIds;

    // Globais declarados noutro ficheiro do projecto. O contador e proprio e
    // ValueKind::External distingue-os dos globais locais; nao e preciso
    // reservar um intervalo de IDs.
    std::unordered_map<std::string, std::uint32_t> externGlobalIds;
    std::unordered_set<std::uint32_t> externalGlobalIdSet;
    std::uint32_t externGlobalCounter = 0;

    // Simbolos de chamada que o lowering viu. No fim do modulo, os que nao
    // foram definidos aqui nem sao imports tornam-se ExternalFunctions.
    std::unordered_set<std::string> calledFunctions;

    // Contador de thunks de thread gerados no modulo corrente.
    std::uint32_t threadThunkCounter = 0;

    // Um ID de global pode pertencer a este modulo ou a outro: o ValueKind
    // certo vem daqui, nunca da magnitude do ID.
    Exir::Value MakeGlobalValue(std::uint32_t id, const Type& ty) const
    {
        if (externalGlobalIdSet.contains(id))
        {
            return Exir::Value::MakeExternal(id, LoweringDetail::ToExirType(ty));
        }
        return Exir::Value::MakeGlobal(id, LoweringDetail::ToExirType(ty));
    }

    // Nome cru, nome IR e nome sem namespace: os tres podem aparecer numa
    // referencia, consoante a forma como a declaracao foi recolhida.
    std::optional<std::uint32_t> FindOrImportGlobal(const std::string& name)
    {
        if (auto id = FindGlobalId(name); id.has_value())
        {
            return id;
        }

        const std::string irName = ReplaceDoublePoints(name);
        const std::size_t lastColon = name.rfind("::");
        const std::string base = lastColon == std::string::npos
            ? std::string()
            : name.substr(lastColon + 2);

        for (const std::string& key : { name, irName, base })
        {
            if (auto it = externGlobalIds.find(key); it != externGlobalIds.end())
            {
                return it->second;
            }
        }

        if (!globalTypes)
        {
            return std::nullopt;
        }

        auto decl = globalTypes->find(name);
        if (decl == globalTypes->end()) decl = globalTypes->find(irName);
        if (decl == globalTypes->end()) decl = globalTypes->find(base);
        if (decl == globalTypes->end())
        {
            return std::nullopt;
        }

        Exir::Global g;
        g.Id = externGlobalCounter++;
        g.Name = irName;
        g.Ty = LoweringDetail::ToExirType(decl->second);
        g.ByteSize = decl->second.IsValid() ? decl->second.GetByteSize() : 0;

        const std::uint32_t id = g.Id;
        externGlobalIds.emplace(name, id);
        externGlobalIds.emplace(irName, id);
        externalGlobalIdSet.insert(id);
        if (CurrentModule)
        {
            CurrentModule->ExternalGlobals.push_back(std::move(g));
        }
        return id;
    }

    // Mapeamento de funcoes importadas para seus simbolos nativos externos
    std::unordered_map<std::string, std::string> importSymbols;

    // Literais de string interados: a chave e o conteudo, o valor e o id do
    // global de dados. Literais iguais partilham um bloco, pelo que o label
    // __emux_strN e unico por modulo e nunca exportado.
    std::unordered_map<std::string, std::uint32_t> stringLabels;

    std::uint32_t InternString(const std::string& text)
    {
        if (auto it = stringLabels.find(text); it != stringLabels.end())
        {
            return it->second;
        }

        Exir::Global g;
        g.Id = globalCounter++;
        g.Name = "__emux_str" + std::to_string(stringLabels.size());
        g.Ty = Exir::Type::MakeUnsigned(8);
        g.ByteSize = static_cast<std::uint32_t>(text.size());
        g.IsConst = true;
        for (const char c : text)
        {
            g.InitialData.push_back(static_cast<std::uint8_t>(c));
        }
        // Sem NUL terminator: literais de string sao bN com exatamente N bytes.
        // Quem precisa de C string termina em NUL explicitamente.

        const std::uint32_t id = g.Id;
        stringLabels.emplace(text, id);
        if (CurrentModule)
        {
            CurrentModule->Globals.push_back(std::move(g));
        }
        return id;
    }

    std::optional<std::uint32_t> FindInternedString(const std::string& text) const
    {
        if (auto it = stringLabels.find(text); it != stringLabels.end())
        {
            return it->second;
        }
        return std::nullopt;
    }

    // Um literal com mais de 8 bytes nao cabe no imediato de um Value: vive
    // como bytes na .rdata e chega ao codigo por addr+load. A chave e o proprio
    // conteudo, pelo que literais iguais partilham o bloco.
    std::unordered_map<std::string, std::uint32_t> wideConstantIds;

    std::uint32_t InternWideConstant(std::vector<std::uint8_t> bytes, const Type& ty)
    {
        std::string key;
        key.reserve(bytes.size() + 8);
        key.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        key += '|';
        key += std::to_string(ty.Bits);

        if (auto it = wideConstantIds.find(key); it != wideConstantIds.end())
        {
            return it->second;
        }

        Exir::Global g;
        g.Id = globalCounter++;
        g.Name = "__emux_c" + std::to_string(wideConstantIds.size());
        g.Ty = LoweringDetail::ToExirType(ty);
        g.ByteSize = ty.IsValid() ? ty.GetByteSize() : 0;
        g.IsConst = true;
        g.InitialData = std::move(bytes);

        const std::uint32_t id = g.Id;
        wideConstantIds.emplace(std::move(key), id);
        if (CurrentModule)
        {
            CurrentModule->Globals.push_back(std::move(g));
        }
        return id;
    }

    std::uint32_t NewTempId()
    {
        return tempCounter++;
    }

    // Aloca uma regiao anonima na frame da funcao atual (struct/array passado
    // ou devolvido por valor). O slot nao tem nome visivel no frontend: a sua
    // unica finalidade e dar memoria estavel ao 'memcpy' da ABI.
    std::uint32_t NewRegionLocal(std::uint32_t bytes)
    {
        Exir::LocalSlot slot;
        slot.Id = localCounter++;
        slot.Name = "__region" + std::to_string(slot.Id);
        slot.Ty = Exir::Type::MakeUnsigned(8);
        slot.ByteSize = bytes;
        CurrentFunction->Locals.push_back(std::move(slot));
        return slot.Id;
    }

    // Parametro oculto de retorno (sret) da funcao atual, quando o retorno e
    // um agregado que nao cabe na palavra nativa. O slot guarda o ponteiro
    // fornecido pelo chamador; 'currentSretBytes' e o tamanho a copiar.
    std::optional<std::uint32_t> currentSretSlot;
    std::uint32_t currentSretBytes = 0;
    // Tipo declarado de retorno quando 'currentSretSlot' esta ativo. O valor
    // devolvido tem de ser convertido para esta largura antes do memcpy: um
    // literal pode chegar com uma largura menor (ex.: u72) do que o retorno.
    Type currentSretType = Type::MakeInvalid();

    Exir::BasicBlock* CreateBlock(std::string name = "")
    {
        if (!CurrentFunction) return nullptr;
        auto bb = std::make_unique<Exir::BasicBlock>();
        bb->Id = blockCounter++;
        bb->Name = std::move(name);
        Exir::BasicBlock* ptr = bb.get();
        CurrentFunction->Blocks.push_back(std::move(bb));
        return ptr;
    }

    void SetInsertPoint(Exir::BasicBlock* bb)
    {
        CurrentBlock = bb;
    }

    void Emit(Exir::Instruction inst)
    {
        if (inst.SourceLine == 0)
        {
            inst.SourceLine = currentLocation.Line;
            inst.SourceCol = currentLocation.Column;
        }

        if (CurrentBlock)
        {
            if (inst.IsTerminator())
            {
                CurrentBlock->Terminator = std::move(inst);
            }
            else
            {
                CurrentBlock->Instructions.push_back(std::move(inst));
            }
        }
    }

    std::optional<std::uint32_t> FindLocalSlot(const std::string& name) const
    {
        if (auto it = localSlotIds.find(name); it != localSlotIds.end()) return it->second;
        auto lastColon = name.rfind("::");
        if (lastColon != std::string::npos)
        {
            std::string base = name.substr(lastColon + 2);
            if (auto it = localSlotIds.find(base); it != localSlotIds.end()) return it->second;
        }
        return std::nullopt;
    }

    Type FindLocalType(const std::string& name) const
    {
        if (auto it = localTypes.find(name); it != localTypes.end()) return it->second;
        auto lastColon = name.rfind("::");
        if (lastColon != std::string::npos)
        {
            std::string base = name.substr(lastColon + 2);
            if (auto it = localTypes.find(base); it != localTypes.end()) return it->second;
        }
        return Type::MakeInvalid();
    }

    std::optional<std::uint32_t> FindGlobalId(const std::string& name) const
    {
        if (auto it = globalIds.find(name); it != globalIds.end()) return it->second;
        auto lastColon = name.rfind("::");
        if (lastColon != std::string::npos)
        {
            std::string base = name.substr(lastColon + 2);
            if (auto it = globalIds.find(base); it != globalIds.end()) return it->second;
        }
        return std::nullopt;
    }

    std::optional<Type> LookupType(const std::string& name) const
    {
        if (auto local = localTypes.find(name); local != localTypes.end())
        {
            return local->second;
        }

        if (globalTypes)
        {
            if (auto it = globalTypes->find(name); it != globalTypes->end())
            {
                return it->second;
            }
        }

        // Fallback: sufixo apos '::' (ex: 'Main::f' -> 'f').
        auto colonPos = name.rfind("::");
        if (colonPos != std::string::npos)
        {
            const std::string base = name.substr(colonPos + 2);
            if (auto local = localTypes.find(base); local != localTypes.end())
            {
                return local->second;
            }
            if (globalTypes)
            {
                if (auto it = globalTypes->find(base); it != globalTypes->end())
                {
                    return it->second;
                }
            }
        }

        return std::nullopt;
    }

    static std::string ReplaceDoublePoints(std::string text)
    {
        const std::string target = "::";
        const std::string replacement = "_";
        std::size_t position = 0;

        while ((position = text.find(target, position)) != std::string::npos)
        {
            text.replace(position, target.length(), replacement);
            position += replacement.length();
        }

        return text;
    }

    // Mapeia nome de VLA ou parametro variadico T[...] -> LocalSlot u64
    // que guarda o numero de elementos em tempo de execucao (.length).
    std::unordered_map<std::string, std::uint32_t> vlaLengthSlots;

    void ResetFunction()
    {
        funcName.clear();
        funcRet = Type{};
        CurrentFunction = nullptr;
        CurrentBlock = nullptr;
        tempCounter = 0;
        blockCounter = 0;
        localCounter = 0;
        currentLocation = SourceLocation{};
        currentLocation.Line = 0;
        currentLocation.Column = 0;
        localSlotIds.clear();
        localTypes.clear();
        vlaLengthSlots.clear();
        loopStack.clear();
        currentSretSlot.reset();
        currentSretBytes = 0;
        currentSretType = Type::MakeInvalid();
    }
};

} // namespace Emux
