#include "Emux/Compiler/CompilerDriver.hpp"

#include "Emux/Builder/IRBuilder.hpp"
#include "Emux/Compiler/Preprocessor/Preprocessor.hpp"
#include "Emux/Core/Abi.hpp"
#include "Emux/Core/Arch.hpp"
#include "Emux/Core/Config.hpp"
#include "Emux/Core/Logger.hpp"
#include "Emux/Core/ObjectFile.hpp"
#include "Emux/Core/Parallel.hpp"
#include "Emux/Core/Subsystem.hpp"
#include "Emux/Core/Version.hpp"
#include "Emux/Exir/ExirPrinter.hpp"
#include "Emux/Generator/IGenerator.hpp"
#include "Emux/Generator/NasmToolchain.hpp"
#include "Emux/Generator/NasmUtils.hpp"
#include "Emux/Generator/NumericRuntime.hpp"
#include "Emux/Generator/X64Generator.hpp"
#include "Emux/Generator/X86Generator.hpp"
#include "Emux/Utilities/Hash.hpp"

#include <Emux/CLI/FileReader.hpp>
#include <Emux/Compiler/CompilerContext.hpp>
#include <Emux/Compiler/Diagnostics.hpp>
#include <Emux/Compiler/Lexer/Lexer.hpp>
#include <Emux/Compiler/Parser/Parser.hpp>
#include <Emux/Compiler/Optimizer/AstOptimizer.hpp>
#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace Emux
{

namespace
{

// Estado de um modulo ao longo das fases do pipeline. Detalhe interno do
// driver: o consumidor so ve CompilerDriverOptions e o resultado booleano.
struct BuildModule
{
    fs::path Path;
    std::string Key;
    std::string Name;
    std::string Id;

    CompilerContext Context;
    SemanticContext Semantic;

    std::string SourceHash;
    std::string DependenciesHash;
    std::string CacheKey;

    std::string Ir;
    std::vector<std::uint8_t> Object;

    fs::path EmoPath;
    fs::path AsmPath;
    fs::path ObjPath;
    fs::path LogPath;

    bool FromCache = false;
};

fs::path ExecutableDirectory(const fs::path& executablePath)
{
#ifdef _WIN32
    if (executablePath.empty())
    {
        wchar_t buffer[MAX_PATH];
        DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
        if (length > 0)
        {
            return fs::path(buffer).parent_path();
        }
    }
#endif
    if (!executablePath.empty())
    {
        return fs::absolute(executablePath).parent_path();
    }
    return fs::current_path();
}

void AppendIncludePath(std::vector<fs::path>& includes, const fs::path& path)
{
    if (path.empty()) return;
    std::error_code ec;
    fs::path absolute = fs::absolute(path, ec).lexically_normal();
    if (ec) return;

    for (const fs::path& existing : includes)
    {
        if (existing == absolute) return;
    }
    includes.push_back(absolute);
}

std::string ArchName(Architecture arch)
{
    return arch == Architecture::X86_64 ? "x86_64" : "x86";
}

std::string Sanitize(std::string text)
{
    for (char& c : text)
    {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
        {
            c = '_';
        }
    }
    return text;
}

fs::path StripOutputExtension(fs::path path)
{
    if (path.extension() == ".exe")
    {
        path.replace_extension("");
    }
    return path;
}

bool WriteBinaryFile(const fs::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    if (!data.empty())
    {
        stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    return stream.good();
}

bool ReadBinaryFile(const fs::path& path, std::vector<std::uint8_t>& data)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) return false;
    const auto size = stream.tellg();
    if (size < 0) return false;
    data.resize(static_cast<std::size_t>(size));
    stream.seekg(0, std::ios::beg);
    if (size > 0)
    {
        stream.read(reinterpret_cast<char*>(data.data()), size);
    }
    return stream.good();
}

std::string ReadTextFile(const fs::path& path)
{
    std::ifstream stream(path);
    if (!stream) return {};
    std::stringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

void PrintToolLog(const fs::path& logPath)
{
    const std::string content = ReadTextFile(logPath);
    if (!content.empty())
    {
        Logger::Error("Tool output (" + logPath.string() + "):\n" + content);
    }
}

} // namespace

std::vector<fs::path> CompilerDriver::DefaultIncludeDirectories(
    const fs::path& sourceDir,
    const fs::path& executablePath
)
{
    std::vector<fs::path> includes;
    if (!sourceDir.empty())
    {
        AppendIncludePath(includes, sourceDir);
    }

    const fs::path exeDir = ExecutableDirectory(executablePath);
    if (!exeDir.empty())
    {
        AppendIncludePath(includes, exeDir / "std");
        AppendIncludePath(includes, exeDir / "stl");
    }

    fs::path current = exeDir;
    for (int depth = 0; depth < 5 && !current.empty() && current != current.parent_path(); ++depth)
    {
        AppendIncludePath(includes, current / "std");
        AppendIncludePath(includes, current / "stl");
        current = current.parent_path();
    }

    return includes;
}

bool CompilerDriver::ResolveProjectDependencies(
    Config::Project& project,
    std::unordered_set<std::string>& visited,
    std::string& outError
)
{
    for (const auto& dep : project.dependencies)
    {
        fs::path depConfig = dep.path;
        if (fs::is_directory(depConfig))
        {
            depConfig = depConfig / "project.json";
        }

        if (!fs::exists(depConfig))
        {
            outError = "Dependency '" + dep.name + "' not found at " + depConfig.string();
            return false;
        }

        std::string absPath = fs::absolute(depConfig).lexically_normal().string();
        if (visited.contains(absPath))
        {
            outError = "Circular dependency detected involving '" + dep.name + "' (" + absPath + ")";
            return false;
        }
        visited.insert(absPath);

        auto depLoaded = Config::Load(depConfig);
        if (!depLoaded)
        {
            outError = "Failed to load dependency project at " + depConfig.string();
            return false;
        }

        if (!ResolveProjectDependencies(*depLoaded, visited, outError))
        {
            return false;
        }

        AppendIncludePath(project.include, depConfig.parent_path());
        for (const auto& inc : depLoaded->include)
        {
            AppendIncludePath(project.include, inc);
        }
        for (const auto& src : depLoaded->sources)
        {
            if (std::find(project.sources.begin(), project.sources.end(), src) == project.sources.end())
            {
                project.sources.push_back(src);
            }
        }
    }

    for (const auto& sub : project.subprojects)
    {
        fs::path subConfig = sub;
        if (fs::is_directory(subConfig))
        {
            subConfig = subConfig / "project.json";
        }

        if (!fs::exists(subConfig))
        {
            outError = "Subproject not found at " + subConfig.string();
            return false;
        }

        std::string absPath = fs::absolute(subConfig).lexically_normal().string();
        if (visited.contains(absPath))
        {
            outError = "Circular subproject dependency detected: " + absPath;
            return false;
        }
        visited.insert(absPath);

        auto subLoaded = Config::Load(subConfig);
        if (!subLoaded)
        {
            outError = "Failed to load subproject at " + subConfig.string();
            return false;
        }

        if (!ResolveProjectDependencies(*subLoaded, visited, outError))
        {
            return false;
        }

        AppendIncludePath(project.include, subConfig.parent_path());
        for (const auto& inc : subLoaded->include)
        {
            AppendIncludePath(project.include, inc);
        }
        for (const auto& src : subLoaded->sources)
        {
            if (std::find(project.sources.begin(), project.sources.end(), src) == project.sources.end())
            {
                project.sources.push_back(src);
            }
        }
    }

    return true;
}

CompilerDriver::CompilerDriver(CompilerDriverOptions options)
    : m_Options(std::move(options))
{
}

bool CompilerDriver::PrepareProject(Config::Project& project, Diagnostics& diagnostics)
{
    if (m_Options.arch != Architecture::X86_64)
    {
        project.arch = m_Options.arch;
    }
    if (m_Options.optLevel != 0)
    {
        project.opt = m_Options.optLevel;
    }
    if (!m_Options.output.empty())
    {
        project.output = m_Options.output;
    }

    const fs::path projectDir = project.sources.empty()
        ? fs::current_path()
        : fs::absolute(project.sources.front()).parent_path();

    for (const fs::path& inc : DefaultIncludeDirectories(projectDir, m_Options.executablePath))
    {
        AppendIncludePath(project.include, inc);
    }
    for (const fs::path& inc : m_Options.includes)
    {
        AppendIncludePath(project.include, inc);
    }

    if (project.sources.empty())
    {
        diagnostics.Add(DiagnosticCode::E0408_InvalidProjectConfig, DiagnosticLevel::Fatal, SourceLocation{}, "No source files in project.");
        return false;
    }

    if (project.output.empty())
    {
        diagnostics.Add(DiagnosticCode::E0408_InvalidProjectConfig, DiagnosticLevel::Fatal, SourceLocation{}, "Output path is empty.");
        return false;
    }

    return true;
}

bool CompilerDriver::CompileProject(Config::Project& project, Diagnostics& diagnostics)
{
    if (m_Options.quiet) Logger::SetQuiet(true);

    if (!PrepareProject(project, diagnostics))
    {
        return false;
    }

    const fs::path base = StripOutputExtension(project.output);
    const fs::path exePath = base.string() + ".exe";

    std::error_code ec;
    if (!base.parent_path().empty())
    {
        fs::create_directories(base.parent_path(), ec);
        if (ec)
        {
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, "Could not create output directory - " + base.parent_path().string());
            return false;
        }
    }

    std::vector<fs::path> sourcePaths;
    std::unordered_set<std::string> modulePaths;

    for (const fs::path& source : project.sources)
    {
        fs::path absolute = source.is_absolute() ? source : fs::absolute(source);
        absolute = absolute.lexically_normal();

        const std::string key = absolute.string();
        if (!modulePaths.insert(key).second)
        {
            continue;
        }

        if (!fs::exists(absolute))
        {
            diagnostics.Add(DiagnosticCode::E0007_IncludeFileNotFound, DiagnosticLevel::Fatal, SourceLocation{}, "Source file not found - " + key);
            return false;
        }

        sourcePaths.push_back(absolute);
    }

    if (sourcePaths.empty())
    {
        diagnostics.Add(DiagnosticCode::E0408_InvalidProjectConfig, DiagnosticLevel::Fatal, SourceLocation{}, "No source files - add them to project.sources in the config.");
        return false;
    }

    const unsigned jobs =
        m_Options.jobs != 0 ? m_Options.jobs :
        project.jobs != 0 ? project.jobs :
        Parallel::DefaultJobs();

    if (!m_Options.quiet) Logger::Info("Using " + std::to_string(jobs) + " job(s).");

    std::vector<BuildModule> modules(sourcePaths.size());

    for (std::size_t i = 0; i < sourcePaths.size(); ++i)
    {
        BuildModule& module = modules[i];
        module.Path = sourcePaths[i];
        module.Key = module.Path.string();
        module.Name = module.Path.stem().string();
        module.Id = Sanitize(module.Name) + "-" + Hash::Hex(module.Key).substr(0, 8);

        module.Context.Project = project;
        module.Context.ModulePaths = modulePaths;
    }

    Parallel::For(modules.size(), jobs, [&](std::size_t i)
    {
        BuildModule& module = modules[i];

        try
        {
            SourceFile file = FileReader::Read(module.Path);
            module.SourceHash = Hash::Hex(file.GetContent());

            const std::string sourceKey = file.GetName();
            module.Context.Sources[sourceKey] = std::move(file);

            Lexer lexer(module.Context, module.Context.Sources[sourceKey]);
            lexer.Tokenize();

            if (!module.Context.Diagnostics.HasErrors())
            {
                Preprocessor preprocessor(module.Context);
                preprocessor.Process();
            }

            if (!module.Context.Diagnostics.HasErrors())
            {
                Parser parser(module.Context);
                parser.Parse();
            }
        }
        catch (const std::exception& e)
        {
            module.Context.Diagnostics.Add(
                DiagnosticLevel::Fatal,
                {},
                e.what()
            );
        }
    });

    for (BuildModule& module : modules)
    {
        diagnostics.Append(module.Context.Diagnostics);
    }

    if (diagnostics.HasErrors())
    {
        return false;
    }

    for (BuildModule& module : modules)
    {
        RegisterBuiltinTypes(module.Semantic, PointerBits(project.arch));

        // As secoes sao registadas pelo parser no contexto do modulo; a
        // semantica e a validacao do projeto (entrada 'main') precisam delas
        // no SemanticContext.
        for (const auto& [name, scope] : module.Context.Scopes)
        {
            module.Semantic.Scopes.emplace(name, scope);
        }
    }

    // Fase 1: Using / TypeAliases por modulo
    for (BuildModule& module : modules)
    {
        if (!module.Context.AST) continue;

        SemanticAnalyzer analyzer(*module.Context.AST, module.Semantic, diagnostics, PointerBits(project.arch));
        analyzer.RegisterTypeAliases();
    }

    // Fase 2: Enums por modulo
    for (BuildModule& module : modules)
    {
        if (!module.Context.AST) continue;

        SemanticAnalyzer analyzer(*module.Context.AST, module.Semantic, diagnostics, PointerBits(project.arch));
        analyzer.RegisterEnums();
    }

    // Fase 2.5: Structs por modulo
    for (BuildModule& module : modules)
    {
        if (!module.Context.AST) continue;

        SemanticAnalyzer analyzer(*module.Context.AST, module.Semantic, diagnostics, PointerBits(project.arch));
        analyzer.RegisterStructs();
    }

    SemanticContext projectInterface;
    for (BuildModule& module : modules)
    {
        for (const auto& [name, alias] : module.Semantic.TypeAliases)
        {
            auto [it, inserted] = projectInterface.TypeAliases.emplace(name, alias);
            if (!inserted && (it->second.Target != alias.Target || it->second.Unrestricted != alias.Unrestricted))
            {
                diagnostics.Add(DiagnosticLevel::Error, alias.Location,
                    "Definicao conflitante para o alias de tipo '" + name + "'.");
            }
        }
        for (const auto& [name, elem] : module.Semantic.EnumElements)
        {
            projectInterface.EnumElements.emplace(name, elem);
        }
        for (const auto& [name, resolved] : module.Semantic.ResolvedTypes)
        {
            const auto sit = module.Semantic.Structs.find(name);
            if (sit != module.Semantic.Structs.end() && !sit->second.IsExported)
            {
                continue;
            }
            projectInterface.ResolvedTypes.emplace(name, resolved);
        }
        for (const auto& [name, info] : module.Semantic.Structs)
        {
            if (!info.IsExported)
            {
                continue;
            }
            projectInterface.Structs.emplace(name, info);
        }
        for (const auto& [name, scope] : module.Semantic.Scopes)
        {
            projectInterface.Scopes.emplace(name, scope);
        }
    }

    for (BuildModule& module : modules)
    {
        for (const auto& [name, alias] : projectInterface.TypeAliases)
        {
            module.Semantic.TypeAliases.emplace(name, alias);
        }
        for (const auto& [name, elem] : projectInterface.EnumElements)
        {
            module.Semantic.EnumElements.emplace(name, elem);
        }
        for (const auto& [name, resolved] : projectInterface.ResolvedTypes)
        {
            module.Semantic.ResolvedTypes.emplace(name, resolved);
        }
        for (const auto& [name, info] : projectInterface.Structs)
        {
            module.Semantic.Structs.emplace(name, info);
        }
        for (const auto& [name, scope] : projectInterface.Scopes)
        {
            module.Semantic.Scopes.emplace(name, scope);
        }
    }

    // Fase 3: Declaracoes de variaveis e funcoes
    for (BuildModule& module : modules)
    {
        if (!module.Context.AST) continue;

        SemanticAnalyzer analyzer(*module.Context.AST, module.Semantic, diagnostics, PointerBits(project.arch));
        analyzer.RegisterDeclarations();
    }

    std::unordered_map<std::string, std::string> symbolOwner;
    for (BuildModule& module : modules)
    {
        for (const auto& [name, sig] : module.Semantic.Functions)
        {
            if (!sig.IsExported) continue;
            auto [it, inserted] = projectInterface.Functions.emplace(name, sig);
            if (!inserted)
            {
                diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, sig.Location,
                    "Funcao '" + name + "' ja definida/exportada pelo modulo '" + symbolOwner[name] + "'.");
            }
            else
            {
                symbolOwner[name] = module.Name;
            }
        }

        for (const auto& name : module.Semantic.ExportedVariables)
        {
            auto varIt = module.Semantic.Variables.find(name);
            if (varIt == module.Semantic.Variables.end()) continue;

            auto [it, inserted] = projectInterface.Variables.emplace(name, varIt->second);
            if (!inserted)
            {
                diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, {},
                    "Variavel '" + name + "' ja definida/exportada pelo modulo '" + symbolOwner[name] + "'.");
            }
            else
            {
                symbolOwner[name] = module.Name;
                if (module.Semantic.ConstVariables.contains(name))
                    projectInterface.ConstVariables.insert(name);
                if (module.Semantic.RestrictedBuffers.contains(name))
                    projectInterface.RestrictedBuffers.insert(name);
            }
        }

        for (const auto& [name, info] : module.Semantic.Imports)
        {
            auto [it, inserted] = projectInterface.Imports.emplace(name, info);
            if (!inserted && it->second.Symbol != info.Symbol)
            {
                diagnostics.Add(DiagnosticLevel::Error, {},
                    "Import '" + name + "' com simbolo nativo diferente ja definido pelo modulo '" + symbolOwner[name] + "'.");
            }
            else
            {
                symbolOwner[name] = module.Name;
            }
        }
    }

    for (BuildModule& module : modules)
    {
        for (const auto& [name, sig] : projectInterface.Functions)
        {
            if (!module.Semantic.Functions.contains(name))
            {
                module.Semantic.Functions.emplace(name, sig);
            }
        }
        for (const auto& [name, type] : projectInterface.Variables)
        {
            if (!module.Semantic.Variables.contains(name))
            {
                module.Semantic.Variables.emplace(name, type);
                if (projectInterface.ConstVariables.contains(name))
                    module.Semantic.ConstVariables.insert(name);
                if (projectInterface.RestrictedBuffers.contains(name))
                    module.Semantic.RestrictedBuffers.insert(name);
            }
        }
        for (const auto& [name, info] : projectInterface.Imports)
        {
            module.Semantic.Imports.emplace(name, info);
        }
    }

    if (diagnostics.HasErrors())
    {
        return false;
    }

    // Fase 4: Analise de corpos
    for (BuildModule& module : modules)
    {
        if (!module.Context.AST) continue;

        SemanticAnalyzer analyzer(*module.Context.AST, module.Semantic, diagnostics, PointerBits(project.arch));
        analyzer.AnalyzeBodies();
    }

    for (BuildModule& module : modules)
    {
        ValidateModuleCalls(module.Semantic, diagnostics);
    }
    ValidateProjectSemantic(projectInterface, diagnostics);

    if (diagnostics.HasErrors())
    {
        return false;
    }

    // Otimizacao
    for (BuildModule& module : modules)
    {
        if (!module.Context.AST) continue;

        AstOptimizer optimizer(*module.Context.AST, module.Semantic);
        optimizer.Run(project.opt);
    }

    std::set<std::string> libraryNames;
    for (const auto& [name, info] : projectInterface.Imports)
    {
        if (!info.Library.empty())
        {
            libraryNames.insert(info.Library);
        }
    }
    const std::vector<std::string> libraries(libraryNames.begin(), libraryNames.end());

    const std::string archName = ArchName(project.arch);

    Hash::Hasher compilerHasher;
    compilerHasher.AddDelimited(kEmuxVersion);
    compilerHasher.AddDelimited(std::to_string(kObjectFormatVersion));
    compilerHasher.AddDelimited(archName);
    compilerHasher.AddDelimited("opt:" + std::to_string(project.opt));

    for (const fs::path& include : project.include)
    {
        compilerHasher.AddDelimited(include.string());
    }

    const fs::path self = fs::absolute(m_Options.executablePath).lexically_normal();
    if (fs::exists(self))
    {
        const fs::file_time_type stamp = fs::last_write_time(self, ec);
        if (!ec)
        {
            compilerHasher.AddDelimited(std::to_string(stamp.time_since_epoch().count()));
        }
    }

    const std::string compilerKey = compilerHasher.Hex();

    std::vector<std::string> interfaceEntries;
    for (const auto& [name, signature] : projectInterface.Functions)
    {
        std::string entry = "F:" + name + "->" + signature.ReturnType.ToString() + "(";
        for (std::size_t i = 0; i < signature.ParameterTypes.size(); ++i)
        {
            entry += signature.ParameterTypes[i].ToString();
            const bool restricted =
                i < signature.ParameterRestricted.size() &&
                signature.ParameterRestricted[i];
            entry += restricted ? ":restrict," : ":unrestrict,";
        }
        entry += "):" + std::string(AbiName(signature.CallingConvention));
        interfaceEntries.push_back(std::move(entry));
    }

    for (const auto& [name, type] : projectInterface.Variables)
    {
        interfaceEntries.push_back("V:" + name + ":" + type.ToString());
    }

    for (const auto& [name, definition] : projectInterface.TypeAliases)
    {
        interfaceEntries.push_back(
            "T:" + name + ':' + definition.Target + ':' +
            (definition.Unrestricted ? "unrestrict" : "restrict")
        );
    }

    for (const auto& [name, info] : projectInterface.Imports)
    {
        interfaceEntries.push_back(
            "I:" + name + ':' + info.Symbol + ':' + info.Library + ':' +
            std::string(AbiName(info.CallingConvention)) + ':' +
            std::to_string(info.StackSize)
        );
    }

    std::sort(interfaceEntries.begin(), interfaceEntries.end());

    Hash::Hasher interfaceHasher;
    for (const std::string& entry : interfaceEntries)
    {
        interfaceHasher.AddDelimited(entry);
    }
    const std::string interfaceHash = interfaceHasher.Hex();

    fs::path cacheRoot = base;
    cacheRoot += ".emux";

    const fs::path objDir = cacheRoot / "obj" / archName;
    const fs::path asmDir = cacheRoot / "asm" / archName;
    const fs::path linkDir = cacheRoot / "link" / archName;

    for (const fs::path& directory : { objDir, asmDir, linkDir })
    {
        fs::create_directories(directory, ec);
        if (ec)
        {
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, "Could not create cache directory - " + directory.string());
            return false;
        }
    }

    for (BuildModule& module : modules)
    {
        std::vector<std::string> dependencies(
            module.Context.IncludedFiles.begin(),
            module.Context.IncludedFiles.end()
        );
        std::sort(dependencies.begin(), dependencies.end());

        Hash::Hasher dependenciesHasher;
        for (const std::string& dependency : dependencies)
        {
            const auto hash = Hash::FileHex(dependency);
            dependenciesHasher.AddDelimited(dependency);
            dependenciesHasher.AddDelimited(hash.value_or("missing"));
        }
        module.DependenciesHash = dependenciesHasher.Hex();

        Hash::Hasher keyHasher;
        keyHasher.AddDelimited(compilerKey);
        keyHasher.AddDelimited(module.SourceHash);
        keyHasher.AddDelimited(module.DependenciesHash);
        keyHasher.AddDelimited(interfaceHash);
        keyHasher.AddDelimited(module.Key);
        module.CacheKey = keyHasher.Hex();

        module.EmoPath = objDir / (module.Id + ".emo");
        module.AsmPath = asmDir / (module.Id + ".asm");
        module.ObjPath = linkDir / (module.Id + ".obj");
        module.LogPath = module.AsmPath;
        module.LogPath += ".log";
    }

    std::size_t reused = 0;

    for (BuildModule& module : modules)
    {
        if (m_Options.forceRebuild)
        {
            continue;
        }

        const auto object = ReadObject(module.EmoPath);
        if (object && object->Key == module.CacheKey && object->Arch == archName)
        {
            module.Object = object->Code;
            module.Ir = object->Ir;
            module.FromCache = true;
            ++reused;
            if (!m_Options.quiet) Logger::Info("Reused " + module.Name + " from cache.");
        }
    }

    std::vector<std::string> failures(modules.size());

    Parallel::For(modules.size(), jobs, [&](std::size_t i)
    {
        BuildModule& module = modules[i];
        if (module.FromCache)
        {
            return;
        }

        try
        {
            if (!module.Context.AST)
            {
                failures[i] = "Module '" + module.Name + "' has no AST.";
                return;
            }

            IRBuilder builder;
            auto exirModule = builder.BuildModule(
                *module.Context.AST,
                &module.Semantic.Variables,
                &module.Semantic.Imports,
                &module.Semantic.Functions,
                PointerBits(project.arch)
            );

            module.Ir = Exir::Printer::ToString(*exirModule);

            std::unique_ptr<IGenerator> generator =
                project.arch == Architecture::X86
                    ? std::unique_ptr<IGenerator>(std::make_unique<X86Generator>())
                    : std::unique_ptr<IGenerator>(std::make_unique<X64Generator>());

            generator->SetOptLevel(project.opt);

            if (generator->GenerateModule(*exirModule, module.AsmPath) != 0)
            {
                failures[i] = "Could not generate assembly for module '" + module.Name + "'.";
                return;
            }

            const int assembleResult = NasmToolchain::Assemble(
                module.AsmPath,
                module.ObjPath,
                project.arch,
                module.LogPath
            );

            if (assembleResult != 0)
            {
                failures[i] = "NASM failed for module '" + module.Name + "' (see " + module.LogPath.string() + ").";
                return;
            }

            if (!ReadBinaryFile(module.ObjPath, module.Object))
            {
                failures[i] = "Could not read object produced for module '" + module.Name + "'.";
                return;
            }

            ObjectInfo info;
            info.Module = module.Key;
            info.Arch = archName;
            info.Key = module.CacheKey;
            info.Ir = module.Ir;
            info.Code = module.Object;

            std::string error;
            if (!WriteObject(module.EmoPath, info, error))
            {
                failures[i] = error;
            }
        }
        catch (const std::exception& e)
        {
            failures[i] = "Module '" + module.Name + "': " + e.what();
        }
    });

    bool failed = false;
    for (std::size_t i = 0; i < modules.size(); ++i)
    {
        if (failures[i].empty()) continue;
        failed = true;
        diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Error, SourceLocation{}, failures[i]);
        if (!m_Options.quiet)
        {
            Logger::Error(failures[i]);
            PrintToolLog(modules[i].LogPath);
        }
    }

    if (failed)
    {
        return false;
    }

    const std::size_t compiled = modules.size() - reused;

    if (!m_Options.quiet)
    {
        if (compiled > 0) Logger::Info("Compiled " + std::to_string(compiled) + " module(s).");
        if (reused > 0) Logger::Info("Reused " + std::to_string(reused) + " module(s) from cache.");
    }

    std::string entryName;
    std::string entryKey;
    if (projectInterface.Functions.contains("main::Start"))
    {
        entryName = "main_Start";
        entryKey = "main::Start";
    }
    else if (projectInterface.Functions.contains("main::_Start"))
    {
        entryName = "main__Start";
        entryKey = "main::_Start";
    }

    if (entryName.empty())
    {
        diagnostics.Add(DiagnosticCode::E0402_EntryPointNotFound, DiagnosticLevel::Fatal, SourceLocation{}, "Entry point function 'Start' or '_Start' was not emitted.");
        return false;
    }

    const FunctionSignature& entrySignature = projectInterface.Functions.at(entryKey);

    if (!entrySignature.ReturnType.IsInteger())
    {
        diagnostics.Add(
            DiagnosticCode::E0200_TypeMismatch,
            DiagnosticLevel::Fatal,
            SourceLocation{},
            "Entry point '" + entryName + "' must return an integer type, but returns '" +
            entrySignature.ReturnType.ToString() + "'."
        );
        return false;
    }

    if (!entrySignature.ParameterTypes.empty())
    {
        diagnostics.Add(DiagnosticCode::E0208_ArgumentCountMismatch, DiagnosticLevel::Fatal, SourceLocation{}, "Entry point '" + entryName + "' must not declare parameters.");
        return false;
    }

    std::vector<std::uint32_t> entryParameterBytes;
    for (const Type& parameter : entrySignature.ParameterTypes)
    {
        entryParameterBytes.push_back(parameter.GetByteSize());
    }

    const std::string entry = NasmUtils::Mangled(
        entryName,
        static_cast<std::uint32_t>(AbiStackBytes(
            entrySignature.CallingConvention,
            entryParameterBytes,
            project.arch
        )),
        entrySignature.CallingConvention,
        project.arch
    );

    {
        fs::path exirPath = base;
        exirPath += ".exir";

        std::ofstream exir(exirPath, std::ios::trunc);
        if (exir)
        {
            for (const BuildModule& module : modules)
            {
                exir << "; module " << module.Key << '\n';
                exir << module.Ir;
                if (module.Ir.empty() || module.Ir.back() != '\n')
                {
                    exir << '\n';
                }
            }
        }
    }

    Hash::Hasher linkHasher;
    linkHasher.AddDelimited(compilerKey);
    linkHasher.AddDelimited(entry);
    linkHasher.AddDelimited(SubsystemName(project.subsystem));
    linkHasher.AddDelimited(exePath.string());
    for (const std::string& library : libraries)
    {
        linkHasher.AddDelimited(library);
    }
    for (const BuildModule& module : modules)
    {
        linkHasher.AddDelimited(module.CacheKey);
    }

    const bool numericRuntime = project.arch == Architecture::X86_64;
    if (numericRuntime)
    {
        linkHasher.AddDelimited("rt:" + NumericRuntimeKey());
    }

    const std::string linkKey = linkHasher.Hex();

    const fs::path stampPath = cacheRoot / "link.stamp";
    const std::string previousLinkKey = ReadTextFile(stampPath);

    const bool outputExists = fs::exists(exePath);
    const bool needLink =
        m_Options.forceRebuild ||
        compiled > 0 ||
        !outputExists ||
        previousLinkKey != linkKey;

    if (!needLink)
    {
        if (!m_Options.quiet) Logger::Info("Output is up to date.");
        return true;
    }

    const fs::path entryAsmPath = linkDir / "emux_entry.asm";
    const fs::path entryObjPath = linkDir / "emux_entry.obj";
    const fs::path linkLogPath = linkDir / "link.log";

    if (!NasmToolchain::WriteEntryStub(entryAsmPath, project.arch, entry))
    {
        diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, "Could not create entry stub - " + entryAsmPath.string());
        return false;
    }

    const int entryResult = NasmToolchain::Assemble(
        entryAsmPath,
        entryObjPath,
        project.arch,
        linkLogPath
    );

    if (entryResult != 0)
    {
        diagnostics.Add(DiagnosticCode::E0404_AssemblyFailed, DiagnosticLevel::Fatal, SourceLocation{}, "NASM failed for the entry stub.");
        PrintToolLog(linkLogPath);
        return false;
    }

    std::vector<fs::path> objects;
    objects.reserve(modules.size() + 2);
    objects.push_back(entryObjPath);

    if (numericRuntime)
    {
        const fs::path runtimeDir = m_Options.runtimeCacheDir.empty()
            ? (cacheRoot / "runtime")
            : m_Options.runtimeCacheDir;
        const fs::path runtimeLogPath = linkDir / "runtime.log";
        fs::path runtimeObject;

        if (!PrepareNumericRuntime(runtimeDir, runtimeObject, runtimeLogPath))
        {
            diagnostics.Add(DiagnosticCode::E0405_LinkFailed, DiagnosticLevel::Fatal, SourceLocation{}, "Could not compile the numeric runtime with gcc.");
            PrintToolLog(runtimeLogPath);
            return false;
        }

        objects.push_back(runtimeObject);
    }

    for (BuildModule& module : modules)
    {
        if (module.FromCache && !WriteBinaryFile(module.ObjPath, module.Object))
        {
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, "Could not materialize object for module '" + module.Name + "'.");
            return false;
        }

        objects.push_back(module.ObjPath);
    }

    if (!m_Options.quiet) Logger::Info("Linking " + exePath.string() + ".");

    fs::remove(stampPath, ec);
    ec.clear();

    const int linkResult = NasmToolchain::Link(
        objects,
        exePath,
        project.arch,
        project.subsystem,
        libraries,
        linkLogPath
    );

    if (linkResult != 0)
    {
        diagnostics.Add(DiagnosticCode::E0405_LinkFailed, DiagnosticLevel::Fatal, SourceLocation{}, "Linker (gcc) failed with exit code " + std::to_string(linkResult) + ".");
        PrintToolLog(linkLogPath);
        return false;
    }

    {
        std::ofstream stamp(stampPath, std::ios::trunc);
        if (stamp)
        {
            stamp << linkKey;
        }
    }

    return true;
}

bool CompilerDriver::CompileFile(
    const fs::path& sourceFile,
    const fs::path& outputFile,
    Diagnostics& diagnostics
)
{
    fs::path absSource = fs::absolute(sourceFile).lexically_normal();

    // Atribuicoes explicitas em vez de inicializacao agregada: o
    // Config::Project pode ganhar campos novos sem quebrar -Werror.
    Config::Project project;
    project.name = absSource.filename().string();
    project.type = "executable";
    project.arch = m_Options.arch;
    project.subsystem = m_Options.subsystem;
    project.semicolons = m_Options.semicolons;
    project.opt = m_Options.optLevel;
    project.output = outputFile.empty() ? absSource.stem() : outputFile;
    project.include = DefaultIncludeDirectories(absSource.parent_path(), m_Options.executablePath);
    project.sources = { absSource };

    return CompileProject(project, diagnostics);
}

} // namespace Emux
