#include "Emux/Generator/TccCompiler.hpp"

#include "Emux/Core/ObjectFormat.hpp"

#include <cstdio>
#include <fstream>
#include <functional>
#include <sstream>

#ifdef _WIN32
#include "libtcc.h"

// Variante compilada sem TCC_TARGET_PE: emite objetos ELF64 com a ABI SysV
// (Linux). Os simbolos publicos sao renomeados no build para conviverem com
// a variante PE/Win64 no mesmo executavel.
extern "C" {
TCCState* emux_tcc_elf_tcc_new(void);
void emux_tcc_elf_tcc_delete(TCCState* s);
void emux_tcc_elf_tcc_set_error_func(TCCState* s, void* opaque, TCCErrorFunc* func);
void emux_tcc_elf_tcc_set_lib_path(TCCState* s, const char* path);
int emux_tcc_elf_tcc_set_options(TCCState* s, const char* str);
int emux_tcc_elf_tcc_set_output_type(TCCState* s, int outputType);
int emux_tcc_elf_tcc_add_include_path(TCCState* s, const char* pathname);
int emux_tcc_elf_tcc_compile_string(TCCState* s, const char* buf);
int emux_tcc_elf_tcc_output_file(TCCState* s, const char* filename);
void emux_tcc_elf_tcc_set_ppfp(TCCState* s, void* fp);
int emux_tcc_elf_tcc_add_file(TCCState* s, const char* filename);
}
#endif

namespace Emux
{

namespace
{

#ifdef _WIN32

struct TccApi
{
    TCCState* (*New)();
    void (*Delete)(TCCState*);
    void (*SetErrorFunc)(TCCState*, void*, TCCErrorFunc*);
    void (*SetLibPath)(TCCState*, const char*);
    int (*SetOptions)(TCCState*, const char*);
    int (*SetOutputType)(TCCState*, int);
    int (*AddIncludePath)(TCCState*, const char*);
    int (*CompileString)(TCCState*, const char*);
    int (*OutputFile)(TCCState*, const char*);
    void (*SetPpfp)(TCCState*, void*);
    int (*AddFile)(TCCState*, const char*);
};

const TccApi& GetTccApi(TargetFormat target)
{
    static const TccApi pe = {
        tcc_new,
        tcc_delete,
        tcc_set_error_func,
        tcc_set_lib_path,
        tcc_set_options,
        tcc_set_output_type,
        tcc_add_include_path,
        tcc_compile_string,
        tcc_output_file,
        tcc_set_ppfp,
        tcc_add_file,
    };
    static const TccApi elf = {
        emux_tcc_elf_tcc_new,
        emux_tcc_elf_tcc_delete,
        emux_tcc_elf_tcc_set_error_func,
        emux_tcc_elf_tcc_set_lib_path,
        emux_tcc_elf_tcc_set_options,
        emux_tcc_elf_tcc_set_output_type,
        emux_tcc_elf_tcc_add_include_path,
        emux_tcc_elf_tcc_compile_string,
        emux_tcc_elf_tcc_output_file,
        emux_tcc_elf_tcc_set_ppfp,
        emux_tcc_elf_tcc_add_file,
    };
    return target == TargetFormat::Elf ? elf : pe;
}

void CollectError(void* opaque, const char* message)
{
    auto* log = static_cast<std::string*>(opaque);
    *log += message;
    if (log->empty() || log->back() != '\n')
    {
        *log += '\n';
    }
}

// TinyCC usa __va_arg para va_arg no SysV x86_64 (fora do alvo PE). O
// helper faz parte do libtcc1 e, como o Emux linka sem libc, e injetado no
// objeto C ELF gerado. A copia de 16 bytes no caminho de float e feita byte a
// byte para nao introduzir dependencia de memcpy.
const char* const kElfVaArgHelper = R"(#if defined __x86_64__ && !defined _WIN32
enum __emux_va_arg_type { __emux_va_gen_reg, __emux_va_float_reg, __emux_va_stack };
__attribute__((weak)) void *__va_arg(__builtin_va_list ap, int arg_type, int size, int align)
{
    size = (size + 7) & ~7;
    align = (align + 7) & ~7;
    switch ((enum __emux_va_arg_type)arg_type)
    {
    case __emux_va_gen_reg:
        if (ap->gp_offset + size <= 48)
        {
            ap->gp_offset += size;
            return ap->reg_save_area + ap->gp_offset - size;
        }
        goto use_overflow_area;
    case __emux_va_float_reg:
        if (ap->fp_offset < 128 + 48)
        {
            ap->fp_offset += 16;
            if (size == 8)
                return ap->reg_save_area + ap->fp_offset - 16;
            if (ap->fp_offset < 128 + 48)
            {
                char *dst = ap->reg_save_area + ap->fp_offset - 8;
                char *src = ap->reg_save_area + ap->fp_offset;
                for (int i = 0; i < 8; ++i) dst[i] = src[i];
                ap->fp_offset += 16;
                return ap->reg_save_area + ap->fp_offset - 32;
            }
        }
        goto use_overflow_area;
    case __emux_va_stack:
    use_overflow_area:
        ap->overflow_arg_area += size;
        ap->overflow_arg_area = (char *)(((long long)ap->overflow_arg_area + align - 1) & -align);
        return ap->overflow_arg_area - size;
    default:
        return 0;
    }
}
#endif
)";

#endif

} // namespace

bool CompileCToObjectFile(
    const std::vector<std::string>& codeBlocks,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& outputPath,
    const std::filesystem::path& tccRuntimeDir,
    TargetFormat target,
    std::string* outError
)
{
#ifdef _WIN32
    if (codeBlocks.empty())
    {
        return true;
    }

    const TccApi& tcc = GetTccApi(target);
    std::string log;
    TCCState* state = tcc.New();
    if (!state)
    {
        if (outError) *outError = "TccCompiler: could not create a TinyCC state.\n";
        return false;
    }

    tcc.SetErrorFunc(state, &log, CollectError);
    tcc.SetLibPath(state, tccRuntimeDir.string().c_str());

    if (tcc.SetOptions(state, "-nostdlib") != 0 ||
        tcc.SetOutputType(state, TCC_OUTPUT_OBJ) != 0)
    {
        tcc.Delete(state);
        if (outError) *outError = log.empty() ? "TccCompiler: could not configure TinyCC for object output.\n" : log;
        return false;
    }

    // Diretorios de include do projeto/fontes C (procurados antes dos
    // includes internos do TinyCC).
    for (const std::filesystem::path& includeDir : includeDirs)
    {
        if (includeDir.empty()) continue;
        tcc.AddIncludePath(state, includeDir.string().c_str());
    }

    // Todos os blocos sao compilados no mesmo estado TCC: simbolos de um
    // bloco ficam visiveis nos seguintes. O resultado e um unico objeto
    // relocavel, ligado depois pelo BuiltinLinker.
    for (const std::string& code : codeBlocks)
    {
        if (tcc.CompileString(state, code.c_str()) != 0)
        {
            tcc.Delete(state);
            if (outError) *outError = log.empty() ? "TccCompiler: could not compile embedded C code.\n" : log;
            return false;
        }
    }

    if (target == TargetFormat::Elf)
    {
        if (tcc.CompileString(state, kElfVaArgHelper) != 0)
        {
            tcc.Delete(state);
            if (outError) *outError = log.empty() ? "TccCompiler: could not compile ELF va_arg helper.\n" : log;
            return false;
        }
    }

    const int result = tcc.OutputFile(state, outputPath.string().c_str());
    tcc.Delete(state);
    if (result != 0)
    {
        if (outError) *outError = log.empty() ? "TccCompiler: could not write C object file.\n" : log;
        return false;
    }
    return true;
#else
    (void)codeBlocks;
    (void)includeDirs;
    (void)outputPath;
    (void)tccRuntimeDir;
    (void)target;
    if (outError) *outError = "TccCompiler: libtcc is only available on Windows in this phase.\n";
    return false;
#endif
}

bool PreprocessCFile(
    const std::filesystem::path& sourcePath,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& tccRuntimeDir,
    TargetFormat target,
    std::string& outPreprocessed,
    std::string* outError
)
{
#ifdef _WIN32
    const TccApi& tcc = GetTccApi(target);
    std::string log;
    TCCState* state = tcc.New();
    if (!state)
    {
        if (outError) *outError = "TccCompiler: could not create a TinyCC state for preprocessing.\n";
        return false;
    }

    tcc.SetErrorFunc(state, &log, CollectError);
    tcc.SetLibPath(state, tccRuntimeDir.string().c_str());

    if (tcc.SetOutputType(state, TCC_OUTPUT_PREPROCESS) != 0)
    {
        tcc.Delete(state);
        if (outError) *outError = log.empty() ? "TccCompiler: could not configure TinyCC for preprocessing.\n" : log;
        return false;
    }

    for (const std::filesystem::path& includeDir : includeDirs)
    {
        if (includeDir.empty()) continue;
        tcc.AddIncludePath(state, includeDir.string().c_str());
    }

    std::error_code ec;
    const std::filesystem::path tempPath =
        std::filesystem::temp_directory_path(ec) /
        ("emux_pp_" + std::to_string(std::hash<std::string>{}(sourcePath.string())) + ".i");
    FILE* ppFile = std::fopen(tempPath.string().c_str(), "wb");
    if (!ppFile)
    {
        tcc.Delete(state);
        if (outError) *outError = "TccCompiler: could not open temporary file for preprocessing.\n";
        return false;
    }

    tcc.SetPpfp(state, ppFile);
    const int rc = tcc.AddFile(state, sourcePath.string().c_str());
    std::fflush(ppFile);
    std::fclose(ppFile);
    tcc.Delete(state);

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
    (void)target;
    (void)outPreprocessed;
    if (outError) *outError = "TccCompiler: libtcc is only available on Windows in this phase.\n";
    return false;
#endif
}

} // namespace Emux
