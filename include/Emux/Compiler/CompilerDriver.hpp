#pragma once

#include <Emux/Core/Arch.hpp>
#include <Emux/Core/Config.hpp>
#include <Emux/Core/Subsystem.hpp>
#include <Emux/Compiler/Diagnostics.hpp>

#include <filesystem>
#include <string>
#include <vector>
#include <unordered_set>

namespace Emux
{

struct CompilerDriverOptions
{
    Architecture arch = Architecture::X86_64;
    unsigned optLevel = 0;
    Subsystem subsystem = Subsystem::Console;
    SemicolonMode semicolons = SemicolonMode::Optional;
    std::filesystem::path output;
    std::vector<std::filesystem::path> includes;
    std::filesystem::path executablePath; // argv[0] to locate std/ and tools
    std::filesystem::path runtimeCacheDir; // opcional: partilha cache do runtime entre builds
    unsigned jobs = 0;
    bool forceRebuild = false;
    bool quiet = false;
};

class CompilerDriver
{
public:
    explicit CompilerDriver(CompilerDriverOptions options = {});

    // Executa o pipeline de compilação completo de um projeto
    bool CompileProject(Config::Project& project, Diagnostics& diagnostics);

    // Atalho para compilar um ficheiro fonte direto para executável
    bool CompileFile(
        const std::filesystem::path& sourceFile,
        const std::filesystem::path& outputFile,
        Diagnostics& diagnostics
    );

    const CompilerDriverOptions& GetOptions() const { return m_Options; }
    void SetOptions(const CompilerDriverOptions& options) { m_Options = options; }

    static std::vector<std::filesystem::path> DefaultIncludeDirectories(
        const std::filesystem::path& sourceDir,
        const std::filesystem::path& executablePath
    );

    static bool ResolveProjectDependencies(
        Config::Project& project,
        std::unordered_set<std::string>& visited,
        std::string& outError
    );

private:
    // Aplica os overrides do driver ao projeto e valida fontes/saida.
    bool PrepareProject(Config::Project& project, Diagnostics& diagnostics);

    CompilerDriverOptions m_Options;
};

} // namespace Emux
