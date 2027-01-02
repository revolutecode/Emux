#pragma once

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include <Emux/Compiler/SourceLocation.hpp>

namespace Emux
{

class Diagnostics;
class AttrListBuilder;

enum class AttrId : uint8_t
{
    Const,
    Volatile,
    Restrict,
    // Import de simbolo/DLL nativa: [[dllimport("kernel32")]].
    DllImport,
    Export,
    // ABI unificada: [[abi(0)]], [[abi(cdecl)]], [[abi(stdcall)]], [[abi(sysv)]]
    // stdcall/fastcall/cdecl como atributos individuais foram removidos;
    // usam-se agora unicamente [[abi(stdcall)]], [[abi(fastcall)]], [[abi(cdecl)]].
    Abi,
    // Passo do auto-incremento de um enum: [[step(2)]], [[step(0.5)]],
    // [[step(off)]] para desativar.
    Step,
    // Garante que um 'local' vive num slot estavel da frame (rbp + offset
    // fixo), nunca coalescido nem movido. Em funcoes: [[frame]]/[[frame(on)]]
    // forca frame pointer; [[frame(off)]] ativa modo frameless.
    Frame,
    // Structs: compacta campos sem padding (alinhamento a byte)
    Packed,
    // Alinhamento explicito da struct ou campo: [[align(N)]]
    Align,
    // Controlo de inlining na ExirOptimizer: [[inline(on/true)]], [[inline(off/false)]], [[inline]].
    Inline,
    // Escape hatch do verificador de estados de variaveis (Q19): [[unsafe]].
    Unsafe,
    Count
};

enum class AttrTarget : uint8_t
{
    Section,
    Function,
    Variable,
    Type,
    Struct,
    Field,
    Parameter
};

struct AttrValue
{
    enum class Kind : uint8_t
    {
        None,
        String,
        Int,
        Float,
        Bool
    };

    Kind ValKind = Kind::None;
    std::string Raw;
    union {
        std::int64_t IntVal = 0;
        double FloatVal;
        bool BoolVal;
    };
};

// Lista imutavel de atributos apos construcao pelo AttrListBuilder / AttrParser.
// Todas as fases posteriores ao parser recebem-na como somente-leitura.
class AttrList
{
public:
    AttrList()
    {
        // SourceLocation tem Line=1 por omissao, mas em AttrList uma
        // localizacao so esta definida quando Set() a preenche. Usar 0 como
        // sentinela de "sem localizacao" mantem a mesclagem deterministica
        // (antes, todas as entradas nasciam com Line=1 e qualquer merge era
        // bloqueado por engano).
        for (auto& loc : m_Locations)
        {
            loc.Line = 0;
        }
    }

    bool Has(AttrId id) const { return m_Flags.test(static_cast<std::size_t>(id)); }
    // Para atributos booleanos ([[inline]], [[frame]], [[restrict]]):
    // true quando on/true (ou sem argumento), false quando off/false, nullopt quando ausente.
    std::optional<bool> BoolValue(AttrId id) const
    {
        if (!Has(id)) return std::nullopt;
        const AttrValue& val = TypedValue(id);
        if (val.ValKind == AttrValue::Kind::Bool) return val.BoolVal;
        if (val.ValKind == AttrValue::Kind::None) return true;
        return std::nullopt;
    }
    std::string_view Value(AttrId id) const { return m_Values[static_cast<std::size_t>(id)].Raw; }
    const AttrValue& TypedValue(AttrId id) const { return m_Values[static_cast<std::size_t>(id)]; }
    const SourceLocation& Location(AttrId id) const { return m_Locations[static_cast<std::size_t>(id)]; }
    bool Empty() const { return m_Flags.none(); }

    // Indica se a localizacao deste atributo foi preenchida por Set().
    bool HasLocation(AttrId id) const { return m_Locations[static_cast<std::size_t>(id)].Line > 0; }

    // Compatibilidade temporaria. Novos codigos devem usar AttrListBuilder.
    void Merge(const AttrList& other);

    // Valida se todos os atributos presentes sao permitidos no alvo indicado.
    bool ValidateFor(AttrTarget target, Diagnostics& diagnostics) const;

private:
    friend class AttrListBuilder;

    std::bitset<static_cast<std::size_t>(AttrId::Count)> m_Flags;
    std::array<AttrValue, static_cast<std::size_t>(AttrId::Count)> m_Values;
    std::array<SourceLocation, static_cast<std::size_t>(AttrId::Count)> m_Locations;
};

class AttrListBuilder
{
public:
    void Set(AttrId id, AttrValue value = {}, SourceLocation loc = {});
    void Merge(const AttrList& base);
    void Merge(const AttrListBuilder& other);
    void Clear();

    bool Has(AttrId id) const { return m_List.Has(id); }
    bool Empty() const { return m_List.Empty(); }
    AttrList Build() const { return m_List; }

private:
    AttrList m_List;
};

// Compatibilidade temporaria. Novos codigos devem usar AttrListBuilder.
inline const std::unordered_map<std::string, AttrId> kAttrTable = {
    {"const", AttrId::Const},
    {"volatile", AttrId::Volatile},
    {"restrict", AttrId::Restrict},
    {"dllimport", AttrId::DllImport},
    {"export", AttrId::Export},
    {"abi", AttrId::Abi},
    {"step", AttrId::Step},
    {"frame", AttrId::Frame},
    {"packed", AttrId::Packed},
    {"align", AttrId::Align},
    {"inline", AttrId::Inline},
    {"unsafe", AttrId::Unsafe},
};

} // namespace Emux
