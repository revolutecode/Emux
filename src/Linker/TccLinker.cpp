#include "Emux/Linker/Linker.hpp"

#include <fstream>
#include <string>
#include <string_view>
#include <unordered_set>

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

std::string StripLibraryExtension(std::string name)
{
    for (std::string_view suffix : { ".dll", ".lib", ".a" })
    {
        if (name.size() > suffix.size() && name.ends_with(suffix))
        {
            name.resize(name.size() - suffix.size());
        }
    }
    return name;
}

#endif

void WriteLog(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream log(path, std::ios::trunc | std::ios::binary);
    if (!log)
    {
        return;
    }

    log.write(text.data(), static_cast<std::streamsize>(text.size()));
}

} // namespace

int TccLinker::Link(const LinkRequest& request)
{
#ifndef _WIN32
    WriteLog(request.LogPath, "tcc linker is only available on Windows in this phase.\n");
    return 1;
#else
    std::string log;

    if (request.Arch != Architecture::X86_64)
    {
        log = "tcc linker currently supports x86_64 only.\n";
        WriteLog(request.LogPath, log);
        return 1;
    }

    // Bibliotecas estáticas não são suportadas pelo TinyCC nesta fase: o
    // TinyCC produz executáveis, não arquivos .a. Se o pedido é para criar
    // arquivo, devolvemos um erro claro em vez de produzir um exe inválido.
    if (request.CreateArchive)
    {
        log = "tcc linker does not support creating static libraries (.a). "
              "Use --linker gcc for static libraries.";
        WriteLog(request.LogPath, log);
        return 1;
    }

    TCCState* state = tcc_new();
    if (!state)
    {
        WriteLog(request.LogPath, "could not create a TinyCC state.\n");
        return 1;
    }

    tcc_set_error_func(state, &log, CollectError);

    // {B} tem de estar definido antes de tcc_set_output_type resolver os
    // caminhos de include e de bibliotecas.
    tcc_set_lib_path(state, request.TccRuntimeDir.string().c_str());

    std::string options = "-nostdlib";
    options += " -Wl,-entry=" + request.Entry;
    options += std::string(" -Wl,-subsystem=") + SubsystemName(request.Subsystem);
    if (tcc_set_options(state, options.c_str()) != 0)
    {
        tcc_delete(state);
        WriteLog(request.LogPath, log.empty() ? "could not configure the tcc linker.\n" : log);
        return 1;
    }

    if (tcc_set_output_type(state, TCC_OUTPUT_EXE) != 0)
    {
        tcc_delete(state);
        WriteLog(request.LogPath, log.empty() ? "could not set the tcc output type.\n" : log);
        return 1;
    }

    // Diretorios de include do projeto/fontes C.
    for (const std::filesystem::path& includeDir : request.IncludeDirs)
    {
        if (includeDir.empty()) continue;
        tcc_add_include_path(state, includeDir.string().c_str());
    }

    // O TinyCC usa alloca para VLA; o stub vive em lib/alloca.S do runtime do tcc.
    const std::filesystem::path allocaSource = request.TccRuntimeDir / "lib" / "alloca.S";
    if (std::filesystem::exists(allocaSource))
    {
        if (tcc_add_file(state, allocaSource.string().c_str()) != 0)
        {
            tcc_delete(state);
            WriteLog(request.LogPath, log.empty() ? "could not add the tcc alloca stub.\n" : log);
            return 1;
        }
    }

    // Compila código C embutido via libtcc (para bibliotecas header-only como
    // stb_image.h, etc.). Cada string é compilada no mesmo estado TCC, então
    // símbolos definidos em um bloco estão visíveis nos seguintes.
    for (const std::string& cCode : request.CCode)
    {
        if (tcc_compile_string(state, cCode.c_str()) != 0)
        {
            tcc_delete(state);
            WriteLog(request.LogPath, log.empty() ? "could not compile embedded C code.\n" : log);
            return 1;
        }
    }

    for (const std::filesystem::path& object : request.Objects)
    {
        if (tcc_add_file(state, object.string().c_str()) != 0)
        {
            tcc_delete(state);
            WriteLog(request.LogPath, log.empty() ? "could not read an object file.\n" : log);
            return 1;
        }
    }

    std::unordered_set<std::string> linked = { "kernel32" };
    if (tcc_add_library(state, "kernel32") != 0)
    {
        tcc_delete(state);
        WriteLog(request.LogPath, log.empty() ? "could not load kernel32.\n" : log);
        return 1;
    }

    for (const std::string& library : request.Libraries)
    {
        const std::string name = StripLibraryExtension(library);
        if (name.empty() || !linked.insert(name).second)
        {
            continue;
        }

        if (tcc_add_library(state, name.c_str()) != 0)
        {
            tcc_delete(state);
            WriteLog(request.LogPath, log.empty() ? "could not load library '" + name + "'.\n" : log);
            return 1;
        }
    }

    const int result = tcc_output_file(state, request.Output.string().c_str());
    tcc_delete(state);

    WriteLog(request.LogPath, log);
    return result == 0 ? 0 : 1;
#endif
}

} // namespace Emux
