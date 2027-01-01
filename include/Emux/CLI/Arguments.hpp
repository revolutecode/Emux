#pragma once

#include <string>

namespace Emux
{

struct Arguments
{
    std::string file;
    std::string output;
    std::string config;
    std::string subsystem;
    std::string semicolons;
    std::string opt;
    std::string linker;
    std::string generator;
    std::string target;

    unsigned jobs = 0;
    bool force = false;
    bool dumpAst = false;
    bool dumpExir = false;
    bool help = false;
    bool version = false;
    std::string error;

    // Project initialization (`emux init [dir]`)
    bool init = false;
    std::string initDir;

    // Integrated Test Runner
    bool test = false;
    std::string testPath;
    std::string testFilter;
    bool wsl = false;
    std::string wslDistro;
};

Arguments ParseArguments(
    int argc,
    char** argv
);

}
