#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Emux
{

// ---------- Atributos ----------
enum class AttrId : uint8_t {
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

struct AttrSet {
    std::bitset<size_t(AttrId::Count)> flags;
    // Valor opcional de cada atributo, ex: [[dllimport("kernel32")]].
    std::array<std::string, size_t(AttrId::Count)> values;

    void Set(AttrId id) { flags.set(size_t(id)); }
    void Set(AttrId id, std::string value) {
        flags.set(size_t(id));
        values[size_t(id)] = std::move(value);
    }
    bool Has(AttrId id) const { return flags.test(size_t(id)); }
    std::string_view Value(AttrId id) const { return values[size_t(id)]; }
    bool Empty() const { return flags.none(); }
    void Merge(const AttrSet& o) {
        flags |= o.flags;
        for (size_t i = 0; i < values.size(); ++i) {
            if (!o.values[i].empty()) values[i] = o.values[i];
        }
    }
    void Clear() {
        flags.reset();
        for (std::string& value : values) value.clear();
    }
};

static const std::unordered_map<std::string, AttrId> kAttrTable = {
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

}
