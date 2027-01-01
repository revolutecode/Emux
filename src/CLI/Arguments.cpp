#include <Emux/CLI/Arguments.hpp>

#include "cxxopts.hpp"
#include <iostream>
#include <algorithm>
#include <filesystem>
#include <string_view>

namespace Emux
{

Arguments ParseArguments(
    int argc,
    char** argv
)
{
    Arguments args;

    // `-a/--arch` foi substituido por `--target <triple>`. Interceptar antes
    // do cxxopts garante uma mensagem clara em vez de "unknown option".
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg(argv[i] ? argv[i] : "");
        if (arg == "--") break;
        if (arg == "-a" || arg.starts_with("--arch") ||
            (arg.starts_with("-a") && !arg.starts_with("--")))
        {
            args.error = "Option '--arch' (-a) was removed; use --target <triple> "
                "(e.g. x86_64-windows-pe or x86_64-linux-elf).";
            return args;
        }
    }

    cxxopts::Options options("Emux", "Emux compiler");

    options.add_options()
        ("h,help", "Show help")
        ("v,version", "Show version")
        ("s,subsystem", "PE subsystem: console or windows", cxxopts::value<std::string>())
        ("semicolons", "Semicolon requirement: optional or required", cxxopts::value<std::string>())
        ("linker", "Linker stage: builtin (default; native PE/ELF executable writer)", cxxopts::value<std::string>())
        ("generator", "Code generator: asmjit (default; direct machine code)", cxxopts::value<std::string>())
        ("target", "Target triple: x86_64-windows-pe, x86-windows-pe, x86_64-linux-elf or x86-linux-elf (aliases: pe, elf)", cxxopts::value<std::string>())
        ("O,opt", "Optimization level: 0 (none), 1 (Exir passes), 2 (Exir passes + register peephole)", cxxopts::value<std::string>())
        ("o,output", "Output file", cxxopts::value<std::string>())
        ("j,jobs", "Parallel jobs (default: hardware threads)", cxxopts::value<unsigned>())
        ("force", "Rebuild all modules, ignoring the cache")
        ("dump-ast", "Dump AST to <output>.ast")
        ("dump-exir", "Dump Exir before and after optimization (<output>.pre.exir and <output>.exir)")
        ("c,config", "Project config file (must be project.toml)", cxxopts::value<std::string>()->default_value("./project.toml"))
        ("test", "Run integrated test runner on specified directory, file, or suite", cxxopts::value<std::string>()->implicit_value(""))
        ("test-filter", "Filter test names by substring pattern", cxxopts::value<std::string>())
        ("wsl", "Execute ELF test binaries via WSL (Windows Subsystem for Linux)")
        ("wsl-distro", "WSL distribution name for --wsl (e.g. Debian, Alpine)", cxxopts::value<std::string>())
        ("input", "Input file or subcommand (init)", cxxopts::value<std::string>())
        ("init-dir", "Target directory for 'init'", cxxopts::value<std::string>());
   
    options.parse_positional({"input", "init-dir"});

    cxxopts::ParseResult result;
    try
    {
        result = options.parse(argc, argv);
    }
    catch (const cxxopts::exceptions::exception& ex)
    {
        args.error = std::string("Invalid command line: ") + ex.what();
        return args;
    }

    if (result.count("help"))
    {
        std::cout << options.help() << '\n';
        args.help = true;
        return args;
    }

    if (result.count("version"))
    {
        args.version = true;
        return args;
    }


    if (result.count("input"))
    {
        args.file = result["input"].as<std::string>();
    }

    if (args.file == "init")
    {
        args.init = true;
        args.file.clear();
        if (result.count("init-dir"))
        {
            args.initDir = result["init-dir"].as<std::string>();
        }
        return args;
    }

    if (result.count("test"))
    {
        args.test = true;
        args.testPath = result["test"].as<std::string>();
        if (args.testPath.empty() && !args.file.empty())
        {
            args.testPath = args.file;
            args.file.clear();
        }
    }

    if (result.count("test-filter"))
    {
        args.test = true;
        args.testFilter = result["test-filter"].as<std::string>();
    }

    args.wsl = result.count("wsl") > 0;
    if (result.count("wsl-distro"))
    {
        args.wslDistro = result["wsl-distro"].as<std::string>();
    }

    if (result.count("subsystem"))
    {
        args.subsystem = result["subsystem"].as<std::string>();
    }

    if (result.count("semicolons"))
    {
        args.semicolons = result["semicolons"].as<std::string>();
    }

    if (result.count("opt"))
    {
        args.opt = result["opt"].as<std::string>();
    }

    if (result.count("linker"))
    {
        args.linker = result["linker"].as<std::string>();
    }

    if (result.count("generator"))
    {
        args.generator = result["generator"].as<std::string>();
    }

    if (result.count("target"))
    {
        args.target = result["target"].as<std::string>();
    }


    args.config = result["config"].as<std::string>();
    args.dumpAst = result.count("dump-ast") > 0;
    args.dumpExir = result.count("dump-exir") > 0;

    if (result.count("output"))
    {
        args.output = result["output"].as<std::string>();
    }

    if (result.count("jobs"))
    {
        args.jobs = result["jobs"].as<unsigned>();
    }

    if (result.count("force"))
    {
        args.force = true;
    }

    return args;
}

}
