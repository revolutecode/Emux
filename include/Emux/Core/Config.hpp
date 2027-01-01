#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <Emux/Core/Arch.hpp>
#include <Emux/Core/GeneratorKind.hpp>
#include <Emux/Core/LinkerKind.hpp>
#include <Emux/Core/ObjectFormat.hpp>
#include <Emux/Core/Semicolon.hpp>
#include <Emux/Core/Subsystem.hpp>

namespace Emux::Config
{
    struct Dependency
    {
        std::string name;
        std::filesystem::path path; // path to project directory or project.toml
    };

    struct Project
    {
        std::string name;
        std::string type = "executable";
        Architecture arch = Architecture::X86_64;
        Subsystem subsystem = Subsystem::Console;
        SemicolonMode semicolons = SemicolonMode::Optional;
        LinkerKind linker = LinkerKind::Builtin;
        GeneratorKind generator = GeneratorKind::AsmJit;
        TargetFormat target = DefaultTargetFormat();
        unsigned opt = 0;
        unsigned jobs = 0;
        std::filesystem::path output;
        std::vector<std::filesystem::path> include;
        std::vector<std::filesystem::path> sources;
        std::vector<Dependency> dependencies;
        std::vector<std::filesystem::path> subprojects;
    };

    std::optional<Project> Load(const std::filesystem::path& path);
    // Variante com mensagem de erro detalhada (validacao de campos/triplo).
    std::optional<Project> Load(const std::filesystem::path& path, std::string& outError);
}
