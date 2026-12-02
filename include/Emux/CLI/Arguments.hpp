#pragma once

#include <string>

namespace Emux
{

struct Arguments
{
    std::string file;
    std::string output;
    std::string config;
    std::string arch;
    std::string subsystem;
    std::string semicolons;
    std::string opt;
    std::string linker;
    std::string generator;

    unsigned jobs = 0;
    bool force = false;
    bool dumpAst = false;
    bool dumpExir = false;
    bool help = false;
    bool version = false;

    // Integrated Test Runner
    bool test = false;
    std::string testPath;
    std::string testFilter;
};

Arguments ParseArguments(
    int argc,
    char** argv
);

}
