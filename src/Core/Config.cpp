#include "Emux/Core/Arch.hpp"
#include <Emux/Core/Config.hpp>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <fstream>
#include <optional>

namespace fs = std::filesystem;

namespace Emux::Config
{
    std::optional<Project> Load(const fs::path& path)
    {
        std::ifstream file(path);

        if (!file.is_open())
            return std::nullopt;

        try
        {
            const auto json = nlohmann::json::parse(file);

            Project project;
            project.name = json.at("project").at("name").get<std::string>();
            project.type = json.at("project").value("type", std::string("executable"));

            // A STL e um caminho de include implicito (junto ao emux.exe);
            // este campo serve apenas para diretorios extra do projeto.
            project.include = json.at("project").value(
                "include",
                std::vector<fs::path>{}
            );

            for (auto& p : project.include)
            {
                p = (fs::absolute(path).parent_path() / p).lexically_normal();
            }

            project.sources = json.at("project").value(
                "sources",
                std::vector<fs::path>{}
            );
            
            for (auto& p : project.sources)
            {
                p = (fs::absolute(path).parent_path() / p).lexically_normal();
            }

            // Dependencias do projeto (projetos de que este depende)
            if (json.at("project").contains("dependencies"))
            {
                const auto& depsJson = json.at("project").at("dependencies");
                if (depsJson.is_array())
                {
                    for (const auto& item : depsJson)
                    {
                        if (item.is_string())
                        {
                            fs::path depPath = item.get<std::string>();
                            depPath = (fs::absolute(path).parent_path() / depPath).lexically_normal();
                            project.dependencies.push_back({
                                .name = depPath.stem().string(),
                                .path = depPath
                            });
                        }
                        else if (item.is_object())
                        {
                            std::string depName = item.value("name", std::string{});
                            fs::path depPath = item.at("path").get<std::string>();
                            depPath = (fs::absolute(path).parent_path() / depPath).lexically_normal();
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
            }

            // Subprojetos contidos
            if (json.at("project").contains("subprojects"))
            {
                const auto& subsJson = json.at("project").at("subprojects");
                if (subsJson.is_array())
                {
                    for (const auto& item : subsJson)
                    {
                        if (item.is_string())
                        {
                            fs::path subPath = item.get<std::string>();
                            subPath = (fs::absolute(path).parent_path() / subPath).lexically_normal();
                            project.subprojects.push_back(subPath);
                        }
                    }
                }
            }

            if (json.contains("build"))
            {
                const auto& build = json.at("build");

                if (build.contains("output"))
                {
                    project.output = build.at("output").get<fs::path>();
                    if (project.output.is_relative())
                    {
                        project.output = (fs::absolute(path).parent_path() / project.output).lexically_normal();
                    }
                }

                if (build.contains("arch"))
                {
                    std::string archStr = build.at("arch").get<std::string>();
                    project.arch = Emux::ArchFromString(archStr);
                }

                project.jobs = build.value("jobs", 0u);

                auto subsystem = SubsystemFromString(
                    build.value("subsystem", std::string("console"))
                );
                if (subsystem)
                {
                    project.subsystem = *subsystem;
                }

                auto semicolons = SemicolonModeFromString(
                    build.value("semicolons", std::string("optional"))
                );
                if (semicolons)
                {
                    project.semicolons = *semicolons;
                }

                auto linker = LinkerKindFromString(
                    build.value("linker", std::string("gcc"))
                );
                if (linker)
                {
                    project.linker = *linker;
                }

                auto generator = GeneratorKindFromString(
                    build.value("generator", std::string("nasm"))
                );
                if (generator)
                {
                    project.generator = *generator;
                }

                // build.optimize aceita numero (0/1/2) ou string ("O2").
                if (build.contains("optimize"))
                {
                    unsigned level = 0;
                    if (build.at("optimize").is_number())
                    {
                        level = build.at("optimize").get<unsigned>();
                    }
                    else if (build.at("optimize").is_string())
                    {
                        std::string text = build.at("optimize").get<std::string>();
                        if (text == "0" || text == "O0" || text == "o0") level = 0;
                        else if (text == "1" || text == "O1" || text == "o1") level = 1;
                        else if (text == "2" || text == "O2" || text == "o2") level = 2;
                    }
                    project.opt = level;
                }
            }

            return project;
        }
        catch (const nlohmann::json::exception&)
        {
            return std::nullopt;
        }
    }
}
