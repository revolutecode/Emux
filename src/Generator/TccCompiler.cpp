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

bool CompileCToObjectFile(
    const std::vector<std::string>& codeBlocks,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& outputPath,
    const std::filesystem::path& tccRuntimeDir,
    std::string* outError
)
{
#ifdef _WIN32
    if (codeBlocks.empty())
    {
        return true;
    }

    std::string log;
    TCCState* state = tcc_new();
    if (!state)
    {
        if (outError) *outError = "TccCompiler: could not create a TinyCC state.\n";
        return false;
    }

    tcc_set_error_func(state, &log, CollectError);
    tcc_set_lib_path(state, tccRuntimeDir.string().c_str());

    if (tcc_set_options(state, "-nostdlib") != 0 ||
        tcc_set_output_type(state, TCC_OUTPUT_OBJ) != 0)
    {
        tcc_delete(state);
        if (outError) *outError = log.empty() ? "TccCompiler: could not configure TinyCC for object output.\n" : log;
        return false;
    }

    // Diretorios de include do projeto/fontes C (procurados antes dos
    // includes internos do TinyCC).
    for (const std::filesystem::path& includeDir : includeDirs)
    {
        if (includeDir.empty()) continue;
        tcc_add_include_path(state, includeDir.string().c_str());
    }

    // Todos os blocos sao compilados no mesmo estado TCC, tal como o
    // TccLinker faz em memoria: simbolos de um bloco ficam visiveis nos
    // seguintes. O resultado e um unico objeto relocavel.
    for (const std::string& code : codeBlocks)
    {
        if (tcc_compile_string(state, code.c_str()) != 0)
        {
            tcc_delete(state);
            if (outError) *outError = log.empty() ? "TccCompiler: could not compile embedded C code.\n" : log;
            return false;
        }
    }

    const int result = tcc_output_file(state, outputPath.string().c_str());
    tcc_delete(state);
    if (result != 0)
    {
        if (outError) *outError = log.empty() ? "TccCompiler: could not write C object file.\n" : log;
        return false;
    }
    return true;
#else
    (void)codeBlocks;
    (void)outputPath;
    (void)tccRuntimeDir;
    if (outError) *outError = "TccCompiler: libtcc is only available on Windows in this phase.\n";
    return false;
#endif
}

bool PreprocessCFile(
    const std::filesystem::path& sourcePath,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& tccRuntimeDir,
    std::string& outPreprocessed,
    std::string* outError
)
{
#ifdef _WIN32
    std::string log;
    TCCState* state = tcc_new();
    if (!state)
    {
        if (outError) *outError = "TccCompiler: could not create a TinyCC state for preprocessing.\n";
        return false;
    }

    tcc_set_error_func(state, &log, CollectError);
    tcc_set_lib_path(state, tccRuntimeDir.string().c_str());

    if (tcc_set_output_type(state, TCC_OUTPUT_PREPROCESS) != 0)
    {
        tcc_delete(state);
        if (outError) *outError = log.empty() ? "TccCompiler: could not configure TinyCC for preprocessing.\n" : log;
        return false;
    }

    for (const std::filesystem::path& includeDir : includeDirs)
    {
        if (includeDir.empty()) continue;
        tcc_add_include_path(state, includeDir.string().c_str());
    }

    std::error_code ec;
    const std::filesystem::path tempPath =
        std::filesystem::temp_directory_path(ec) /
        ("emux_pp_" + std::to_string(std::hash<std::string>{}(sourcePath.string())) + ".i");
    FILE* ppFile = std::fopen(tempPath.string().c_str(), "wb");
    if (!ppFile)
    {
        tcc_delete(state);
        if (outError) *outError = "TccCompiler: could not open temporary file for preprocessing.\n";
        return false;
    }

    tcc_set_ppfp(state, ppFile);
    const int rc = tcc_add_file(state, sourcePath.string().c_str());
    std::fflush(ppFile);
    std::fclose(ppFile);
    tcc_delete(state);

    if (rc != 0)
    {
        std::filesystem::remove(tempPath, ec);
        if (outError) *outError = log.empty() ? "TccCompiler: preprocessing failed.\n" : log;
        return false;
    }

    std::ifstream in(tempPath, std::ios::in | std::ios::binary);
    if (!in)
    {
        std::filesystem::remove(tempPath, ec);
        if (outError) *outError = "TccCompiler: could not read preprocessed output.\n";
        return false;
    }

    std::ostringstream ss;
    ss << in.rdbuf();
    outPreprocessed = ss.str();
    in.close();
    std::filesystem::remove(tempPath, ec);
    return true;
#else
    (void)sourcePath;
    (void)includeDirs;
    (void)tccRuntimeDir;
    (void)outPreprocessed;
    if (outError) *outError = "TccCompiler: libtcc is only available on Windows in this phase.\n";
    return false;
#endif
}

} // namespace Emux
