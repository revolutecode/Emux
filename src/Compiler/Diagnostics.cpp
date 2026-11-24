#include <Emux/Compiler/Diagnostics.hpp>
#include <iostream>
#include <algorithm>

namespace Emux
{

void Diagnostics::Add(
    DiagnosticCode code,
    DiagnosticLevel level,
    const SourceLocation& location,
    std::string_view message
)
{
    m_Diagnostics.push_back(
    {
        code,
        level,
        location,
        std::string(message)
    });
}

void Diagnostics::Add(
    DiagnosticCode code,
    const SourceLocation& location,
    std::string_view message
)
{
    DiagnosticLevel level = DiagnosticLevel::Error;
    std::string_view codeStr = DiagnosticCodeToString(code);
    if (!codeStr.empty())
    {
        if (codeStr[0] == 'W')
            level = DiagnosticLevel::Warning;
        else if (codeStr[0] == 'I')
            level = DiagnosticLevel::Note;
    }

    Add(code, level, location, message);
}

void Diagnostics::Add(
    DiagnosticLevel level,
    const SourceLocation& location,
    std::string_view message
)
{
    DiagnosticCode code = DiagnosticCode::E0000_GenericError;
    switch (level)
    {
        case DiagnosticLevel::Note:
            code = DiagnosticCode::I0000_GenericInfo;
            break;
        case DiagnosticLevel::Warning:
            code = DiagnosticCode::W0000_GenericWarning;
            break;
        case DiagnosticLevel::Error:
        case DiagnosticLevel::Fatal:
            code = DiagnosticCode::E0000_GenericError;
            break;
    }

    Add(code, level, location, message);
}

void Diagnostics::Append(const Diagnostics& other)
{
    m_Diagnostics.insert(
        m_Diagnostics.end(),
        other.m_Diagnostics.begin(),
        other.m_Diagnostics.end()
    );
}

bool Diagnostics::HasErrors() const
{
    for (const auto& diagnostic : m_Diagnostics)
    {
        if (diagnostic.level == DiagnosticLevel::Error ||
            diagnostic.level == DiagnosticLevel::Fatal)
        {
            return true;
        }
    }
    return false;
}

bool Diagnostics::HasWarnings() const
{
    for (const auto& diagnostic : m_Diagnostics)
    {
        if (diagnostic.level == DiagnosticLevel::Warning)
        {
            return true;
        }
    }
    return false;
}

bool Diagnostics::HasCode(DiagnosticCode code) const
{
    if (code == DiagnosticCode::None)
        return false;

    for (const auto& diag : m_Diagnostics)
    {
        if (diag.code == code)
            return true;
    }
    return false;
}

bool Diagnostics::HasCode(std::string_view codeStr) const
{
    DiagnosticCode code = DiagnosticCodeFromString(codeStr);
    if (code != DiagnosticCode::None)
    {
        return HasCode(code);
    }

    // Se nao coincidiu com enum exato, busca textual no codigo string
    for (const auto& diag : m_Diagnostics)
    {
        if (diag.CodeString() == codeStr)
            return true;
    }
    return false;
}

std::vector<DiagnosticCode> Diagnostics::GetCodes() const
{
    std::vector<DiagnosticCode> codes;
    codes.reserve(m_Diagnostics.size());
    for (const auto& diag : m_Diagnostics)
    {
        codes.push_back(diag.code);
    }
    return codes;
}

size_t Diagnostics::Count() const
{
    return m_Diagnostics.size();
}

void Diagnostics::Clear()
{
    m_Diagnostics.clear();
}

void Diagnostics::Print() const
{
    for (const auto& diagnostic : m_Diagnostics)
    {
        std::cerr
            << diagnostic.location.File
            << ':'
            << diagnostic.location.Line
            << ':'
            << diagnostic.location.Column
            << ": ";

        switch (diagnostic.level)
        {
            case DiagnosticLevel::Note:
                std::cerr << "note";
                break;

            case DiagnosticLevel::Warning:
                std::cerr << "warning";
                break;

            case DiagnosticLevel::Error:
                std::cerr << "error";
                break;

            case DiagnosticLevel::Fatal:
                std::cerr << "fatal";
                break;
        }

        std::string_view codeStr = diagnostic.CodeString();
        if (!codeStr.empty() && codeStr != "E0000" && codeStr != "W0000" && codeStr != "I0000")
        {
            std::cerr << " [" << codeStr << "]";
        }

        std::cerr
            << ": "
            << diagnostic.message
            << '\n';
    }
}

}
