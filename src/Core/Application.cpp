#include <Emux/Core/Application.hpp>
#include <Emux/CLI/Arguments.hpp>
#include <Emux/Compiler/CompilerDriver.hpp>
#include <Emux/Core/Logger.hpp>
#include <Emux/Core/Version.hpp>
#include <Emux/Test/TestRunner.hpp>

#include <filesystem>
#include <unordered_set>

namespace fs = std::filesystem;

namespace Emux
{

int Application::Run(
    int argc,
    char** argv
)
{
    Logger::Info("Starting Emux...");

    auto args = ParseArguments(argc, argv);

    if (args.version)
    {
        Logger::Info(
            "Emux " + std::string(kEmuxVersion) +
            " (object format " + std::to_string(kObjectFormatVersion) + ")"
        );
        return EXIT_SUCCESS;
    }
    if (args.help)
    {
        return EXIT_SUCCESS;
    }

    if (args.test)
    {
        Test::TestRunner::Options testOptions;
        testOptions.targetPath = args.testPath;
        testOptions.filter = args.testFilter;
        testOptions.emuxPath = argv[0];
        testOptions.jobs = args.jobs;
        Test::TestRunner runner(testOptions);
        return runner.Run();
    }

    try
    {
        std::optional<Architecture> cliArch;
        if (!args.arch.empty())
        {
            cliArch = ArchFromString(args.arch);
        }

        Config::Project project;
        fs::path executablePath = argv[0];

        if (!args.file.empty() && fs::exists(args.file))
        {
            fs::path filePath = fs::absolute(args.file).lexically_normal();
            fs::path sourceDir = filePath.parent_path();

            project = Config::Project{
                .name = filePath.filename().string(),
                .type = { "executable" },
                .arch = cliArch.value_or(Architecture::X86_64),
                .output = filePath.stem(),
                .include = CompilerDriver::DefaultIncludeDirectories(sourceDir, executablePath),
                .sources = { filePath }
            };
        }
        else if (!args.config.empty() && fs::exists(args.config))
        {
            auto loaded = Config::Load(args.config);
            if (!loaded)
            {
                Logger::Fatal("Could not read config file - " + args.config);
                return EXIT_FAILURE;
            }

            project = *loaded;
            if (cliArch)
            {
                project.arch = *cliArch;
            }

            std::unordered_set<std::string> visitedProjects;
            visitedProjects.insert(fs::absolute(args.config).lexically_normal().string());
            std::string depError;
            if (!CompilerDriver::ResolveProjectDependencies(project, visitedProjects, depError))
            {
                Logger::Fatal(depError);
                return EXIT_FAILURE;
            }
        }
        else if (!args.file.empty())
        {
            Logger::Fatal("Input file not found - " + args.file);
            return EXIT_FAILURE;
        }
        else if (!args.config.empty())
        {
            Logger::Fatal("Config file not found - " + args.config);
            return EXIT_FAILURE;
        }
        else
        {
            Logger::Fatal("No input file or config specified.");
            return EXIT_FAILURE;
        }

        CompilerDriverOptions options;
        options.executablePath = executablePath;
        options.forceRebuild = args.force;
        options.jobs = args.jobs;

        if (!args.output.empty())
        {
            project.output = args.output;
        }

        if (!args.subsystem.empty())
        {
            auto parsed = SubsystemFromString(args.subsystem);
            if (!parsed)
            {
                Logger::Fatal("Unknown subsystem '" + args.subsystem + "' (use console or windows).");
                return EXIT_FAILURE;
            }
            project.subsystem = *parsed;
        }
        Logger::Info(std::string("Subsystem: ") + SubsystemName(project.subsystem) + ".");

        if (!args.semicolons.empty())
        {
            auto parsed = SemicolonModeFromString(args.semicolons);
            if (!parsed)
            {
                Logger::Fatal("Unknown semicolon mode '" + args.semicolons + "' (use optional or required).");
                return EXIT_FAILURE;
            }
            project.semicolons = *parsed;
        }
        Logger::Info(std::string("Semicolons: ") + SemicolonModeName(project.semicolons) + ".");

        if (!args.opt.empty())
        {
            const std::string& text = args.opt;
            if (text == "0" || text == "O0" || text == "o0") project.opt = 0;
            else if (text == "1" || text == "O1" || text == "o1") project.opt = 1;
            else if (text == "2" || text == "O2" || text == "o2") project.opt = 2;
            else
            {
                Logger::Fatal("Unknown optimization level '" + text + "' (use 0, 1 or 2).");
                return EXIT_FAILURE;
            }
        }
        Logger::Info("Optimization: -O" + std::to_string(project.opt) + ".");
        Logger::Info("Project loaded successfully.");

        CompilerDriver driver(options);
        Diagnostics diagnostics;
        bool ok = driver.CompileProject(project, diagnostics);
        diagnostics.Print();

        if (ok)
        {
            Logger::Info("Finished successfully.");
            return EXIT_SUCCESS;
        }
        return EXIT_FAILURE;
    }
    catch (const std::exception& e)
    {
        Logger::Fatal(e.what());
        return EXIT_FAILURE;
    }
}

} // namespace Emux
