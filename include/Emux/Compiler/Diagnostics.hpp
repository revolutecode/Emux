#pragma once

#include <string>
#include <string_view>
#include <cstdint>
#include <vector>

#include <Emux/Compiler/Diagnostic.hpp>
#include <Emux/Compiler/DiagnosticCode.hpp>

namespace Emux
{

class Diagnostics
{
public:

    void Add(
        DiagnosticCode code,
        DiagnosticLevel level,
        const SourceLocation& location,
        std::string_view message
    );

    void Add(
        DiagnosticCode code,
        const SourceLocation& location,
        std::string_view message
    );

    // Sobrecarga de compatibilidade durante refatoracao
    void Add(
        DiagnosticLevel level,
        const SourceLocation& location,
        std::string_view message
    );

    // Mescla diagnosticos de outro contexto preservando a ordem.
    void Append(const Diagnostics& other);

    bool HasErrors() const;

    bool HasWarnings() const;

    bool HasCode(DiagnosticCode code) const;

    bool HasCode(std::string_view codeStr) const;

    std::vector<DiagnosticCode> GetCodes() const;

    const std::vector<Diagnostic>& All() const { return m_Diagnostics; }

    size_t Count() const;

    void Print() const;

    void Clear();

private:

    std::vector<Diagnostic> m_Diagnostics;
};

}
