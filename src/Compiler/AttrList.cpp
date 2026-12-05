#include "Emux/Compiler/AttrList.hpp"
#include "Emux/Compiler/Diagnostics.hpp"

namespace Emux
{

namespace
{

constexpr std::uint32_t TargetBit(AttrTarget t)
{
    return 1u << static_cast<std::uint8_t>(t);
}

constexpr std::uint32_t kAllTargets =
    TargetBit(AttrTarget::Section) |
    TargetBit(AttrTarget::Function) |
    TargetBit(AttrTarget::Variable) |
    TargetBit(AttrTarget::Type) |
    TargetBit(AttrTarget::Struct) |
    TargetBit(AttrTarget::Field) |
    TargetBit(AttrTarget::Parameter);

std::uint32_t AllowedTargets(AttrId id)
{
    switch (id)
    {
        case AttrId::Const:
        case AttrId::Volatile:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Variable);

        case AttrId::Restrict:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Variable) |
                   TargetBit(AttrTarget::Type) | TargetBit(AttrTarget::Parameter);

        case AttrId::Unrestrict:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Variable) |
                   TargetBit(AttrTarget::Type) | TargetBit(AttrTarget::Struct) |
                   TargetBit(AttrTarget::Parameter);

        case AttrId::DllImport:
        case AttrId::Stdcall:
        case AttrId::Cdecl:
        case AttrId::Fastcall:
        case AttrId::NoInline:
        case AttrId::AlwaysInline:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Function);

        case AttrId::Export:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Function) |
                   TargetBit(AttrTarget::Variable);

        case AttrId::Step:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Type);

        case AttrId::Frame:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Function) |
                   TargetBit(AttrTarget::Variable);

        case AttrId::NoFrame:
            // SemanticAnalyzer emite mensagem especifica quando aplicado a local/var.
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Function) |
                   TargetBit(AttrTarget::Variable);

        case AttrId::Packed:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Struct);

        case AttrId::Align:
            return TargetBit(AttrTarget::Section) | TargetBit(AttrTarget::Struct) |
                   TargetBit(AttrTarget::Field) | TargetBit(AttrTarget::Variable);

        default:
            return kAllTargets;
    }
}

const char* AttrName(AttrId id)
{
    switch (id)
    {
        case AttrId::Const: return "const";
        case AttrId::Volatile: return "volatile";
        case AttrId::Restrict: return "restrict";
        case AttrId::Unrestrict: return "unrestrict";
        case AttrId::DllImport: return "dllimport";
        case AttrId::Export: return "export";
        case AttrId::Stdcall: return "stdcall";
        case AttrId::Cdecl: return "cdecl";
        case AttrId::Fastcall: return "fastcall";
        case AttrId::Step: return "step";
        case AttrId::Frame: return "frame";
        case AttrId::NoFrame: return "noframe";
        case AttrId::Packed: return "packed";
        case AttrId::Align: return "align";
        case AttrId::NoInline: return "noinline";
        case AttrId::AlwaysInline: return "always_inline";
        default: return "unknown";
    }
}

const char* TargetName(AttrTarget target)
{
    switch (target)
    {
        case AttrTarget::Section: return "section";
        case AttrTarget::Function: return "function";
        case AttrTarget::Variable: return "variable";
        case AttrTarget::Type: return "type";
        case AttrTarget::Struct: return "struct";
        case AttrTarget::Field: return "field";
        case AttrTarget::Parameter: return "parameter";
        default: return "declaration";
    }
}

} // namespace

bool AttrList::ValidateFor(AttrTarget target, Diagnostics& diagnostics) const
{
    bool ok = true;
    const std::uint32_t bit = TargetBit(target);

    for (std::size_t i = 0; i < static_cast<std::size_t>(AttrId::Count); ++i)
    {
        if (!m_Flags.test(i)) continue;
        const AttrId id = static_cast<AttrId>(i);
        if ((AllowedTargets(id) & bit) == 0)
        {
            diagnostics.Add(
                DiagnosticCode::E0109_InvalidAttribute,
                DiagnosticLevel::Error,
                m_Locations[i],
                std::string("Attribute '[[") + AttrName(id) + "]]' cannot be applied to a " +
                    TargetName(target) + "."
            );
            ok = false;
        }
    }

    return ok;
}

void AttrList::Merge(const AttrList& other)
{
    m_Flags |= other.m_Flags;
    for (std::size_t i = 0; i < m_Values.size(); ++i)
    {
        if (!other.m_Values[i].Raw.empty() || other.m_Values[i].ValKind != AttrValue::Kind::None)
        {
            const SourceLocation& current = m_Locations[i];
            const SourceLocation& candidate = other.m_Locations[i];
            if (current.Line == 0 || (candidate.Line > 0 && candidate.Line < current.Line))
            {
                m_Values[i] = other.m_Values[i];
                m_Locations[i] = other.m_Locations[i];
            }
        }
        if (m_Locations[i].Line == 0 && other.m_Locations[i].Line > 0)
        {
            m_Locations[i] = other.m_Locations[i];
        }
    }
}

void AttrListBuilder::Set(AttrId id, AttrValue value, SourceLocation loc)
{
    const std::size_t idx = static_cast<std::size_t>(id);
    m_List.m_Flags.set(idx);
    if (!value.Raw.empty() || value.ValKind != AttrValue::Kind::None)
    {
        m_List.m_Values[idx] = std::move(value);
    }
    if (loc.Line > 0 || !loc.File.empty())
    {
        m_List.m_Locations[idx] = std::move(loc);
    }
}

void AttrListBuilder::Merge(const AttrList& base)
{
    m_List.m_Flags |= base.m_Flags;
    for (std::size_t i = 0; i < m_List.m_Values.size(); ++i)
    {
        if (!base.m_Values[i].Raw.empty() || base.m_Values[i].ValKind != AttrValue::Kind::None)
        {
            const SourceLocation& current = m_List.m_Locations[i];
            const SourceLocation& candidate = base.m_Locations[i];
            if (current.Line == 0 || (candidate.Line > 0 && candidate.Line < current.Line))
            {
                m_List.m_Values[i] = base.m_Values[i];
                m_List.m_Locations[i] = base.m_Locations[i];
            }
        }
        if (m_List.m_Locations[i].Line == 0 && base.m_Locations[i].Line > 0)
        {
            m_List.m_Locations[i] = base.m_Locations[i];
        }
    }
}

void AttrListBuilder::Merge(const AttrListBuilder& other)
{
    Merge(other.m_List);
}

void AttrListBuilder::Clear()
{
    m_List = AttrList{};
}

} // namespace Emux
