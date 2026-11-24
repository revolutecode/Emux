#pragma once

#include <Emux/Compiler/SourceLocation.hpp>
#include <Emux/Compiler/DiagnosticCode.hpp>
#include <string>
#include <cstdint>

namespace Emux
{

enum class DiagnosticLevel
{
    Note,
    Warning,
    Error,
    Fatal
};	

struct Diagnostic
{
    DiagnosticCode code = DiagnosticCode::None;
    DiagnosticLevel level = DiagnosticLevel::Error;
    SourceLocation location;
    std::string message;

    std::string_view CodeString() const
    {
        return DiagnosticCodeToString(code);
    }
};

}
