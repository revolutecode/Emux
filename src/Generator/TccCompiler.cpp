#include "Emux/Generator/TccCompiler.hpp"

#include <Emux/Core/Logger.hpp>

#include <cstring>
#include <fstream>
#include <regex>
#include <sstream>

#ifdef _WIN32
#include "libtcc.h"
#endif

namespace Emux
{

namespace
{

#ifdef _WIN32

void CollectError(void* opaque, const char* message)
{
    auto* log = static_cast<std::string*>(opaque);
    *log += message;
    if (log->empty() || log->back() != '\n')
    {
        *log += '\n';
    }
}

#endif

} // namespace

TccCompiler::TccCompiler()
{
#ifdef _WIN32
    m_State = tcc_new();
    if (!m_State)
    {
        Logger::Error("TccCompiler: could not create a TinyCC state.");
        return;
    }

    // Sem biblioteca padrão: o código C embutido deve ser autossuficiente
    // ou trazer as suas próprias declarações. Isso evita conflitos com o
    // runtime do Emux e mantém o footprint pequeno.
    if (tcc_set_options(m_State, "-nostdlib") != 0)
    {
        Logger::Error("TccCompiler: could not configure TinyCC options.");
        tcc_delete(m_State);
        m_State = nullptr;
        return;
    }

    // Gera codigo em memoria (sem escrever executavel), para podermos
    // consultar simbolos com tcc_get_symbol depois.
    if (tcc_set_output_type(m_State, TCC_OUTPUT_MEMORY) != 0)
    {
        Logger::Error("TccCompiler: could not set output type to memory.");
        tcc_delete(m_State);
        m_State = nullptr;
        return;
    }

    tcc_set_error_func(m_State, &m_ErrorLog, CollectError);
#else
    Logger::Error("TccCompiler: libtcc is only available on Windows in this phase.");
#endif
}

TccCompiler::~TccCompiler()
{
#ifdef _WIN32
    if (m_State)
    {
        tcc_delete(m_State);
        m_State = nullptr;
    }
#endif
}

bool TccCompiler::compileString(std::string_view code, std::string* outError)
{
#ifdef _WIN32
    if (!m_State)
    {
        if (outError) *outError = "TccCompiler: TinyCC state is not available.\n";
        return false;
    }

    m_ErrorLog.clear();
    m_DefinedSymbols = ExtractFunctionNames(code);

    // Compila o código como um objeto relocável em memória.
    if (tcc_compile_string(m_State, std::string(code).c_str()) != 0)
    {
        if (outError) *outError = m_ErrorLog;
        return false;
    }

    return true;
#else
    if (outError) *outError = "TccCompiler: libtcc is only available on Windows in this phase.\n";
    return false;
#endif
}

std::vector<std::string> TccCompiler::ExtractFunctionNames(std::string_view code)
{
    std::vector<std::string> names;
    // Regex simples: <tipo> <nome>(...). Corresponde a definicoes de funcao C.
    // Exemplos: "int add(int a, int b)", "void foo()", "double bar(double x)".
    static const std::regex funcRegex(
        R"((?:int|void|char|unsigned|short|long|float|double|size_t)\s+([A-Za-z_][A-Za-z0-9_]*)\s*\()"
    );
    std::cmatch match;
    std::string codeStr(code);
    const char* searchStart = codeStr.c_str();
    while (std::regex_search(searchStart, match, funcRegex))
    {
        names.push_back(match[1].str());
        searchStart = match.suffix().first;
    }
    return names;
}

bool TccCompiler::addSymbol(std::string_view name, void* addr)
{
#ifdef _WIN32
    if (!m_State) return false;
    // tcc_add_symbol adiciona um símbolo ao estado, visível para código
    // compilado posteriormente.
    if (tcc_add_symbol(m_State, std::string(name).c_str(), addr) != 0)
    {
        Logger::Error("TccCompiler: could not add symbol '" + std::string(name) + "'.");
        return false;
    }
    return true;
#else
    Logger::Error("TccCompiler: libtcc is only available on Windows in this phase.");
    return false;
#endif
}

void* TccCompiler::getSymbol(std::string_view name) const
{
#ifdef _WIN32
    if (!m_State) return nullptr;
    return tcc_get_symbol(m_State, std::string(name).c_str());
#else
    return nullptr;
#endif
}

void TccCompiler::setIncludePath(std::filesystem::path path)
{
    m_IncludePath = std::move(path);
#ifdef _WIN32
    if (!m_State) return;
    if (!m_IncludePath.empty())
    {
        // -I<path> para o TinyCC encontrar headers.
        std::string opts = "-I" + m_IncludePath.string();
        // Preserva opções já definidas (-nostdlib).
        opts = "-nostdlib " + opts;
        if (tcc_set_options(m_State, opts.c_str()) != 0)
        {
            Logger::Error("TccCompiler: could not set include path '" +
                          m_IncludePath.string() + "'.");
        }
    }
#endif
}

bool TccCompiler::addLibrary(std::string_view name)
{
#ifdef _WIN32
    if (!m_State) return false;
    if (tcc_add_library(m_State, std::string(name).c_str()) != 0)
    {
        Logger::Error("TccCompiler: could not add library '" + std::string(name) + "'.");
        return false;
    }
    return true;
#else
    Logger::Error("TccCompiler: libtcc is only available on Windows in this phase.");
    return false;
#endif
}

} // namespace Emux
