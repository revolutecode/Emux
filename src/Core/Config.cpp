#include "Emux/Core/Arch.hpp"
#include <Emux/Core/Config.hpp>
#include <Emux/Core/TomlParser.hpp>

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
        std::ifstream file(path);
        if (!file.is_open())
        {
            return std::nullopt;
        }

        std::ostringstream buffer;
        buffer << file.rdbuf();

        const auto parsed = ParseToml(buffer.str());
        if (!parsed)
        {
            return std::nullopt;
        }

        const TomlTable& root = *parsed;
        const auto* projectVal = Find(root, "project");
        if (!projectVal || !projectVal->IsTable())
        {
            return std::nullopt;
        }

        const TomlTable& projectTable = projectVal->AsTable();
        const auto* nameVal = Find(projectTable, "name");
        if (!nameVal || !nameVal->IsString())
        {
            return std::nullopt;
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
                        return std::nullopt;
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

            if (const auto* archVal = Find(build, "arch"); archVal && archVal->IsString())
            {
                project.arch = Emux::ArchFromString(archVal->AsString());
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

            if (auto linker = LinkerKindFromString(GetString(build, "linker", "builtin")))
            {
                project.linker = *linker;
            }

            if (auto generator = GeneratorKindFromString(GetString(build, "generator", "asmjit")))
            {
                project.generator = *generator;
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
