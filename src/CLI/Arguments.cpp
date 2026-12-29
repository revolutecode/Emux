#include <Emux/CLI/Arguments.hpp>

#include "cxxopts.hpp"
#include <iostream>
#include <algorithm>
#include <filesystem>

namespace Emux
{

Arguments ParseArguments(
    int argc,
    char** argv
)
{
    Arguments args;

    cxxopts::Options options("Emux", "Emux compiler");

    options.add_options()
        ("h,help", "Show help")
        ("v,version", "Show version")
        ("a,arch", "Target architecture: x86 or x86_64", cxxopts::value<std::string>())
        ("s,subsystem", "PE subsystem: console or windows", cxxopts::value<std::string>())
        ("semicolons", "Semicolon requirement: optional or required", cxxopts::value<std::string>())
        ("linker", "Link stage: gcc (default), tcc (ELF objects + libtcc), or builtin (native PE64 + embedded runtime)", cxxopts::value<std::string>())
        ("generator", "Code generator: nasm (default, assembly text) or asmjit (direct COFF/ELF x64)", cxxopts::value<std::string>())
        ("target", "Output executable format: pe or elf", cxxopts::value<std::string>())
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

    auto result = options.parse(argc, argv);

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

    if (result.count("arch"))
    {
        args.arch = result["arch"].as<std::string>();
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
