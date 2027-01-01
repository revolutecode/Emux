#include <Emux/Core/Application.hpp>
#include <Emux/CLI/Arguments.hpp>
#include <Emux/Compiler/CompilerDriver.hpp>
#include <Emux/Core/Logger.hpp>
#include <Emux/Core/TargetTriple.hpp>
#include <Emux/Core/Version.hpp>
#include <Emux/Test/TestRunner.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <unordered_set>

namespace fs = std::filesystem;

namespace Emux
{

namespace
{

std::string LowerCopy(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool ParseLinkerValue(const std::string& value, LinkerKind& out)
{
    if (const auto parsed = LinkerKindFromString(value))
    {
        out = *parsed;
        return true;
    }
    const std::string lower = LowerCopy(value);
    if (lower == "gcc" || lower == "tcc" || lower == "nasm")
    {
        Logger::Fatal("The '" + lower + "' linker was removed; use --linker builtin.");
    }
    else
    {
        Logger::Fatal("Unknown linker '" + value + "' (use builtin).");
    }
    return false;
}

bool ParseGeneratorValue(const std::string& value, GeneratorKind& out)
{
    if (const auto parsed = GeneratorKindFromString(value))
    {
        out = *parsed;
        return true;
    }
    const std::string lower = LowerCopy(value);
    if (lower == "nasm")
    {
        Logger::Fatal("The NASM generator was removed; use --generator asmjit.");
    }
    else
    {
        Logger::Fatal("Unknown generator '" + value + "' (use asmjit).");
    }
    return false;
}

bool ParseCliTarget(const Arguments& args, std::optional<TargetTriple>& out)
{
    if (args.target.empty()) return true;
    const auto parsed = TargetTripleFromString(args.target);
    if (!parsed)
    {
        Logger::Fatal("Invalid target '" + args.target + "'. Use a canonical triple: " +
            TargetTripleCanonicalList() + " (short aliases: pe, elf).");
        return false;
    }
    out = *parsed;
    return true;
}

int RunInit(const Arguments& args)
{
    const fs::path targetDir = args.initDir.empty()
        ? fs::current_path()
        : fs::absolute(args.initDir).lexically_normal();

    if (!args.initDir.empty() && !fs::exists(targetDir))
    {
        std::error_code ec;
        if (!fs::create_directories(targetDir, ec) || ec)
        {
            Logger::Fatal("Could not create directory - " + targetDir.string());
            return EXIT_FAILURE;
        }
    }

    if (!fs::is_directory(targetDir))
    {
        Logger::Fatal("Target path is not a directory - " + targetDir.string());
        return EXIT_FAILURE;
    }

    const fs::path configPath = targetDir / "project.toml";
    if (fs::exists(configPath))
    {
        Logger::Fatal("project.toml already exists in " + targetDir.string());
        return EXIT_FAILURE;
    }

    std::string projectName = targetDir.filename().string();
    if (projectName.empty() || projectName == "." || projectName == "..")
    {
        projectName = "app";
    }

    const fs::path mainPath = targetDir / "main.emx";
    if (!fs::exists(mainPath))
    {
        std::ofstream mainFile(mainPath);
        if (!mainFile.is_open())
        {
            Logger::Fatal("Could not write " + mainPath.string());
            return EXIT_FAILURE;
        }

        mainFile << "#include \"io.emx\"\n"
                 << "\n"
                 << "[Main]\n"
                 << "import std\n"
                 << "\n"
                 << "global Start() i32 {\n"
                 << "    std::println(\"Hello, World!\")\n"
                 << "    return 0\n"
                 << "}\n";
    }

    {
        std::ofstream configFile(configPath);
        if (!configFile.is_open())
        {
            Logger::Fatal("Could not write " + configPath.string());
            return EXIT_FAILURE;
        }

        configFile << "[project]\n"
                   << "name = \"" << projectName << "\"\n"
                   << "type = \"executable\"\n"
                   << "include = [\".\"]\n"
                   << "sources = [\"main.emx\"]\n"
                   << "\n"
                   << "[build]\n"
                   << "target = \"" << TargetTripleName(Architecture::X86_64, DefaultTargetFormat()) << "\"\n"
                   << "output = \"build/\"\n";
    }

    Logger::Info("Initialized Emux project '" + projectName + "' in " + targetDir.string() + ".");
    Logger::Info("Created: project.toml, main.emx");
    Logger::Info("Run 'emux' inside the project directory to build.");
    return EXIT_SUCCESS;
}

int RunTests(const Arguments& args, const char* executablePath)
{
    Test::TestRunner::Options testOptions;
    testOptions.targetPath = args.testPath;
    testOptions.filter = args.testFilter;
    testOptions.emuxPath = executablePath;
    testOptions.jobs = args.jobs;
    if (!args.linker.empty())
    {
        if (!ParseLinkerValue(args.linker, testOptions.linker)) return EXIT_FAILURE;
    }
    if (!args.generator.empty())
    {
        if (!ParseGeneratorValue(args.generator, testOptions.generator)) return EXIT_FAILURE;
    }
    testOptions.useWsl = args.wsl;
    testOptions.wslDistro = args.wslDistro;

    std::optional<TargetTriple> cliTarget;
    if (!ParseCliTarget(args, cliTarget)) return EXIT_FAILURE;
    if (cliTarget)
    {
        const std::string canonical = TargetTripleName(*cliTarget);
        if (LowerCopy(args.target) != canonical)
        {
            Logger::Info("Target '" + args.target + "' resolved to '" + canonical + "'.");
        }
        testOptions.arch = cliTarget->Arch;
        testOptions.target = cliTarget->Format;
    }
    else if (args.wsl)
    {
        testOptions.target = TargetFormat::Elf;
    }
    Test::TestRunner runner(testOptions);
    return runner.Run();
}

std::optional<unsigned> ParseOptLevel(const std::string& text)
{
    if (text == "0" || text == "O0" || text == "o0") return 0;
    if (text == "1" || text == "O1" || text == "o1") return 1;
    if (text == "2" || text == "O2" || text == "o2") return 2;
    return std::nullopt;
}

bool LoadSingleFileProject(
    const fs::path& filePath,
    const fs::path& executablePath,
    const std::optional<TargetTriple>& cliTarget,
    Config::Project& project
)
{
    const fs::path abs = fs::absolute(filePath).lexically_normal();
    project.name = abs.filename().string();
    project.type = "executable";
    project.arch = cliTarget ? cliTarget->Arch : Architecture::X86_64;
    project.target = cliTarget ? cliTarget->Format : DefaultTargetFormat();
    project.output = abs.stem();
    project.include = CompilerDriver::DefaultIncludeDirectories(abs.parent_path(), executablePath);
    project.sources = { abs };
    return true;
}

bool LoadConfigProject(
    const fs::path& configPath,
    const std::optional<TargetTriple>& cliTarget,
    Config::Project& project
)
{
    const fs::path resolvedPath = fs::is_directory(configPath)
        ? (configPath / "project.toml")
        : configPath;

    if (resolvedPath.filename() != "project.toml")
    {
        Logger::Fatal("Project config file must be named 'project.toml' (got '" + resolvedPath.filename().string() + "').");
        return false;
    }

    std::string loadError;
    auto loaded = Config::Load(resolvedPath, loadError);
    if (!loaded)
    {
        Logger::Fatal("Could not read config file - " + resolvedPath.string() +
            (loadError.empty() ? std::string() : " (" + loadError + ")"));
        return false;
    }

    project = *loaded;
    if (cliTarget)
    {
        project.arch = cliTarget->Arch;
        project.target = cliTarget->Format;
    }

    std::unordered_set<std::string> visited;
    visited.insert(fs::absolute(resolvedPath).lexically_normal().string());
    std::string depError;
    if (!CompilerDriver::ResolveProjectDependencies(project, visited, depError))
    {
        Logger::Fatal(depError);
        return false;
    }
    return true;
}

bool LoadProjectFromArgs(
    const Arguments& args,
    const fs::path& executablePath,
    const std::optional<TargetTriple>& cliTarget,
    Config::Project& project
)
{
    if (!args.file.empty() && fs::exists(args.file))
        return LoadSingleFileProject(args.file, executablePath, cliTarget, project);
    if (!args.config.empty())
    {
        const fs::path resolved = fs::is_directory(args.config)
            ? (fs::path(args.config) / "project.toml")
            : fs::path(args.config);
        if (fs::exists(resolved))
            return LoadConfigProject(resolved, cliTarget, project);
    }

    if (!args.file.empty()) Logger::Fatal("Input file not found - " + args.file);
    else if (!args.config.empty()) Logger::Fatal("Required project config 'project.toml' not found - " + args.config);
    else Logger::Fatal("No input file or project.toml specified.");
    return false;
}

bool ApplyCliOverrides(
    Config::Project& project,
    const Arguments& args,
    const std::optional<TargetTriple>& cliTarget
)
{
    if (cliTarget)
    {
        project.arch = cliTarget->Arch;
        project.target = cliTarget->Format;
    }

    if (!args.output.empty()) project.output = args.output;

    if (!args.subsystem.empty())
    {
        const auto parsed = SubsystemFromString(args.subsystem);
        if (!parsed)
        {
            Logger::Fatal("Unknown subsystem '" + args.subsystem + "' (use console or windows).");
            return false;
        }
        project.subsystem = *parsed;
    }

    if (!args.semicolons.empty())
    {
        const auto parsed = SemicolonModeFromString(args.semicolons);
        if (!parsed)
        {
            Logger::Fatal("Unknown semicolon mode '" + args.semicolons + "' (use optional or required).");
            return false;
        }
        project.semicolons = *parsed;
    }

    if (!args.opt.empty())
    {
        const auto parsed = ParseOptLevel(args.opt);
        if (!parsed)
        {
            Logger::Fatal("Unknown optimization level '" + args.opt + "' (use 0, 1 or 2).");
            return false;
        }
        project.opt = *parsed;
    }

    if (!args.linker.empty())
    {
        if (!ParseLinkerValue(args.linker, project.linker)) return false;
    }

    if (!args.generator.empty())
    {
        if (!ParseGeneratorValue(args.generator, project.generator)) return false;
    }
    return true;
}

int RunBuild(const Arguments& args, const fs::path& executablePath)
{
    std::optional<TargetTriple> cliTarget;
    if (!ParseCliTarget(args, cliTarget)) return EXIT_FAILURE;

    Config::Project project;
    if (!LoadProjectFromArgs(args, executablePath, cliTarget, project)) return EXIT_FAILURE;
    if (!ApplyCliOverrides(project, args, cliTarget)) return EXIT_FAILURE;

    if (cliTarget)
    {
        const std::string canonical = TargetTripleName(*cliTarget);
        if (LowerCopy(args.target) != canonical)
        {
            Logger::Info("Target '" + args.target + "' resolved to '" + canonical + "'.");
        }
    }

    Logger::Info("Target: " + TargetTripleName(project.arch, project.target) + ".");
    Logger::Info(std::string("Subsystem: ") + SubsystemName(project.subsystem) + ".");
    Logger::Info(std::string("Semicolons: ") + SemicolonModeName(project.semicolons) + ".");
    Logger::Info(std::string("Linker: ") + LinkerKindName(project.linker) + ".");
    Logger::Info(std::string("Generator: ") + GeneratorKindName(project.generator) + ".");
    Logger::Info("Optimization: -O" + std::to_string(project.opt) + ".");
    Logger::Info("Project loaded successfully.");

    CompilerDriverOptions options;
    options.arch = project.arch;
    options.target = project.target;
    options.executablePath = executablePath;
    options.forceRebuild = args.force;
    options.dumpAst = args.dumpAst;
    options.dumpExir = args.dumpExir;
    options.jobs = args.jobs;

    CompilerDriver driver(options);
    Diagnostics diagnostics;
    const bool ok = driver.CompileProject(project, diagnostics);
    diagnostics.Print();

    if (!ok) return EXIT_FAILURE;
    Logger::Info("Finished successfully.");
    return EXIT_SUCCESS;
}

} // namespace

int Application::Run(int argc, char** argv)
{
    Logger::Info("Starting Emux...");
    auto args = ParseArguments(argc, argv);

    if (!args.error.empty())
    {
        Logger::Fatal(args.error);
        return EXIT_FAILURE;
    }
    if (args.version)
    {
        Logger::Info("Emux " + std::string(kEmuxVersion) + " (object format " + std::to_string(kObjectFormatVersion) + ")");
        return EXIT_SUCCESS;
    }
    if (args.help) return EXIT_SUCCESS;
    if (args.init) return RunInit(args);
    if (args.test) return RunTests(args, argv[0]);

    try { return RunBuild(args, argv[0]); }
    catch (const std::exception& e)
    {
        Logger::Fatal(e.what());
        return EXIT_FAILURE;
    }
}

} // namespace Emux
