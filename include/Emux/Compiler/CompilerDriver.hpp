#pragma once

#include <Emux/Core/Abi.hpp>
#include <Emux/Core/Arch.hpp>
#include <Emux/Core/Config.hpp>
#include <Emux/Core/LinkerKind.hpp>
#include <Emux/Core/Subsystem.hpp>
#include <Emux/Compiler/Module.hpp>
#include <Emux/Compiler/Diagnostics.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Compiler/Semantic/SymbolTable.hpp>
#include <Emux/Exir/NonNativeLowering.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace Emux
{

struct BuildLayout
{
    std::filesystem::path Base;
    std::filesystem::path ExePath;
    std::filesystem::path CacheRoot;
    std::filesystem::path ObjDir;
    std::filesystem::path AsmDir;
    std::filesystem::path LinkDir;
    std::string ArchName;
    std::string CompilerKey;
};

struct CompilerDriverOptions
{
    std::optional<Architecture> arch;    // nullopt: manter a arquitetura do projeto
    std::optional<unsigned> optLevel;    // nullopt: manter a otimizacao do projeto
    LinkerKind linker = LinkerKind::Builtin; // etapa de link (e formato dos objetos)
    std::optional<GeneratorKind> generator; // nullopt: manter o gerador do projeto
    std::optional<TargetFormat> target;     // nullopt: manter o alvo do projeto
    Subsystem subsystem = Subsystem::Console;
    SemicolonMode semicolons = SemicolonMode::Optional;
    std::filesystem::path output;
    std::vector<std::filesystem::path> includes;
    std::filesystem::path executablePath; // argv[0] to locate std/ and tools
    std::filesystem::path runtimeCacheDir; // opcional: partilha cache do runtime entre builds
    unsigned jobs = 0;
    bool forceRebuild = false;
    bool quiet = false;
    bool dumpAst = false;
    bool dumpExir = false;
};

class CompilerDriver
{
public:
    explicit CompilerDriver(CompilerDriverOptions options = {});

    bool CompileProject(Config::Project& project, Diagnostics& diagnostics);

    bool CompileFile(
        const std::filesystem::path& sourceFile,
        const std::filesystem::path& outputFile,
        Diagnostics& diagnostics
    );

    // Fases modulares sobre a colecao de modulos:
    bool PrepareProject(Config::Project& project, Diagnostics& diagnostics);
    bool SetupModules(
        const Config::Project& project,
        std::vector<Module>& modules,
        std::vector<std::filesystem::path>& cSources,
        Diagnostics& diagnostics
    );
    bool RunFrontend(std::vector<Module>& modules, unsigned jobs, Diagnostics& diagnostics);
    bool RunSemantic(std::vector<Module>& modules, const Config::Project& project, Diagnostics& diagnostics, SemanticContext& projectInterface);
    bool PrepareBuildLayout(const Config::Project& project, const SemanticContext& projectInterface, std::vector<Module>& modules, BuildLayout& layout, Diagnostics& diagnostics);
    bool RunLowering(std::vector<Module>& modules, const Config::Project& project, unsigned jobs, Diagnostics& diagnostics);
    // Carrega runtime.emx do diretorio do executavel e passa-o pelo pipeline
    // completo. As rotinas ficam com o nome base (ex.: __emux_wadd) e os nomes
    // base vao para 'available'; o sufixo privado de cada modulo e acrescentado
    // so na injecao.
    bool LoadRuntime(
        const Config::Project& project,
        std::vector<std::unique_ptr<Exir::Function>>& functions,
        Exir::HelperSet& available,
        std::vector<Exir::Import>& imports,
        Diagnostics& diagnostics
    );
    // Injeta em cada modulo apenas as rotinas do runtime alcancaveis a partir
    // das chamadas registadas em 'used' (fecho transitivo sobre as chamadas
    // dentro do proprio runtime), mais as que o codegen referencia sem passar
    // pela IR. 'used' tem uma entrada por modulo, na mesma ordem.
    void InjectRuntime(
        std::vector<Module>& modules,
        const std::vector<std::unique_ptr<Exir::Function>>& functions,
        const Exir::HelperSet& available,
        const std::vector<Exir::Import>& runtimeImports,
        const std::vector<Exir::HelperSet>& used
    );
    // Etapa dedicada de otimizacao sobre Exir::Ir (pos-Lowering, pre-Generator).
    bool RunExirOptimization(std::vector<Module>& modules, unsigned optLevel);
    bool RunCodegen(std::vector<Module>& modules, const Config::Project& project, const BuildLayout& layout, unsigned jobs, Diagnostics& diagnostics, std::size_t& compiledCount);
    bool RunLink(std::vector<Module>& modules, const Config::Project& project, const SemanticContext& projectInterface, const BuildLayout& layout, std::size_t compiledCount, Diagnostics& diagnostics);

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
    unsigned ResolveJobCount(const Config::Project& project) const;

    // Interpreta headers C declarados via cimport nos modulos frontend e
    // registra os simbolos extraidos na tabela de simbolos unificada.
    // Recebe tanto os modulos agregados quanto os sources originais (para
    // acessar as diretivas cImport que podem ter sido perdidas na agregacao).
    bool ProcessCImports(
        std::vector<Module>& modules,
        const std::vector<Module>& sourceModules,
        const std::vector<std::filesystem::path>& cSources,
        Diagnostics& diagnostics);

    // Copia as funcoes C importadas para o SemanticContext, para que o
    // SemanticAnalyzer as reconheca como externas.
    void RegisterCImportedFunctions(SemanticContext& semanticContext) const;

    // Funcoes C importadas via cimport, com seus tipos Emux.
    struct CImportedFunction
    {
        std::string Name;               // nome completo no Emux (ex.: "Math::add")
        std::string Symbol;             // símbolo interno (ex.: "add")
        Type ReturnType;                // tipo de retorno Emux
        std::vector<Type> ParameterTypes;  // tipos de parâmetros Emux
        SourceLocation Location;
    };
    std::vector<CImportedFunction> m_CImportedFunctions;

    CompilerDriverOptions m_Options;
};

} // namespace Emux
