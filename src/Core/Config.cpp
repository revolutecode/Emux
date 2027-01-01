#include "Emux/Core/Arch.hpp"
#include <Emux/Core/Config.hpp>
#include <Emux/Core/TargetTriple.hpp>
#include <Emux/Core/TomlParser.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace Emux::Config
{
    namespace
    {
        const TomlValue* Find(const TomlTable& table, const std::string& key)
        {
            auto it = table.find(key);
            return it != table.end() ? &it->second : nullptr;
        }

        std::string GetString(const TomlTable& table, const std::string& key, const std::string& fallback)
        {
            if (const auto* val = Find(table, key); val && val->IsString())
            {
                return val->AsString();
            }
            return fallback;
        }

        std::string Lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        std::vector<fs::path> GetPathArray(const TomlTable& table, const std::string& key, const fs::path& baseDir)
        {
            std::vector<fs::path> out;
            const auto* val = Find(table, key);
            if (!val || !val->IsArray())
            {
                return out;
            }
            for (const auto& item : val->AsArray())
            {
                if (item.IsString())
                {
                    out.push_back((baseDir / item.AsString()).lexically_normal());
                }
            }
            return out;
        }
    }

    std::optional<Project> Load(const fs::path& path)
    {
        std::string error;
        return Load(path, error);
    }

    std::optional<Project> Load(const fs::path& path, std::string& outError)
    {
        const auto fail = [&outError](std::string message) -> std::optional<Project>
        {
            outError = std::move(message);
            return std::nullopt;
        };

        std::ifstream file(path);
        if (!file.is_open())
        {
            return fail("Could not open config file - " + path.string());
        }

        std::ostringstream buffer;
        buffer << file.rdbuf();

        const auto parsed = ParseToml(buffer.str());
        if (!parsed)
        {
            return fail("Invalid TOML syntax in " + path.string());
        }

        const TomlTable& root = *parsed;
        const auto* projectVal = Find(root, "project");
        if (!projectVal || !projectVal->IsTable())
        {
            return fail("Missing [project] table in " + path.string());
        }

        const TomlTable& projectTable = projectVal->AsTable();
        const auto* nameVal = Find(projectTable, "name");
        if (!nameVal || !nameVal->IsString())
        {
            return fail("Missing or invalid 'project.name' in " + path.string());
        }

        const fs::path baseDir = fs::absolute(path).parent_path();

        Project project;
        project.name = nameVal->AsString();
        project.type = GetString(projectTable, "type", "executable");

        // A STL e um caminho de include implicito (junto ao emux.exe);
        // este campo serve apenas para diretorios extra do projeto.
        project.include = GetPathArray(projectTable, "include", baseDir);
        project.sources = GetPathArray(projectTable, "sources", baseDir);

        // Dependencias do projeto (projetos de que este depende)
        if (const auto* depsVal = Find(projectTable, "dependencies"); depsVal && depsVal->IsArray())
        {
            for (const auto& item : depsVal->AsArray())
            {
                if (item.IsString())
                {
                    fs::path depPath = (baseDir / item.AsString()).lexically_normal();
                    project.dependencies.push_back({
                        .name = depPath.stem().string(),
                        .path = depPath
                    });
                }
                else if (item.IsTable())
                {
                    const TomlTable& depTable = item.AsTable();
                    const auto* depPathVal = Find(depTable, "path");
                    if (!depPathVal || !depPathVal->IsString())
                    {
                        return fail("Dependency entry in [project].dependencies is missing 'path'.");
                    }
                    std::string depName = GetString(depTable, "name", "");
                    fs::path depPath = (baseDir / depPathVal->AsString()).lexically_normal();
                    if (depName.empty())
                    {
                        depName = depPath.stem().string();
                    }
                    project.dependencies.push_back({
                        .name = depName,
                        .path = depPath
                    });
                }
            }
        }

        // Subprojetos contidos
        project.subprojects = GetPathArray(projectTable, "subprojects", baseDir);

        if (const auto* buildVal = Find(root, "build"); buildVal && buildVal->IsTable())
        {
            const TomlTable& build = buildVal->AsTable();

            if (const auto* outVal = Find(build, "output"); outVal && outVal->IsString())
            {
                const std::string& rawOut = outVal->AsString();
                project.output = rawOut;
                if (!rawOut.empty() && (rawOut.back() == '/' || rawOut.back() == '\\'))
                {
                    project.output /= project.name;
                }
                if (project.output.is_relative())
                {
                    project.output = (baseDir / project.output).lexically_normal();
                }
            }

            bool hasTarget = false;
            if (const auto* targetVal = Find(build, "target"))
            {
                if (!targetVal->IsString())
                {
                    return fail("Invalid build.target: expected a string triple such as \"" +
                        TargetTripleName(Architecture::X86_64, DefaultTargetFormat()) + "\".");
                }
                const std::string raw = targetVal->AsString();
                const auto triple = TargetTripleFromString(raw);
                if (!triple)
                {
                    return fail("Invalid build.target \"" + raw + "\". Use a canonical triple: " +
                        TargetTripleCanonicalList() + ".");
                }
                project.arch = triple->Arch;
                project.target = triple->Format;
                hasTarget = true;
            }

            if (const auto* archVal = Find(build, "arch"))
            {
                if (!archVal->IsString())
                {
                    return fail("Invalid build.arch: expected a string such as \"64\" or \"32\".");
                }
                const std::string raw = archVal->AsString();
                const auto arch = Emux::TryArchFromString(raw);
                if (!arch)
                {
                    return fail("Invalid build.arch \"" + raw + "\". Use build.target = \"<triple>\" (" +
                        TargetTripleCanonicalList() + ") instead; the legacy values \"64\" and \"32\" remain accepted.");
                }
                if (hasTarget && *arch != project.arch)
                {
                    return fail("Conflicting build.target and build.arch in " + path.string() +
                        ": build.arch selects " + std::string(ArchitectureName(*arch)) +
                        " but build.target selects " + std::string(ArchitectureName(project.arch)) + ".");
                }
                project.arch = *arch;
            }

            if (const auto* jobsVal = Find(build, "jobs"); jobsVal && jobsVal->IsInt() && jobsVal->AsInt() >= 0)
            {
                project.jobs = static_cast<unsigned>(jobsVal->AsInt());
            }

            if (auto subsystem = SubsystemFromString(GetString(build, "subsystem", "console")))
            {
                project.subsystem = *subsystem;
            }

            if (auto semicolons = SemicolonModeFromString(GetString(build, "semicolons", "optional")))
            {
                project.semicolons = *semicolons;
            }

            if (const auto* linkerVal = Find(build, "linker"))
            {
                if (!linkerVal->IsString())
                {
                    return fail("Invalid build.linker: expected a string (use \"builtin\").");
                }
                const std::string raw = linkerVal->AsString();
                if (auto linker = LinkerKindFromString(raw))
                {
                    project.linker = *linker;
                }
                else
                {
                    const std::string lower = Lower(raw);
                    if (lower == "gcc" || lower == "tcc" || lower == "nasm")
                    {
                        return fail("build.linker = \"" + raw + "\" is no longer supported: the " +
                            lower + " linker was removed; use \"builtin\".");
                    }
                    return fail("Unknown build.linker \"" + raw + "\" (use \"builtin\").");
                }
            }

            if (const auto* generatorVal = Find(build, "generator"))
            {
                if (!generatorVal->IsString())
                {
                    return fail("Invalid build.generator: expected a string (use \"asmjit\").");
                }
                const std::string raw = generatorVal->AsString();
                if (auto generator = GeneratorKindFromString(raw))
                {
                    project.generator = *generator;
                }
                else
                {
                    return fail("Invalid build.generator \"" + raw +
                        "\": only \"asmjit\" is supported (nasm, gcc and tcc were removed).");
                }
            }

            // build.optimize aceita inteiro (0/1/2) ou string ("O2").
            if (const auto* optVal = Find(build, "optimize"))
            {
                unsigned level = 0;
                if (optVal->IsInt() && optVal->AsInt() >= 0)
                {
                    level = static_cast<unsigned>(optVal->AsInt());
                }
                else if (optVal->IsString())
                {
                    const std::string& text = optVal->AsString();
                    if (text == "0" || text == "O0" || text == "o0") level = 0;
                    else if (text == "1" || text == "O1" || text == "o1") level = 1;
                    else if (text == "2" || text == "O2" || text == "o2") level = 2;
                }
                project.opt = level;
            }
        }

        return project;
    }
}
