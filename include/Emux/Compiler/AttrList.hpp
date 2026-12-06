#pragma once

#include <array>
#include <bitset>
#include <cstdint>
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
    Unrestrict,
    // Import de simbolo/DLL nativa: [[dllimport("kernel32")]].
    DllImport,
    Export,
    Stdcall,
    Cdecl,
    Fastcall,
    // Passo do auto-incremento de um enum: [[step(2)]], [[step(0.5)]],
    // [[step(off)]] para desativar.
    Step,
    // Garante que um 'local' vive num slot estavel da frame (rbp + offset
    // fixo), nunca coalescido nem movido. So faz sentido dentro de uma funcao.
    Frame,
    // Proibido em 'local' e 'var': garante que a funcao nao cria variaveis
    // locais, logo nao reserva frame para o corpo.
    NoFrame,
    // Structs: compacta campos sem padding (alinhamento a byte)
    Packed,
    // Alinhamento explicito da struct ou campo: [[align(N)]]
    Align,
    // Controlo de inlining na ExirOptimizer: [[noinline]] e [[always_inline]].
    NoInline,
    AlwaysInline,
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
    {"unrestrict", AttrId::Unrestrict},
    {"dllimport", AttrId::DllImport},
    {"export", AttrId::Export},
    {"stdcall", AttrId::Stdcall},
    {"cdecl", AttrId::Cdecl},
    {"fastcall", AttrId::Fastcall},
    {"step", AttrId::Step},
    {"frame", AttrId::Frame},
    {"noframe", AttrId::NoFrame},
    {"packed", AttrId::Packed},
    {"align", AttrId::Align},
    {"noinline", AttrId::NoInline},
    {"always_inline", AttrId::AlwaysInline},
};

} // namespace Emux
