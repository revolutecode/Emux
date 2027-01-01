#include "Emux/Compiler/CompilerDriver.hpp"

#include "Emux/Lowering/Lowering.hpp"
#include "Emux/Compiler/Preprocessor/Preprocessor.hpp"
#include "Emux/Core/Abi.hpp"
#include "Emux/Core/Arch.hpp"
#include "Emux/Core/Config.hpp"
#include "Emux/Core/Logger.hpp"
#include "Emux/Core/ObjectFile.hpp"
#include "Emux/Core/ObjectFormat.hpp"
#include "Emux/Core/Parallel.hpp"
#include "Emux/Core/Subsystem.hpp"
#include "Emux/Core/SymbolMangling.hpp"
#include "Emux/Core/Version.hpp"
#include "Emux/Exir/ExirOptimizer.hpp"
#include "Emux/Exir/ExirPrinter.hpp"
#include "Emux/Exir/NonNativeLowering.hpp"
#include "Emux/Generator/AsmJitX64Generator.hpp"
#include "Emux/Generator/AsmJitX86Generator.hpp"
#include "Emux/Generator/CoffWriter.hpp"
#include "Emux/Generator/ElfWriter.hpp"
#include "Emux/Generator/IGenerator.hpp"
#include "Emux/Generator/TccCompiler.hpp"
#include "Emux/Compiler/Semantic/CTranslator.hpp"
#include "Emux/Compiler/Semantic/ITranslator.hpp"
#include "Emux/Linker/ElfToCoff.hpp"
#include "Emux/Linker/Linker.hpp"
#include "Emux/Utilities/Hash.hpp"

#include <Emux/CLI/FileReader.hpp>
#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/Semantic/ModuleAnalyzer.hpp>
#include <Emux/Compiler/FrontendContext.hpp>
#include <Emux/Compiler/Diagnostics.hpp>
#include <Emux/Compiler/Lexer/Lexer.hpp>
#include <Emux/Compiler/Parser/Parser.hpp>
#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Compiler/Semantic/SemanticSupport.hpp>
#include <Emux/Compiler/Semantic/TypeAnalyzer.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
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

// Um tipo ocupa uma regiao quando nao cabe num registo (o mesmo criterio do
// lowering e dos geradores).
bool IsWideType(const Exir::Type& type)
{
    return type.IsValid() && std::max<std::uint32_t>(type.GetByteSize(), 1) > 8;
}

// O codegen copia regioes com __emux_wcopy sem passar pela IR. Se o modulo nao
// tem nenhum valor maior que um registo, a rotina e inalcancavel e nao precisa
// de ser injetada (nem mantida viva pelo otimizador).
bool UsesWideStorage(const Exir::Ir& ir)
{
    for (const auto& func : ir.Functions)
    {
        if (!func) continue;

        for (const auto& param : func->Parameters)
            if (IsWideType(param.Ty)) return true;
        for (const auto& slot : func->Locals)
            if (IsWideType(slot.Ty)) return true;

        auto scanInst = [](const Exir::Instruction& inst)
        {
            if (IsWideType(inst.ResultTy)) return true;
            for (const Exir::Value& operand : inst.Operands)
                if (IsWideType(operand.Ty)) return true;
            if (inst.Extra)
                for (const Exir::Value& arg : inst.Extra->Arguments)
                    if (IsWideType(arg.Ty)) return true;
            return false;
        };

        for (const auto& block : func->Blocks)
        {
            if (!block) continue;
            for (const Exir::Instruction& inst : block->Instructions)
                if (scanInst(inst)) return true;
            if (scanInst(block->Terminator)) return true;
        }
    }
    return false;
}

fs::path ExecutableDirectory(const fs::path& executablePath)
{
#ifdef _WIN32
    if (executablePath.empty())
    {
        wchar_t buffer[MAX_PATH];
        const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
        if (length > 0 && length < MAX_PATH)
        {
            return fs::path(std::wstring(buffer, length)).parent_path();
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
    fs::path normalized = fs::absolute(path, ec);
    normalized = ec ? path.lexically_normal() : normalized.lexically_normal();

    if (std::find(includes.begin(), includes.end(), normalized) == includes.end())
    {
        includes.push_back(std::move(normalized));
    }
}

std::string ArchName(Architecture arch)
{
    return arch == Architecture::X86 ? "x86" : "x86_64";
}

std::string Sanitize(std::string text)
{
    for (char& c : text)
    {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_')
        {
            c = '_';
        }
    }
    return text.empty() ? "module" : text;
}

fs::path StripOutputExtension(fs::path path)
{
    const std::string ext = path.extension().string();
    if (ext == ".exe" || ext == ".obj" || ext == ".asm" || ext == ".exir" || ext == ".out")
    {
        path.replace_extension();
    }
    return path;
}

bool WriteBinaryFile(const fs::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    if (!data.empty())
    {
        file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    return static_cast<bool>(file);
}

bool ReadBinaryFile(const fs::path& path, std::vector<std::uint8_t>& data)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return static_cast<bool>(file) || file.eof();
}

std::string ReadTextFile(const fs::path& path)
{
    std::ifstream file(path);
    if (!file) return {};
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

void PrintToolLog(const fs::path& logPath)
{
    const std::string content = ReadTextFile(logPath);
    if (!content.empty())
    {
        Logger::Error("Tool output (" + logPath.string() + "):\n" + content);
    }
}

// Normaliza o tipo de projeto para um dos quatro tipos canonicos:
// 'executable', 'static', 'dynamic' ou 'interface'. Os nomes antigos
// 'static-library', 'static_library' e 'library' continuam a ser aceites como
// alias de 'static'. Devolve vazio quando o tipo e valido; caso contrario
// devolve a mensagem de diagnostico. `asDependency` distingue a compilacao
// direta (onde 'interface' e recusado) do uso como dependencia injetada.
std::string NormalizeProjectType(std::string& type, bool asDependency)
{
    std::transform(type.begin(), type.end(), type.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (type == "static-library" || type == "static_library" || type == "library")
    {
        type = "static";
    }

    if (type != "executable" && type != "static" && type != "dynamic" && type != "interface")
    {
        return "Invalid project type '" + type +
            "'. Expected 'executable', 'static', 'dynamic' or 'interface'.";
    }

    if (type == "dynamic")
    {
        return "Project type 'dynamic' is not supported yet.";
    }

    if (!asDependency && type == "interface")
    {
        return "Project type 'interface' can only be injected as a dependency of an executable or static project.";
    }

    return {};
}

bool MergeDependentProject(
    Config::Project& target,
    const fs::path& rawPath,
    const std::string& label,
    std::unordered_set<std::string>& visited,
    std::string& outError
)
{
    fs::path configPath = fs::is_directory(rawPath) ? (rawPath / "project.toml") : rawPath;
    if (!fs::exists(configPath))
    {
        outError = label + " not found at " + configPath.string();
        return false;
    }

    const std::string absPath = fs::absolute(configPath).lexically_normal().string();
    if (!visited.insert(absPath).second)
    {
        outError = "Circular dependency detected involving " + label + " (" + absPath + ")";
        return false;
    }

    auto loaded = Config::Load(configPath);
    if (!loaded)
    {
        outError = "Failed to load " + label + " at " + configPath.string();
        return false;
    }

    // O tipo do projeto dependente e validado antes de fundir as fontes:
    // 'interface' e 'static' entram por injecao de modulos; 'dynamic' ainda
    // nao e suportado.
    std::string dependencyType = loaded->type;
    std::string typeError = NormalizeProjectType(dependencyType, true);
    if (!typeError.empty())
    {
        outError = label + ": " + typeError;
        return false;
    }

    if (!CompilerDriver::ResolveProjectDependencies(*loaded, visited, outError))
    {
        return false;
    }

    AppendIncludePath(target.include, configPath.parent_path());
    for (const auto& inc : loaded->include)
    {
        AppendIncludePath(target.include, inc);
    }
    for (const auto& src : loaded->sources)
    {
        if (std::find(target.sources.begin(), target.sources.end(), src) == target.sources.end())
        {
            target.sources.push_back(src);
        }
    }
    return true;
}

void RunSingleModuleFrontend(Module& module)
{
    try
    {
        SourceFile file = FileReader::Read(module.Path);
        module.SourceHash = Hash::Hex(file.GetContent());

        const std::string sourceKey = file.GetName();
        module.Frontend.Sources[sourceKey] = std::move(file);

        Lexer lexer(module.Frontend, module.Frontend.Sources[sourceKey]);
        lexer.Tokenize();

        if (!module.Frontend.Diagnostics.HasErrors())
        {
            Preprocessor preprocessor(module.Frontend);
            preprocessor.Process();
        }
        if (!module.Frontend.Diagnostics.HasErrors())
        {
            Parser parser(module.Frontend);
            parser.Parse();
        }
    }
    catch (const std::exception& e)
    {
        module.Frontend.Diagnostics.Add(DiagnosticLevel::Fatal, SourceLocation{}, e.what());
    }
}

// Agrupa as seccoes [Nome] de todos os ficheiros no modulo logico Nome.
// Reabrir [Nome] em ficheiros diferentes acumula declaracoes no mesmo modulo;
// cada modulo logico produz um unico objeto. Tambem valida o grafo de imports
// (modulos inexistentes e ciclos) antes da analise semantica.
bool AggregateModules(
    const Config::Project& project,
    std::vector<Module>& sources,
    std::vector<Module>& modules,
    Diagnostics& diagnostics
)
{
    struct Group
    {
        std::string Name;
        std::unique_ptr<Program> Ast = std::make_unique<Program>();
        std::unordered_map<std::string, Scope> Scopes;
        std::unordered_set<std::string> IncludedFiles;
        std::vector<std::string> SourceHashes;
        std::vector<fs::path> Paths;
        std::unordered_set<std::string> SeenPaths;
    };

    std::map<std::string, Group> groups;
    std::unordered_set<std::string> modulePaths;

    for (Module& source : sources)
    {
        if (!source.Frontend.AST) continue;
        modulePaths = source.Frontend.ModulePaths;

        for (auto& child : source.Frontend.AST->Children)
        {
            if (!child || child->GetType() != NodeType::Section) continue;

            SectionNode& section = static_cast<SectionNode&>(*child);
            const std::string name = section.Name.Text;

            Group& group = groups[name];
            group.Name = name;
            group.Ast->Children.push_back(std::move(child));

            // Uma secção reaberta no mesmo ficheiro não duplica a contribuição
            // do ficheiro para o módulo.
            if (group.SeenPaths.insert(source.Path.string()).second)
            {
                group.Paths.push_back(source.Path);
                group.SourceHashes.push_back(source.SourceHash);
                group.IncludedFiles.insert(
                    source.Frontend.IncludedFiles.begin(),
                    source.Frontend.IncludedFiles.end());
            }

            // Reabrir [Nome] noutro ficheiro acumula também os atributos da
            // secção, tal como reabrir no mesmo ficheiro.
            if (auto scope = source.Frontend.Scopes.find(name);
                scope != source.Frontend.Scopes.end())
            {
                auto [it, inserted] = group.Scopes.emplace(name, scope->second);
                if (!inserted)
                {
                    AttrListBuilder merged;
                    merged.Merge(it->second.Attrs);
                    merged.Merge(scope->second.Attrs);
                    it->second.Attrs = merged.Build();
                }
            }
        }
    }

    if (groups.empty())
    {
        diagnostics.Add(
            DiagnosticCode::E0408_InvalidProjectConfig,
            DiagnosticLevel::Fatal,
            SourceLocation{},
            "No module sections were found in the project sources."
        );
        return false;
    }

    // Um modulo logico por nome exato de seccao.
    modules.reserve(groups.size());
    for (auto& [name, group] : groups)
    {
        // A ordem de 'sources' nao pode mudar a identidade nem a chave de
        // cache do modulo logico.
        std::sort(group.Paths.begin(), group.Paths.end());
        std::sort(group.SourceHashes.begin(), group.SourceHashes.end());

        Module module;
        module.Name = name;
        module.Path = group.Paths.empty() ? fs::path{} : group.Paths.front();
        module.Key = "module:" + name;

        Hash::Hasher idHasher;
        idHasher.AddDelimited(name);
        for (const fs::path& path : group.Paths)
        {
            idHasher.AddDelimited(path.string());
        }
        module.Id = Sanitize(name) + "-" + idHasher.Hex().substr(0, 8);

        module.Frontend.Project = project;
        module.Frontend.ModulePaths = modulePaths;
        module.Frontend.AST = std::move(group.Ast);
        module.Frontend.Scopes = std::move(group.Scopes);
        module.Frontend.IncludedFiles = std::move(group.IncludedFiles);

        Hash::Hasher sourceHasher;
        for (const std::string& hash : group.SourceHashes)
        {
            sourceHasher.AddDelimited(hash);
        }
        module.SourceHash = sourceHasher.Hex();

        modules.push_back(std::move(module));
    }

    return true;
}

std::string ComputeCompilerKey(const Config::Project& project, const fs::path& executablePath)
{
    Hash::Hasher hasher;
    hasher.AddDelimited(kEmuxVersion);
    hasher.AddDelimited(std::to_string(kObjectFormatVersion));
    hasher.AddDelimited(ArchName(project.arch));
    hasher.AddDelimited(std::string("linker:") + LinkerKindName(project.linker));
    hasher.AddDelimited(std::string("target:") + TargetFormatName(project.target));
    hasher.AddDelimited(std::string("generator:") + GeneratorKindName(project.generator));
    hasher.AddDelimited("opt:" + std::to_string(project.opt));
    for (const fs::path& include : project.include)
    {
        hasher.AddDelimited(include.string());
    }

    std::error_code ec;
    const fs::path self = executablePath.empty()
        ? fs::path{}
        : fs::absolute(executablePath, ec).lexically_normal();
    if (!self.empty() && fs::exists(self, ec))
    {
        const fs::file_time_type stamp = fs::last_write_time(self, ec);
        if (!ec) hasher.AddDelimited(std::to_string(stamp.time_since_epoch().count()));
    }
    return hasher.Hex();
}

void ComputeModuleInterfaces(std::vector<Module>& modules, const SemanticContext& projectInterface)
{
    auto appendFunctionSig = [](std::vector<std::string>& out, const std::string& tag, const std::string& name, const FunctionSignature& sig)
    {
        std::string entry = tag + name + "->" + sig.ReturnType.ToString() + "(";
        for (std::size_t i = 0; i < sig.ParameterTypes.size(); ++i)
        {
            entry += sig.ParameterTypes[i].ToString();
            const bool restricted = i < sig.ParameterRestricted.size() && sig.ParameterRestricted[i];
            entry += restricted ? ":restrict," : ":unrestrict,";
        }
        entry += "):" + std::string(AbiName(sig.CallingConvention));
        out.push_back(std::move(entry));
    };

    auto appendStruct = [](std::vector<std::string>& out, const std::string& tag, const std::string& name, const StructInfo& st)
    {
        std::string entry = tag + name + ":" + std::to_string(st.SizeBytes) + ":" +
            std::to_string(st.Align) + ":" + (st.Packed ? "P" : "N") + ":" +
            (st.Unrestricted ? "U" : "R") + ":" + st.BaseName + "{";
        for (const StructField& f : st.Fields)
        {
            entry += f.Name + "@" + std::to_string(f.OffsetBytes) + ":" + f.Ty.ToString() + ",";
        }
        entry += "}";
        out.push_back(std::move(entry));
    };

    for (Module& mod : modules)
    {
        const std::string prefix = mod.Name + "::";
        auto belongs = [&prefix](const std::string& key)
        {
            return key.rfind(prefix, 0) == 0;
        };

        std::vector<std::string> pubEntries;
        for (const auto& [name, sig] : projectInterface.Functions)
        {
            if (belongs(name)) appendFunctionSig(pubEntries, "F:", name, sig);
        }
        for (const auto& [name, type] : projectInterface.Variables)
        {
            if (!belongs(name)) continue;
            std::string flags;
            if (projectInterface.ConstVariables.contains(name)) flags += "C";
            if (projectInterface.RestrictedBuffers.contains(name)) flags += "R";
            pubEntries.push_back("V:" + name + ":" + type.ToString() + ":" + flags);
        }
        for (const auto& [name, def] : projectInterface.TypeAliases)
        {
            if (belongs(name))
                pubEntries.push_back("T:" + name + ':' + def.Target + ':' + (def.Unrestricted ? "unrestrict" : "restrict"));
        }
        for (const auto& [name, info] : projectInterface.Imports)
        {
            if (belongs(name))
                pubEntries.push_back("I:" + name + ':' + info.Symbol + ':' + info.Library + ':' +
                    std::string(AbiName(info.CallingConvention)) + ':' + std::to_string(info.StackSize));
        }
        for (const auto& [name, st] : projectInterface.Structs)
        {
            if (belongs(name)) appendStruct(pubEntries, "S:", name, st);
        }
        for (const auto& [name, elem] : projectInterface.EnumElements)
        {
            if (elem.Owner == mod.Name || belongs(elem.Owner) || belongs(name))
            {
                pubEntries.push_back("E:" + name + ":" + elem.Type.ToString() + ":" +
                    (elem.Value ? elem.Value->ToString() : std::string("str")));
            }
        }
        for (const std::string& friendName : mod.Semantic.FriendDeclarations)
        {
            pubEntries.push_back("FR:" + friendName);
        }

        std::sort(pubEntries.begin(), pubEntries.end());
        Hash::Hasher pubHasher;
        for (const std::string& entry : pubEntries) pubHasher.AddDelimited(entry);
        mod.InterfaceHash = pubHasher.Hex();

        std::vector<std::string> friendEntries = std::move(pubEntries);
        for (const auto& [name, sig] : projectInterface.PrivateFunctions)
        {
            if (belongs(name)) appendFunctionSig(friendEntries, "PF:", name, sig);
        }
        for (const auto& [name, type] : projectInterface.PrivateVariables)
        {
            if (belongs(name)) friendEntries.push_back("PV:" + name + ":" + type.ToString());
        }
        for (const auto& [name, st] : projectInterface.PrivateStructs)
        {
            if (belongs(name)) appendStruct(friendEntries, "PS:", name, st);
        }
        for (const auto& [name, ty] : projectInterface.PrivateResolvedTypes)
        {
            if (belongs(name)) friendEntries.push_back("PT:" + name + ":" + ty.ToString());
        }

        std::sort(friendEntries.begin(), friendEntries.end());
        Hash::Hasher friendHasher;
        for (const std::string& entry : friendEntries) friendHasher.AddDelimited(entry);
        mod.FriendInterfaceHash = friendHasher.Hex();
    }
}

void PopulateModuleCacheMetadata(
    Module& module,
    const BuildLayout& layout,
    const std::unordered_map<std::string, const Module*>& modulesByName
)
{
    std::vector<std::string> deps(module.Frontend.IncludedFiles.begin(), module.Frontend.IncludedFiles.end());
    std::sort(deps.begin(), deps.end());

    Hash::Hasher depsHasher;
    for (const std::string& dep : deps)
    {
        depsHasher.AddDelimited(dep);
        depsHasher.AddDelimited(Hash::FileHex(dep).value_or("missing"));
    }
    module.DependenciesHash = depsHasher.Hex();

    std::vector<std::string> imported(module.Semantic.ImportedModules.begin(), module.Semantic.ImportedModules.end());
    std::sort(imported.begin(), imported.end());

    std::vector<std::string> friends(module.Semantic.FriendModules.begin(), module.Semantic.FriendModules.end());
    std::sort(friends.begin(), friends.end());

    Hash::Hasher keyHasher;
    keyHasher.AddDelimited(layout.CompilerKey);
    keyHasher.AddDelimited(module.SourceHash);
    keyHasher.AddDelimited(module.DependenciesHash);
    keyHasher.AddDelimited(module.InterfaceHash);
    for (const std::string& depName : imported)
    {
        keyHasher.AddDelimited("imp:" + depName);
        if (const auto it = modulesByName.find(depName); it != modulesByName.end())
            keyHasher.AddDelimited(it->second->InterfaceHash);
    }
    for (const std::string& ownerName : friends)
    {
        keyHasher.AddDelimited("fr:" + ownerName);
        if (const auto it = modulesByName.find(ownerName); it != modulesByName.end())
            keyHasher.AddDelimited(it->second->FriendInterfaceHash);
    }
    keyHasher.AddDelimited(module.Key);
    module.CacheKey = keyHasher.Hex();

    module.EmoPath = layout.ObjDir / (module.Id + ".emo");
    module.ObjPath = layout.LinkDir / (module.Id + ".obj");
    module.LogPath = module.ObjPath;
    module.LogPath += ".log";
}

std::string CodegenSingleModule(Module& module, const Config::Project& project, const std::string& archName)
{
    const ObjectFormat objectFormat =
        project.target == TargetFormat::Elf ? ObjectFormat::Elf : ObjectFormat::Coff;

    std::unique_ptr<IGenerator> generator = project.arch == Architecture::X86
        ? std::unique_ptr<IGenerator>(std::make_unique<AsmJitX86Generator>())
        : std::unique_ptr<IGenerator>(std::make_unique<AsmJitX64Generator>());
    generator->SetOptLevel(project.opt);
    generator->SetObjectFormat(objectFormat);

    module.LogPath = module.ObjPath;
    module.LogPath += ".log";

    if (generator->GenerateModule(module.Ir, module.ObjPath) != 0)
        return "Could not generate object for module '" + module.Name + "' (see " + module.LogPath.string() + ").";

    if (!ReadBinaryFile(module.ObjPath, module.Object))
        return "Could not read object produced for module '" + module.Name + "'.";

    ObjectInfo info{ module.Key, archName, module.CacheKey, module.IrText, module.Object };
    std::string error;
    if (!WriteObject(module.EmoPath, info, error)) return error;
    return {};
}

static std::string MangleEntrySymbol(std::string_view name, Abi cc, Architecture arch, ObjectFormat fmt)
{
    // Entrada nao tem parametros: x86 decora conforme a convencao (cdecl
    // `_name`, stdcall `_name@0`, fastcall `@name@0`); x86_64 usa nome cru.
    // Em ELF (qualquer arquitetura) os nomes ficam crus.
    return MangleSymbolName(name, cc, arch, fmt, 0);
}

std::optional<std::string> ResolveEntrySymbol(
    const SemanticContext& projectInterface,
    Architecture arch,
    ObjectFormat fmt,
    Diagnostics& diagnostics
)
{
    std::string entryName;
    std::string entryKey;
    const std::string& entryModule = projectInterface.EntryModule;
    if (!entryModule.empty() && projectInterface.Functions.contains(entryModule + "::Start"))
    {
        entryName = entryModule + "_Start";
        entryKey = entryModule + "::Start";
    }
    else if (!entryModule.empty() && projectInterface.Functions.contains(entryModule + "::_Start"))
    {
        entryName = entryModule + "__Start";
        entryKey = entryModule + "::_Start";
    }
    else
    {
        diagnostics.Add(DiagnosticCode::E0405_LinkFailed, DiagnosticLevel::Fatal, SourceLocation{},
            "Entry point function 'Start' or '_Start' was not emitted.");
        return std::nullopt;
    }

    const FunctionSignature& sig = projectInterface.Functions.at(entryKey);
    if (!sig.ReturnType.IsInteger() || !sig.ParameterTypes.empty())
    {
        diagnostics.Add(DiagnosticCode::E0405_LinkFailed, DiagnosticLevel::Fatal, sig.Location,
            "Entry point '" + entryName + "' must return an integer type and declare no parameters.");
        return std::nullopt;
    }

    return MangleEntrySymbol(entryName, sig.CallingConvention, arch, fmt);
}

void WriteDebugExirSidecar(
    const fs::path& base,
    const std::vector<Module>& modules,
    const std::string& suffix = ".exir"
)
{
    fs::path exirPath = base;
    exirPath += suffix;
    std::ofstream exir(exirPath, std::ios::trunc);
    if (!exir) return;

    for (const Module& module : modules)
    {
        exir << "; module " << module.Key << '\n' << module.IrText;
        if (module.IrText.empty() || module.IrText.back() != '\n') exir << '\n';
    }
}

void DumpAstNode(std::ostream& out, const Node& node, int indent)
{
    for (int i = 0; i < indent; ++i) out << "  ";
    out << "Node(" << static_cast<int>(node.GetType()) << ")";
    if (!node.GetName().Text.empty()) out << " '" << node.GetName().Text << "'";
    if (node.EvaluatedType.IsValid()) out << " : " << node.EvaluatedType.ToString();
    if (node.GetLocation().Line > 0) out << " @L" << node.GetLocation().Line;
    out << '\n';
    for (const NodePtr& child : node.Children)
    {
        if (child) DumpAstNode(out, *child, indent + 1);
    }
}

void DumpAstSidecar(const fs::path& base, const std::vector<Module>& modules)
{
    fs::path astPath = base;
    astPath += ".ast";
    std::ofstream out(astPath, std::ios::trunc);
    if (!out) return;

    for (const Module& module : modules)
    {
        out << "; ast " << module.Key << '\n';
        if (module.Frontend.AST) DumpAstNode(out, *module.Frontend.AST, 0);
    }
}

std::vector<std::string> CollectLinkLibraries(const SemanticContext& projectInterface)
{
    std::set<std::string> names;
    for (const auto& [name, info] : projectInterface.Imports)
    {
        if (!info.Library.empty()) names.insert(info.Library);
    }
    return { names.begin(), names.end() };
}

std::string ComputeLinkKey(
    const BuildLayout& layout,
    const Config::Project& project,
    const std::string& entry,
    const std::vector<std::string>& libraries,
    const std::vector<Module>& modules
)
{
    Hash::Hasher hasher;
    hasher.AddDelimited(layout.CompilerKey);
    hasher.AddDelimited(entry);
    hasher.AddDelimited(SubsystemName(project.subsystem));
    hasher.AddDelimited(layout.ExePath.string());
    for (const std::string& lib : libraries) hasher.AddDelimited(lib);
    for (const Module& mod : modules)
    {
        hasher.AddDelimited(mod.CacheKey);
        for (const std::string& cCode : mod.CCode) hasher.AddDelimited("c:" + cCode);
    }
    return hasher.Hex();
}

bool CollectLinkObjects(
    std::vector<Module>& modules,
    const Config::Project& project,
    const BuildLayout& layout,
    const fs::path& /*runtimeCacheDir*/,
    const std::string& entry,
    std::vector<fs::path>& objects,
    Diagnostics& diagnostics
)
{
    const fs::path entryObj = layout.LinkDir / "emux_entry.obj";
    const fs::path linkLog = layout.LinkDir / "link.log";

    // Projetos estáticos não têm stub de entrada nem runtime embutido: o
    // arquivo deve conter apenas os objetos dos módulos. O consumidor fornece
    // a entrada e liga o runtime, evitando símbolos __emux_* duplicados.
    const bool isStatic = project.type == "static";

    if (!isStatic)
    {
        if (project.arch == Architecture::X86_64)
        {
            if (project.target == TargetFormat::Elf)
            {
                ElfWriter writer;
                ElfSection text;
                text.Name = ".text";
                text.Data = {
                    0xE8, 0x00, 0x00, 0x00, 0x00,       // call <entry>
                    0x89, 0xC7,                         // mov edi, eax
                    0xB8, 0x3C, 0x00, 0x00, 0x00,       // mov eax, 60 (SYS_exit)
                    0x0F, 0x05                          // syscall
                };
                text.Relocations.push_back(ElfRelocation{ 1, entry, ElfRelocationType::PcRelative32 });
                writer.AddSection(std::move(text));
                writer.AddSymbol(ElfSymbol{ "emux_entry", 1, 0, true, true });
                writer.AddUndefinedSymbol(entry);

                std::string err;
                if (!writer.Write(entryObj, err))
                {
                    diagnostics.Add(DiagnosticCode::E0404_AssemblyFailed, DiagnosticLevel::Fatal, SourceLocation{}, "Could not write builtin ELF entry stub: " + err);
                    return false;
                }
            }
            else
            {
                CoffWriter writer;
                CoffSection text;
                text.Name = ".text";
                text.Characteristics = 0x60500020u;
                text.Data = {
                    0x48, 0x83, 0xEC, 0x28,             // sub rsp, 40
                    0xE8, 0x00, 0x00, 0x00, 0x00,       // call <entry>
                    0x89, 0xC1,                         // mov ecx, eax
                    0xE8, 0x00, 0x00, 0x00, 0x00        // call ExitProcess
                };
                text.Relocations.push_back(CoffRelocation{ 5, entry, CoffRelocationType::Relative32 });
                text.Relocations.push_back(CoffRelocation{ 12, "ExitProcess", CoffRelocationType::Relative32 });
                writer.AddSection(std::move(text));
                writer.AddSymbol(CoffSymbol{ "emux_entry", 1, 0, 0x20, 2 });
                writer.AddUndefinedSymbol(entry);
                writer.AddUndefinedSymbol("ExitProcess");

                std::string err;
                if (!writer.Write(entryObj, err))
                {
                    diagnostics.Add(DiagnosticCode::E0404_AssemblyFailed, DiagnosticLevel::Fatal, SourceLocation{}, "Could not write builtin entry stub: " + err);
                    return false;
                }
            }
        }
        else
        {
            // x86 (32-bit) entry stub: ELF32 (linux-elf) or COFF (windows-pe).
            if (project.target == TargetFormat::Elf)
            {
                // Stub ELF32 ET_REL i386:
                //   emux_entry:
                //     call <entry>        ; E8 rel32 (reloc R_386_PC32 -> entry)
                //     mov ebx, eax        ; 89 C3
                //     mov eax, 1          ; B8 01 00 00 00 (SYS_exit)
                //     int 0x80            ; CD 80
                std::vector<std::uint8_t> code = {
                    0xE8, 0xFC, 0xFF, 0xFF, 0xFF,  // call <entry> (addend -4 em SHT_REL)
                    0x89, 0xC3,                     // mov ebx, eax
                    0xB8, 0x01, 0x00, 0x00, 0x00,   // mov eax, 1
                    0xCD, 0x80                      // int 0x80
                };

                const std::uint32_t textSize = static_cast<std::uint32_t>(code.size());

                // String tables (com construtor por comprimento: "\0..." em
                // std::string a partir de const char* pararia no primeiro NUL).
                const std::string shstr("\0.shstrtab\0.text\0.symtab\0.strtab\0.rel.text\0", 43);
                const std::string strtabStr = std::string("\0emux_entry\0", 12) + entry + '\0';

                // File layout.
                const std::size_t ehdrSize = 52;
                const std::size_t shdrSize = 40;
                const std::size_t symSize = 16;
                const std::size_t relSize = 8;
                const std::uint16_t eShnum = 6; // NULL + .text + .symtab + .strtab + .shstrtab + .rel.text
                const std::size_t shdrsEnd = ehdrSize + static_cast<std::size_t>(eShnum) * shdrSize;
                std::size_t cur = (shdrsEnd + 3) & ~3;

                const std::uint32_t textOff = static_cast<std::uint32_t>(cur);
                cur += textSize;
                cur = (cur + 15) & ~15; // align .text to 16

                const std::uint32_t relTextOff = static_cast<std::uint32_t>(cur);
                cur += relSize;
                cur = (cur + 3) & ~3;

                const std::uint32_t shstrOff = static_cast<std::uint32_t>(cur);
                cur += shstr.size();
                cur = (cur + 3) & ~3;

                const std::uint32_t symtabOff = static_cast<std::uint32_t>(cur);
                cur += 3u * symSize;
                cur = (cur + 3) & ~3;

                const std::uint32_t strtabOff = static_cast<std::uint32_t>(cur);
                cur += strtabStr.size();

                std::vector<std::uint8_t> image(static_cast<std::size_t>(cur), 0);

                // Ehdr ELF32.
                image[0] = 0x7F; image[1] = 'E'; image[2] = 'L'; image[3] = 'F';
                image[4] = 1; image[5] = 1; image[6] = 1; // ELFCLASS32, ELFDATA2LSB, EV_CURRENT
                auto w16 = [&](std::size_t off, std::uint16_t v)
                {
                    image[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
                    image[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
                };
                auto w32 = [&](std::size_t off, std::uint32_t v)
                {
                    image[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
                    image[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
                    image[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
                    image[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
                };
                w16(16u, 1u);   // ET_REL
                w16(18u, 3u);   // EM_386
                w32(20u, 1u);   // e_version
                w32(24u, 0u);   // e_entry
                w32(28u, 0u);   // e_phoff
                w32(32u, 52u);  // e_shoff (shdr table logo apos o Ehdr)
                w32(36u, 0u);   // e_flags
                w16(40u, 52u);  // e_ehsize
                w16(42u, 0u);   // e_phentsize
                w16(44u, 0u);   // e_phnum
                w16(46u, 40u);  // e_shentsize
                w16(48u, eShnum); // e_shnum
                w16(50u, 4u);   // e_shstrndx (.shstrtab = index 4)

                auto writeShdr = [&](std::size_t idx, std::uint32_t name, std::uint32_t type,
                                     std::uint32_t flags, std::uint32_t offset, std::uint32_t size,
                                     std::uint32_t link, std::uint32_t info,
                                     std::uint32_t align, std::uint32_t entsize)
                {
                    std::size_t base = ehdrSize + idx * shdrSize;
                    w32(base + 0, name);
                    w32(base + 4, type);
                    w32(base + 8, flags);
                    w32(base + 12, 0u); // sh_addr
                    w32(base + 16, offset);
                    w32(base + 20, size);
                    w32(base + 24, link);
                    w32(base + 28, info);
                    w32(base + 32, align);
                    w32(base + 36, entsize);
                };

                // Section-header string offsets:
                //   1: ".shstrtab", 11: ".text", 17: ".symtab", 25: ".strtab", 33: ".rel.text"
                // Symbol-string offsets:
                //   1: "emux_entry", 12: "entry"
                // index 0: SHN_NULL (already zero)
                // index 1: .text
                writeShdr(1, 11u, 1u, 0x6u, textOff, textSize, 0, 0, 16u, 0u);
                // index 2: .symtab (null + emux_entry + entry), sh_link = .strtab (3)
                writeShdr(2, 17u, 2u, 0u, symtabOff, 48u, 3u, 1u, 4u, 16u);
                // index 3: .strtab
                writeShdr(3, 25u, 3u, 0u, strtabOff, static_cast<std::uint32_t>(strtabStr.size()), 0, 0, 1u, 0u);
                // index 4: .shstrtab
                writeShdr(4, 1u, 3u, 0u, shstrOff, static_cast<std::uint32_t>(shstr.size()), 0, 0, 1u, 0u);
                // index 5: .rel.text
                writeShdr(5, 33u, 9u, 0u, relTextOff, 8u, 2u, 1u, 4u, 8u);

                // .text content
                std::memcpy(image.data() + textOff, code.data(), code.size());

                // .rel.text: one R_386_PC32 relocation for 'call <entry>' no
                // offset 1 dentro da secao .text (r_offset e relativo a secao).
                w32(relTextOff + 0, 1u);                                     // r_offset (section-relative)
                w32(relTextOff + 4, (2u << 8) | 2u);                          // r_info = (sym=2 << 8) | type=R_386_PC32(2)

                // shstrtab
                std::memcpy(image.data() + shstrOff, shstr.data(), shstr.size());

                // strtab
                std::memcpy(image.data() + strtabOff, strtabStr.data(), strtabStr.size());

                // Symbol table (ELF32: st_name 0, st_value 4, st_size 8,
                // st_info 12, st_other 13, st_shndx 14):
                // symbol 0 = null (already zero)
                // symbol 1: emux_entry (GLOBAL FUNC, .text, value 0)
                w32(symtabOff + 16 + 0, 1u);                                    // st_name -> "emux_entry"
                w32(symtabOff + 16 + 4, 0u);                                    // st_value
                w32(symtabOff + 16 + 8, 0u);                                    // st_size
                image[symtabOff + 16 + 12] = static_cast<std::uint8_t>((1 << 4) | 2); // st_info GLOBAL:FUNC
                image[symtabOff + 16 + 13] = 0;                                 // st_other
                w16(symtabOff + 16 + 14, 1u);                                   // st_shndx = .text (index 1)
                // symbol 2: <entry> (GLOBAL NOTYPE, SHN_UNDEF)
                w32(symtabOff + 32 + 0, 12u);                                   // st_name -> entry
                w32(symtabOff + 32 + 4, 0u);                                    // st_value
                w32(symtabOff + 32 + 8, 0u);                                    // st_size
                image[symtabOff + 32 + 12] = static_cast<std::uint8_t>((1 << 4) | 0); // st_info GLOBAL:NOTYPE
                image[symtabOff + 32 + 13] = 0;
                w16(symtabOff + 32 + 14, 0u);                                   // st_shndx = SHN_UNDEF

                std::string err;
                std::ofstream out(entryObj, std::ios::binary | std::ios::trunc);
                if (!out)
                {
                    err = "could not open '" + entryObj.string() + "'.";
                }
                else
                {
                    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
                    if (!out) err = "could not write '" + entryObj.string() + "'.";
                }
                if (!err.empty())
                {
                    diagnostics.Add(DiagnosticCode::E0404_AssemblyFailed, DiagnosticLevel::Fatal, SourceLocation{}, "Could not write builtin ELF32 entry stub: " + err);
                    return false;
                }
            }
            else
            {
                // x86 (32-bit) COFF entry stub:
                //   _emux_entry:
                //     call <entry>
                //     push eax
                //     call _ExitProcess@4   ; stdcall, 1 argument
                CoffWriter writer;
                writer.SetMachine(CoffMachine::I386);
                CoffSection text;
                text.Name = ".text";
                text.Characteristics = 0x60500020u;
                text.Data = {
                    0xE8, 0x00, 0x00, 0x00, 0x00,       // call <entry>
                    0x50,                               // push eax
                    0xE8, 0x00, 0x00, 0x00, 0x00        // call _ExitProcess@4
                };
                text.Relocations.push_back(CoffRelocation{ 1, entry, CoffRelocationType::I386Relative32 });
                text.Relocations.push_back(CoffRelocation{ 7, "_ExitProcess@4", CoffRelocationType::I386Relative32 });
                writer.AddSection(std::move(text));
                writer.AddSymbol(CoffSymbol{ "_emux_entry", 1, 0, 0x20, 2 });
                writer.AddUndefinedSymbol(entry);
                writer.AddUndefinedSymbol("_ExitProcess@4");

                std::string err;
                if (!writer.Write(entryObj, err))
                {
                    diagnostics.Add(DiagnosticCode::E0404_AssemblyFailed, DiagnosticLevel::Fatal, SourceLocation{}, "Could not write builtin entry stub: " + err);
                    return false;
                }
            }
        }
        objects.push_back(entryObj);

        // Runtime numerico agora e injetado como IR Emux (runtime.emx) antes do
        // otimizador. Nao ha necessidade de compilar/linkar emux_rt.c.

    } // !isStatic

    for (const Module& module : modules)
    {
        if (module.FromCache && !WriteBinaryFile(module.ObjPath, module.Object))
        {
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, "Could not materialize object for module '" + module.Name + "'.");
            return false;
        }
        objects.push_back(module.ObjPath);
    }
    return true;
}

} // namespace

std::vector<fs::path> CompilerDriver::DefaultIncludeDirectories(
    const fs::path& sourceDir,
    const fs::path& executablePath
)
{
    std::vector<fs::path> includes;
    AppendIncludePath(includes, sourceDir);
    const fs::path exeDir = ExecutableDirectory(executablePath);
    AppendIncludePath(includes, exeDir);
    AppendIncludePath(includes, exeDir / "std");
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
        if (!MergeDependentProject(project, dep.path, "Dependency '" + dep.name + "'", visited, outError))
            return false;
    }
    for (const auto& sub : project.subprojects)
    {
        if (!MergeDependentProject(project, sub, "Subproject", visited, outError))
            return false;
    }
    return true;
}

CompilerDriver::CompilerDriver(CompilerDriverOptions options)
    : m_Options(std::move(options))
{
}

unsigned CompilerDriver::ResolveJobCount(const Config::Project& project) const
{
    if (m_Options.jobs != 0) return m_Options.jobs;
    if (project.jobs != 0) return project.jobs;
    return Parallel::DefaultJobs();
}

bool CompilerDriver::PrepareProject(Config::Project& project, Diagnostics& diagnostics)
{
    if (m_Options.arch) project.arch = *m_Options.arch;
    if (m_Options.optLevel) project.opt = *m_Options.optLevel;
    if (m_Options.generator) project.generator = *m_Options.generator;
    if (m_Options.target) project.target = *m_Options.target;
    if (!m_Options.output.empty()) project.output = m_Options.output;

    const fs::path projectDir = project.sources.empty()
        ? fs::current_path()
        : fs::absolute(project.sources.front()).parent_path();

    for (const fs::path& inc : DefaultIncludeDirectories(projectDir, m_Options.executablePath))
        AppendIncludePath(project.include, inc);
    for (const fs::path& inc : m_Options.includes)
        AppendIncludePath(project.include, inc);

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

    std::string type = project.type;
    const std::string typeError = NormalizeProjectType(type, false);
    if (!typeError.empty())
    {
        diagnostics.Add(DiagnosticCode::E0408_InvalidProjectConfig, DiagnosticLevel::Fatal, SourceLocation{}, typeError);
        return false;
    }
    project.type = type;

    return true;
}

bool CompilerDriver::SetupModules(
    const Config::Project& project,
    std::vector<Module>& modules,
    std::vector<fs::path>& cSources,
    Diagnostics& diagnostics
)
{
    std::vector<fs::path> sourcePaths;
    std::unordered_set<std::string> modulePaths;

    for (const fs::path& source : project.sources)
    {
        fs::path absolute = (source.is_absolute() ? source : fs::absolute(source)).lexically_normal();
        const std::string key = absolute.string();
        if (!modulePaths.insert(key).second) continue;

        if (!fs::exists(absolute))
        {
            diagnostics.Add(DiagnosticCode::E0007_IncludeFileNotFound, DiagnosticLevel::Fatal, SourceLocation{}, "Source file not found - " + key);
            return false;
        }

        // Arquivos .c em 'sources' sao compilados pelo libtcc e ligados ao
        // executavel; nao passam pelo frontend Emux.
        const std::string ext = absolute.extension().string();
        if (ext == ".c" || ext == ".C")
        {
            cSources.push_back(std::move(absolute));
            continue;
        }

        sourcePaths.push_back(std::move(absolute));
    }

    if (sourcePaths.empty())
    {
        diagnostics.Add(
            DiagnosticCode::E0408_InvalidProjectConfig,
            DiagnosticLevel::Fatal,
            SourceLocation{},
            "No Emux source files in project."
        );
        return false;
    }

    modules.resize(sourcePaths.size());
    for (std::size_t i = 0; i < sourcePaths.size(); ++i)
    {
        modules[i].Path = sourcePaths[i];
        modules[i].Key = sourcePaths[i].string();
        modules[i].Name = sourcePaths[i].stem().string();
        modules[i].Id = Sanitize(modules[i].Name) + "-" + Hash::Hex(modules[i].Key).substr(0, 8);
        modules[i].Frontend.Project = project;
        modules[i].Frontend.ModulePaths = modulePaths;
    }
    return !modules.empty();
}

bool CompilerDriver::RunFrontend(std::vector<Module>& modules, unsigned jobs, Diagnostics& diagnostics)
{
    Parallel::For(modules.size(), jobs, [&](std::size_t i)
    {
        RunSingleModuleFrontend(modules[i]);
    });

    for (Module& module : modules)
    {
        diagnostics.Append(module.Frontend.Diagnostics);
    }
    return !diagnostics.HasErrors();
}

bool CompilerDriver::RunSemantic(
    std::vector<Module>& modules,
    const Config::Project& project,
    Diagnostics& diagnostics,
    SemanticContext& projectInterface
)
{
    return ModuleAnalyzer::AnalyzeProject(
        modules,
        projectInterface,
        diagnostics,
        PointerBits(project.arch),
        project.type != "static"
    );
}

namespace
{

// Converte uma string de tipo Emux (ex.: "i32", "u64", "f32", "u8*", "u8**")
// para um objeto Type. Devolve u64 se o tipo nao for reconhecido.
Type StringToEmuxType(std::string_view typeStr)
{
    std::string t{std::string(typeStr)};
    std::size_t first = t.find_first_not_of(" \t");
    std::size_t last = t.find_last_not_of(" \t");
    if (first == std::string::npos) return Type::MakeUnsigned(64);
    t = t.substr(first, last - first + 1);

    int ptrDepth = 0;
    while (!t.empty() && t.back() == '*')
    {
        ++ptrDepth;
        t.pop_back();
        first = t.find_first_not_of(" \t");
        last = t.find_last_not_of(" \t");
        if (first != std::string::npos)
            t = t.substr(first, last - first + 1);
        else
            t.clear();
    }

    Type base;
    if (t == "void") base = Type::MakeVoid();
    else if (t == "i8") base = Type::MakeSigned(8);
    else if (t == "u8") base = Type::MakeUnsigned(8);
    else if (t == "i16") base = Type::MakeSigned(16);
    else if (t == "u16") base = Type::MakeUnsigned(16);
    else if (t == "i32") base = Type::MakeSigned(32);
    else if (t == "u32") base = Type::MakeUnsigned(32);
    else if (t == "i64") base = Type::MakeSigned(64);
    else if (t == "u64") base = Type::MakeUnsigned(64);
    else if (t == "f32") base = Type::MakeFloat(32);
    else if (t == "f64") base = Type::MakeFloat(64);
    else base = Type::MakeUnsigned(64);

    for (int i = 0; i < ptrDepth; ++i)
    {
        base = Type::MakePointer(base, 64);
    }
    return base;
}

std::uint32_t CNaturalFieldAlign(const Type& ty, const SemanticContext& sem)
{
    if (const StructInfo* st = FindStruct(sem, ty))
    {
        return st->Align > 0 ? st->Align : 1u;
    }
    const std::uint32_t bits = ty.IsArray() && ty.SubType ? ty.SubType->Bits : ty.Bits;
    if (bits <= 8) return 1;
    if (bits <= 16) return 2;
    if (bits <= 32) return 4;
    return 8;
}

std::uint32_t CRoundUpTo(std::uint32_t value, std::uint32_t align)
{
    if (align <= 1) return value;
    return ((value + align - 1) / align) * align;
}

std::string StripCTypeQualifiers(std::string_view raw)
{
    std::istringstream iss{std::string(raw)};
    std::string word;
    std::string out;
    while (iss >> word)
    {
        if (word == "const" || word == "volatile" || word == "restrict" ||
            word == "__restrict" || word == "__restrict__" ||
            word == "struct" || word == "union" || word == "enum")
        {
            continue;
        }
        if (!out.empty()) out.push_back(' ');
        out += word;
    }
    return out;
}

// Aplica a cadeia de operadores de cimport (rmpx/rmsx/regex/addpx/addsx) ao
// nome exposto do simbolo C. O nome interno no objeto/linker permanece o
// nome original do C. 'operators' guarda pares (nome, valor).
bool ApplyCImportOperators(
    std::string& symbolName,
    const std::vector<std::string>& operators,
    const SourceLocation& location,
    Diagnostics& diagnostics
)
{
    for (std::size_t i = 0; i + 1 < operators.size(); i += 2)
    {
        const std::string& op = operators[i];
        const std::string& value = operators[i + 1];

        if (op == "rmpx")
        {
            if (!value.empty() && symbolName.starts_with(value))
            {
                symbolName.erase(0, value.size());
            }
        }
        else if (op == "rmsx")
        {
            if (!value.empty() && symbolName.ends_with(value))
            {
                symbolName.erase(symbolName.size() - value.size());
            }
        }
        else if (op == "addpx")
        {
            symbolName = value + symbolName;
        }
        else if (op == "addsx")
        {
            symbolName = symbolName + value;
        }
        else if (op == "regex")
        {
            // Formato esperado: s<delim>padrao<delim>substituicao<delim>
            if (value.size() < 4 || value[0] != 's')
            {
                diagnostics.Add(
                    DiagnosticCode::E0400_CodegenError,
                    DiagnosticLevel::Error,
                    location,
                    "cimport: operador regex espera 's/padrao/substituicao/'."
                );
                return false;
            }
            const char delim = value[1];
            const std::size_t patternEnd = value.find(delim, 2);
            const std::size_t replEnd = patternEnd == std::string::npos
                ? std::string::npos
                : value.find(delim, patternEnd + 1);
            if (patternEnd == std::string::npos || replEnd == std::string::npos)
            {
                diagnostics.Add(
                    DiagnosticCode::E0400_CodegenError,
                    DiagnosticLevel::Error,
                    location,
                    "cimport: operador regex mal formado ('" + value + "')."
                );
                return false;
            }
            const std::string pattern = value.substr(2, patternEnd - 2);
            const std::string replacement = value.substr(patternEnd + 1, replEnd - patternEnd - 1);
            try
            {
                symbolName = std::regex_replace(symbolName, std::regex(pattern), replacement);
            }
            catch (const std::regex_error&)
            {
                diagnostics.Add(
                    DiagnosticCode::E0400_CodegenError,
                    DiagnosticLevel::Error,
                    location,
                    "cimport: expressao regular invalida em regex '" + value + "'."
                );
                return false;
            }
        }
    }
    return true;
}

} // namespace

// Interpreta headers C declarados via cimport nos modulos frontend e
// registra os simbolos extraidos na tabela de simbolos unificada.
// Recebe tanto os modulos agregados (modules) quanto os sources originais
// (sourceModules) para acessar as diretivas cImport que podem ter sido
// perdidas na agregacao.
bool CompilerDriver::ProcessCImports(
    std::vector<Module>& modules,
    const std::vector<Module>& sourceModules,
    const std::vector<fs::path>& cSources,
    TargetFormat target,
    Diagnostics& diagnostics
)
{
    // Usa o tradutor C via interface ITranslator para interpretar headers C.
    std::unique_ptr<ITranslator> translator = std::make_unique<CTranslator>();
    if (!translator->IsAvailable())
    {
        diagnostics.Add(
            DiagnosticCode::E0400_CodegenError,
            DiagnosticLevel::Error,
            SourceLocation{},
            "cimport: tradutor C nao disponível"
        );
        return false;
    }

    // Coleta todas as diretivas cImport de todos os sourceModules.
    // Cada diretiva sera processada em cada modulo agregado.
    std::vector<FrontendContext::CImportDirective> allCImports;
    for (const auto& source : sourceModules)
    {
        for (const auto& cimport : source.Frontend.CImports)
        {
            allCImports.push_back(cimport);
        }
    }

    // Cada unidade C (header/.c de cimport) e compilada uma unica vez no
    // objeto final, mesmo que o modulo apareca em varios sourceModules.
    // Arquivos .c ja presentes em 'sources' ja entram como unidades de
    // compilacao diretas e nao sao adicionados de novo via cimport.
    std::unordered_set<std::string> queuedCUnits;
    for (const fs::path& cSource : cSources)
    {
        std::error_code canonEc;
        const fs::path canonical = fs::weakly_canonical(cSource, canonEc);
        queuedCUnits.insert(canonEc ? cSource.lexically_normal().string() : canonical.string());
    }

    // Cache de headers pre-processados e traduzidos por caminho canonico,
    // evitando re-processar headers pesados (ex.: windows.h) quando ha
    // multiplas diretivas cimport para o mesmo arquivo.
    std::unordered_map<std::string, TranslationResult> translationCache;
    std::unordered_set<std::string> emittedCImportWarnings;

    for (Module& module : modules)
    {
        if (module.FromCache || !module.Frontend.AST) continue;

        for (const auto& cimport : allCImports)
        {
            // Resolve o caminho do header: tenta ao lado do arquivo fonte
            // do sourceModule que originou a diretiva, depois nos caminhos
            // de include do projeto.
            std::filesystem::path resolvedPath;
            std::error_code ec;

            // Tenta caminho relativo ao diretorio de cada sourceModule
            for (const auto& source : sourceModules)
            {
                if (!source.Path.empty())
                {
                    auto candidate = source.Path.parent_path() / cimport.HeaderPath;
                    if (std::filesystem::exists(candidate, ec) && !ec)
                    {
                        resolvedPath = candidate;
                        break;
                    }
                }
            }

            // Tenta caminhos de include do projeto
            if (resolvedPath.empty())
            {
                for (const auto& incPath : module.Frontend.Project.include)
                {
                    auto candidate = incPath / cimport.HeaderPath;
                    if (std::filesystem::exists(candidate, ec) && !ec)
                    {
                        resolvedPath = candidate;
                        break;
                    }
                }
            }

            if (resolvedPath.empty())
            {
                diagnostics.Add(
                    DiagnosticCode::E0400_CodegenError,
                    DiagnosticLevel::Error,
                    SourceLocation{},
                    "cimport: nao foi possível encontrar o header '" + cimport.HeaderPath.string() + "'"
                );
                return false;
            }

            // Lê o conteúdo do arquivo C para ser compilado pelo libtcc no link,
            // apenas uma vez por unidade C (sem duplicar entre modulos).
            std::error_code canonEc;
            const fs::path canonicalPath = fs::weakly_canonical(resolvedPath, canonEc);
            const std::string unitKey = canonEc ? resolvedPath.lexically_normal().string() : canonicalPath.string();
            if (queuedCUnits.insert(unitKey).second)
            {
                std::ifstream cFile(resolvedPath, std::ios::in | std::ios::binary);
                if (cFile)
                {
                    std::stringstream cBuffer;
                    cBuffer << cFile.rdbuf();
                    module.CCode.push_back(
                        "#line 1 \"" + resolvedPath.generic_string() + "\"\n" + cBuffer.str()
                    );
                }
            }

            // Pre-processa e traduz o header C apenas uma vez por caminho
            // canonico; diretivas cimport subsequentes reaproveitam o resultado
            // (aplicando seus proprios operadores rmpx/rmsx/addpx/addsx/regex).
            const TranslationResult* interpretation = nullptr;
            if (auto cachedIt = translationCache.find(unitKey);
                cachedIt != translationCache.end())
            {
                interpretation = &cachedIt->second;
            }
            else
            {
                std::string err;
                std::optional<TranslationResult> parsed;
                std::vector<fs::path> ppIncludeDirs = module.Frontend.Project.include;
                if (!resolvedPath.parent_path().empty())
                {
                    ppIncludeDirs.push_back(resolvedPath.parent_path());
                }
                const fs::path tccRuntimeDir =
                    ExecutableDirectory(m_Options.executablePath) / "libs" / "tcc";
                std::string preprocessed;
                std::string ppErr;
                if (PreprocessCFile(resolvedPath, ppIncludeDirs, tccRuntimeDir, target, preprocessed, &ppErr))
                {
                    parsed = translator->TranslateString(
                        preprocessed, resolvedPath.filename().string(), &err);
                }
                else
                {
                    parsed = translator->Translate(resolvedPath, &err);
                }
                if (!parsed)
                {
                    diagnostics.Add(
                        DiagnosticCode::E0400_CodegenError,
                        DiagnosticLevel::Error,
                        SourceLocation{},
                        "cimport: erro ao interpretar '" + cimport.HeaderPath.string() + "': " + err
                    );
                    return false;
                }
                interpretation = &translationCache.emplace(unitKey, std::move(*parsed)).first->second;
            }

            // 1. Coleta typedefs simples do header/arquivo C para resolver
            // aliases como 'typedef struct foo foo;'.
            std::unordered_map<std::string, std::string> cTypedefs;
            for (const auto& td : interpretation->Typedefs)
            {
                if (!td.Alias.empty() && !td.TargetType.empty())
                {
                    cTypedefs[td.Alias] = td.TargetType;
                }
            }

            // Mapa local de enums C (em C, enums tem largura de i32 por padrao).
            std::unordered_set<std::string> cEnumNames;
            for (const auto& en : interpretation->Enums)
            {
                if (!en.Name.empty())
                {
                    cEnumNames.insert(en.Name);
                }
            }

            // Mapa local de nome C (ex.: "Rect4") -> chave canonica Emux da struct.
            std::unordered_map<std::string, std::string> cStructKeys;
            for (const auto& str : interpretation->Structs)
            {
                if (str.Name.empty()) continue;
                std::string exposedName = str.Name;
                if (!ApplyCImportOperators(exposedName, cimport.Operators, str.Location, diagnostics))
                {
                    return false;
                }
                const std::string qualifiedName = cimport.ModuleName + "::" + exposedName;
                cStructKeys[str.Name] = qualifiedName;
            }

            auto resolveCType = [&](std::string_view rawType) -> std::optional<Type>
            {
                std::string cur = StripCTypeQualifiers(rawType);
                // Tenta mapear aliases conhecidos antes de expandir typedefs
                // (ex.: LARGE_INTEGER -> _LARGE_INTEGER em windows.h).
                {
                    std::string probe = cur;
                    int probePtrs = 0;
                    while (!probe.empty() && probe.back() == '*')
                    {
                        ++probePtrs;
                        probe.pop_back();
                        probe = StripCTypeQualifiers(probe);
                    }
                    if (auto mapped = translator->MapTypeToEmux(probe))
                    {
                        Type base = StringToEmuxType(*mapped);
                        for (int p = 0; p < probePtrs; ++p)
                        {
                            base = Type::MakePointer(base, 64);
                        }
                        return base;
                    }
                }
                for (int depth = 0; depth < 8; ++depth)
                {
                    auto tdIt = cTypedefs.find(cur);
                    if (tdIt == cTypedefs.end()) break;
                    cur = StripCTypeQualifiers(tdIt->second);
                }

                int ptrDepth = 0;
                while (!cur.empty() && cur.back() == '*')
                {
                    ++ptrDepth;
                    cur.pop_back();
                    cur = StripCTypeQualifiers(cur);
                }

                if (auto stIt = cStructKeys.find(cur); stIt != cStructKeys.end())
                {
                    if (auto rIt = module.Semantic.ResolvedTypes.find(stIt->second);
                        rIt != module.Semantic.ResolvedTypes.end() && rIt->second.IsValid())
                    {
                        Type base = rIt->second;
                        for (int p = 0; p < ptrDepth; ++p)
                        {
                            base = Type::MakePointer(base, 64);
                        }
                        return base;
                    }
                }

                if (cEnumNames.contains(cur))
                {
                    Type base = Type::MakeSigned(32);
                    for (int p = 0; p < ptrDepth; ++p)
                    {
                        base = Type::MakePointer(base, 64);
                    }
                    return base;
                }

                if (auto mapped = translator->MapTypeToEmux(cur))
                {
                    Type base = StringToEmuxType(*mapped);
                    for (int p = 0; p < ptrDepth; ++p)
                    {
                        base = Type::MakePointer(base, 64);
                    }
                    return base;
                }
                if (ptrDepth > 0)
                {
                    Type base = Type::MakeUnsigned(8);
                    for (int p = 0; p < ptrDepth; ++p)
                    {
                        base = Type::MakePointer(base, 64);
                    }
                    return base;
                }
                return std::nullopt;
            };

            // 2. Registra structs extraidas ANTES das funcoes, calculando o
            // layout C natural (alinhamento = maxFieldAlign) para que funcoes
            // que recebem ou devolvem structs por valor usem a ABI correta.
            for (const auto& str : interpretation->Structs)
            {
                if (str.Name.empty()) continue;
                std::string exposedName = str.Name;
                if (!ApplyCImportOperators(exposedName, cimport.Operators, str.Location, diagnostics))
                {
                    return false;
                }

                const std::string qualifiedName = cimport.ModuleName + "::" + exposedName;

                StructInfo info;
                info.Name = qualifiedName;
                std::uint32_t offset = 0;
                std::uint32_t maxAlign = 1;
                bool layoutOk = !str.Fields.empty();

                for (const auto& [fieldName, fieldTypeStr] : str.Fields)
                {
                    auto fieldTyOpt = resolveCType(fieldTypeStr);
                    if (!fieldTyOpt || !fieldTyOpt->IsValid() || fieldTyOpt->IsVoid())
                    {
                        layoutOk = false;
                        break;
                    }
                    const std::uint32_t fieldAlign = CNaturalFieldAlign(*fieldTyOpt, module.Semantic);
                    maxAlign = std::max(maxAlign, fieldAlign);
                    offset = CRoundUpTo(offset, fieldAlign);

                    StructField f;
                    f.Name = fieldName;
                    f.Ty = *fieldTyOpt;
                    f.OffsetBytes = offset;
                    info.Fields.push_back(std::move(f));

                    offset += fieldTyOpt->GetByteSize();
                }

                if (layoutOk)
                {
                    info.Align = maxAlign;
                    info.SizeBytes = CRoundUpTo(offset, maxAlign);
                    info.LaidOut = true;
                    info.IsExported = true;
                    const Type structTy = Type::MakeNominal(
                        qualifiedName, Type::MakeBuffer(info.SizeBytes * 8));
                    module.Semantic.Structs[qualifiedName] = std::move(info);
                    module.Semantic.ResolvedTypes[qualifiedName] = structTy;
                }

                SymbolEntry entry;
                entry.current_name = exposedName;
                entry.internal_name = str.Name;
                entry.location = str.Location;
                entry.kind = SymbolKind::Struct;
                entry.is_exported = true;
                module.Semantic.Symbols.insert(module.Name, entry);
            }

            // 3. Registra cada funcao extraida na tabela de simbolos unificada.
            // O current_name e o nome qualificado: Modulo::FuncaoC
            // (ex: Math::add), pois o parser agora suporta '::'.
            for (const auto& func : interpretation->Functions)
            {
                // Operadores de cimport aplicam-se ao nome exposto do simbolo
                // (stbi_load -> load com rmpx "stbi_"), nunca ao nome do modulo.
                std::string exposedName = func.Name;
                if (!ApplyCImportOperators(exposedName, cimport.Operators, func.Location, diagnostics))
                {
                    return false;
                }

                SymbolEntry entry;
                entry.current_name = cimport.ModuleName + "::" + exposedName;
                entry.internal_name = func.Name;
                entry.location = func.Location;
                entry.kind = SymbolKind::Function;
                entry.is_exported = true;

                // Converte tipos C para Emux (incluindo structs C registradas acima).
                auto retTypeOpt = resolveCType(func.ReturnType);
                Type retType = retTypeOpt ? *retTypeOpt : Type::MakeUnsigned(64);
                if (!retTypeOpt)
                {
                    const std::string msg =
                        "cimport: tipo de retorno desconhecido '" + func.ReturnType + "' na funcao '" + func.Name + "', usando u64";
                    const std::string warnKey = func.Location.File + ":" +
                        std::to_string(func.Location.Line) + ":" +
                        std::to_string(func.Location.Column) + ":" + msg;
                    if (emittedCImportWarnings.insert(warnKey).second)
                    {
                        diagnostics.Add(
                            DiagnosticCode::E0400_CodegenError,
                            DiagnosticLevel::Warning,
                            func.Location,
                            msg
                        );
                    }
                }

                // Converte tipos dos parametros
                std::vector<Type> paramTypes;
                for (const auto& paramTypeStr : func.ParameterTypes)
                {
                    auto paramTypeOpt = resolveCType(paramTypeStr);
                    if (paramTypeOpt)
                    {
                        paramTypes.push_back(*paramTypeOpt);
                    }
                    else
                    {
                        paramTypes.push_back(Type::MakeUnsigned(64));
                        const std::string msg =
                            "cimport: tipo de parametro desconhecido '" + paramTypeStr + "' na funcao '" + func.Name + "', usando u64";
                        const std::string warnKey = func.Location.File + ":" +
                            std::to_string(func.Location.Line) + ":" +
                            std::to_string(func.Location.Column) + ":" + msg;
                        if (emittedCImportWarnings.insert(warnKey).second)
                        {
                            diagnostics.Add(
                                DiagnosticCode::E0400_CodegenError,
                                DiagnosticLevel::Warning,
                                func.Location,
                                msg
                            );
                        }
                    }
                }

                // Serializa a assinatura para o SymbolEntry.data, para que o
                // SemanticAnalyzer possa recuperá-la depois.
                FunctionSignature sig;
                sig.ReturnType = retType;
                sig.ParameterTypes = paramTypes;
                sig.IsVariadic = func.IsVariadic;
                sig.CallingConvention = Abi::Cdecl;
                sig.Location = func.Location;
                sig.IsExported = true;
                entry.data = SerializeSignature(sig);

                if (!module.Semantic.Symbols.insert(module.Name, entry))
                {
                    // Conflito de nomes ja tratado: ignora se ja existe.
                    continue;
                }

                // Registra tambem o nome simples (sem qualificador de modulo)
                // como entrada adicional na SymbolTable, para que chamadas
                // como 'add(...)' funcionem sem precisar escrever 'Math::add'.
                SymbolEntry simpleEntry = entry;
                simpleEntry.current_name = exposedName;
                simpleEntry.internal_name = func.Name;
                module.Semantic.Symbols.insert(module.Name, simpleEntry);

                // Registra no SemanticContext do modulo, para que o
                // SemanticAnalyzer reconheca a funcao como externa.
                module.Semantic.Functions[entry.current_name] = sig;

                // Registra como Import para o linker saber que e externa.
                ImportInfo importInfo;
                importInfo.Symbol = entry.internal_name;
                importInfo.Library = "";
                importInfo.CallingConvention = Abi::Cdecl;
                importInfo.StackSize = 0;
                module.Semantic.Imports[entry.current_name] = importInfo;

                // Armazena para registro no SemanticContext do projeto.
                m_CImportedFunctions.push_back(CImportedFunction{
                    .Name = entry.current_name,
                    .Symbol = entry.internal_name,
                    .ReturnType = retType,
                    .ParameterTypes = sig.ParameterTypes,
                    .Location = func.Location,
                });
            }
        }
    }

    return true;
}

void CompilerDriver::RegisterCImportedFunctions(
    SemanticContext& semanticContext) const
{
    for (const auto& func : m_CImportedFunctions)
    {
        // Só registra como Import para o linker saber que é externa.
        // Não adiciona a Functions para evitar E0202 no SemanticAnalyzer,
        // que já encontra a função via SymbolTable.
        ImportInfo importInfo;
        importInfo.Symbol = func.Symbol;
        importInfo.Library = "";
        importInfo.CallingConvention = Abi::Cdecl;
        importInfo.StackSize = 0;
        semanticContext.Imports[func.Name] = importInfo;
    }
}

bool CompilerDriver::PrepareBuildLayout(
    const Config::Project& project,
    const SemanticContext& projectInterface,
    std::vector<Module>& modules,
    BuildLayout& layout,
    Diagnostics& diagnostics
)
{
    layout.Base = StripOutputExtension(project.output);
    layout.ExePath = project.type == "static"
        ? fs::path(layout.Base.string() + ".a")
        : (project.target == TargetFormat::Elf ? project.output : fs::path(layout.Base.string() + ".exe"));
    layout.ArchName = ArchName(project.arch);
    layout.CacheRoot = layout.Base;
    layout.CacheRoot += ".emux";
    layout.ObjDir = layout.CacheRoot / "obj" / layout.ArchName;
    layout.LinkDir = layout.CacheRoot / "link" / layout.ArchName;

    std::error_code ec;
    for (const fs::path& dir : { layout.Base.parent_path(), layout.ObjDir, layout.LinkDir })
    {
        if (dir.empty()) continue;
        fs::create_directories(dir, ec);
        if (ec)
        {
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, "Could not create directory - " + dir.string());
            return false;
        }
    }

    layout.CompilerKey = ComputeCompilerKey(project, m_Options.executablePath);
    ComputeModuleInterfaces(modules, projectInterface);

    std::unordered_map<std::string, const Module*> modulesByName;
    modulesByName.reserve(modules.size());
    for (const Module& m : modules) modulesByName.emplace(m.Name, &m);

    for (Module& module : modules)
    {
        PopulateModuleCacheMetadata(module, layout, modulesByName);
        if (m_Options.forceRebuild) continue;

        const auto cached = ReadObject(module.EmoPath);
        if (cached && cached->Key == module.CacheKey && cached->Arch == layout.ArchName)
        {
            module.Object = cached->Code;
            module.IrText = cached->Ir;
            module.FromCache = true;
            if (!m_Options.quiet) Logger::Info("Reused " + module.Name + " from cache.");
        }
    }
    return true;
}

bool CompilerDriver::RunLowering(
    std::vector<Module>& modules,
    const Config::Project& project,
    unsigned jobs,
    Diagnostics& diagnostics
)
{
    return Lowering::LowerAll(modules, PointerBits(project.arch), jobs, diagnostics);
}

// Carrega runtime.emx do diretorio do executavel e passa-o pelo pipeline
// completo (frontend, semantica e lowering). As rotinas saem com o nome base
// (ex.: __emux_wadd); o sufixo privado de cada modulo so e acrescentado na
// injecao.
bool CompilerDriver::LoadRuntime(
    const Config::Project& project,
    std::vector<std::unique_ptr<Exir::Function>>& functions,
    Exir::HelperSet& available,
    std::vector<Exir::Import>& imports,
    Diagnostics& diagnostics
)
{
    // Localiza runtime/ex/runtime.emx relativo ao executavel
    fs::path rtPath = m_Options.executablePath.parent_path() / "runtime" / "runtime.emx";
    if (!fs::exists(rtPath))
    {
        // Fallback: tenta no diretorio de trabalho
        rtPath = fs::current_path() / "runtime" / "runtime.emx";
    }
    if (!fs::exists(rtPath))
    {
        diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{},
            "Runtime file not found at: " + rtPath.string());
        return false;
    }

    // Cria um modulo temporario para o runtime
    Module rtModule;
    rtModule.Path = rtPath;
    rtModule.Key = "runtime:internal";
    rtModule.Name = "Runtime";
    rtModule.Id = "runtime";

    // 1. Frontend: lexico -> preprocessador -> parser
    try
    {
        SourceFile file = FileReader::Read(rtModule.Path);
        rtModule.SourceHash = Hash::Hex(file.GetContent());

        const std::string sourceKey = file.GetName();
        rtModule.Frontend.Sources[sourceKey] = std::move(file);

        Lexer lexer(rtModule.Frontend, rtModule.Frontend.Sources[sourceKey]);
        lexer.Tokenize();

        if (rtModule.Frontend.Diagnostics.HasErrors())
        {
            diagnostics.Append(rtModule.Frontend.Diagnostics);
            return false;
        }

        Preprocessor preprocessor(rtModule.Frontend);
        preprocessor.Process();

        if (rtModule.Frontend.Diagnostics.HasErrors())
        {
            diagnostics.Append(rtModule.Frontend.Diagnostics);
            return false;
        }

        Parser parser(rtModule.Frontend);
        parser.Parse();

        if (rtModule.Frontend.Diagnostics.HasErrors())
        {
            diagnostics.Append(rtModule.Frontend.Diagnostics);
            return false;
        }
    }
    catch (const std::exception& e)
    {
        diagnostics.Add(DiagnosticLevel::Fatal, SourceLocation{}, "Runtime frontend error: " + std::string(e.what()));
        return false;
    }

    // 2. TypeAnalyzer
    RegisterBuiltinTypes(rtModule.Semantic, PointerBits(project.arch));
    TypeAnalyzer::AnalyzeModule(rtModule, PointerBits(project.arch));

    // 3. SemanticAnalyzer - estrutura + completa (runtime e autossuficiente, sem templates)
    {
        SemanticAnalyzer analyzer(*rtModule.Frontend.AST, rtModule.Semantic, diagnostics, PointerBits(project.arch), &rtModule.Types);

        analyzer.RegisterTypeAliases();
        analyzer.RegisterEnums();
        analyzer.RegisterStructs();
        analyzer.RegisterDeclarations();
        analyzer.AnalyzeBodies();
    }
    if (diagnostics.HasErrors()) return false;

    // 4. Lowering
    try
    {
        Lowering lowering;
        lowering.Lower(rtModule, PointerBits(project.arch));
    }
    catch (const std::exception& e)
    {
        diagnostics.Add(DiagnosticLevel::Fatal, SourceLocation{}, "Runtime lowering error: " + std::string(e.what()));
        return false;
    }

    // Extrai as funcoes do runtime com o nome base (sem sufixo de modulo).
    std::unordered_map<std::string, std::string> renamed; // nome antigo -> base
    for (auto& func : rtModule.Ir.Functions)
    {
        if (!func) continue;

        // O runtime e privado de cada modulo e so existe para o codigo que o
        // chama. Deixa de ser exportado para o DCE poder remover as rotinas que
        // o inlining tornou inalcancaveis; a excecao e __emux_wcopy, que o
        // codegen chama sem passar pela IR (marcada na injecao, e so quando o
        // modulo tem regioes).
        func->IsExported = false;

        // Remove o prefixo do modulo 'Runtime_' (ReplaceDoublePoints converte
        // '::' para '_') para que as funcoes tenham o nome esperado pelo
        // codigo do usuario (ex: '__emux_q_div').
        const std::string oldName = func->Name;
        if (func->Name.rfind("Runtime_", 0) == 0)
        {
            func->Name = func->Name.substr(8); // remove "Runtime_"
        }
        if (oldName != func->Name)
        {
            renamed.emplace(oldName, func->Name);
        }

        available.insert(func->Name);
        functions.push_back(std::move(func));
    }
    // Preserva os imports nativos declarados pelo runtime (ex.: kernel32) para
    // serem propagados apenas aos modulos que recebem helpers que os usam.
    for (const Exir::Import& imp : rtModule.Ir.Imports)
    {
        imports.push_back(imp);
    }
    rtModule.Ir.Functions.clear();

    // Normaliza as chamadas dentro do runtime para o nome base. O lowering
    // qualifica-as com o prefixo 'Runtime_' (Runtime_rt_copy); sem esta troca
    // ficariam a apontar para simbolos que ja nao existem.
    auto renameCalls = [&renamed](Exir::Instruction& inst)
    {
        if (inst.Op != Exir::OpCode::Call || !inst.Extra) return;
        auto it = renamed.find(inst.Extra->Text);
        if (it != renamed.end()) inst.Extra->Text = it->second;
    };
    for (const auto& func : functions)
    {
        for (const auto& block : func->Blocks)
        {
            if (!block) continue;
            for (Exir::Instruction& inst : block->Instructions) renameCalls(inst);
            renameCalls(block->Terminator);
        }
    }

    return true;
}

void CompilerDriver::InjectRuntime(
    std::vector<Module>& modules,
    const std::vector<std::unique_ptr<Exir::Function>>& functions,
    const Exir::HelperSet& available,
    const std::vector<Exir::Import>& runtimeImports,
    const std::vector<Exir::HelperSet>& used
)
{
    std::size_t totalInjected = 0;

    // Injeta em cada modulo do usuario so as rotinas alcancaveis a partir das
    // chamadas desse modulo.
    for (std::size_t i = 0; i < modules.size(); ++i)
    {
        Module& module = modules[i];
        if (!module.Frontend.AST) continue;

        // Conjunto alcancavel a partir das chamadas do codigo deste modulo.
        Exir::HelperSet reachable = i < used.size() ? used[i] : Exir::HelperSet{};

        // O codegen copia regioes com __emux_wcopy sem passar pela IR; se o
        // modulo tem valores maiores que um registo, a rotina tem de existir.
        if (UsesWideStorage(module.Ir))
        {
            reachable.insert("__emux_wcopy");
        }

        // Fecho transitivo: as rotinas do runtime chamam outras (rt_* e
        // __emux_*), por isso uma rotina usada arrasta as suas dependencias.
        bool grew = true;
        while (grew)
        {
            grew = false;
            for (const auto& func : functions)
            {
                if (!func || !reachable.contains(func->Name)) continue;

                auto followCall = [&](const Exir::Instruction& inst)
                {
                    if (inst.Op != Exir::OpCode::Call || !inst.Extra) return;
                    const std::string& callee = inst.Extra->Text;
                    if (!available.contains(callee)) return;
                    if (reachable.insert(callee).second) grew = true;
                };

                for (const auto& block : func->Blocks)
                {
                    if (!block) continue;
                    for (const Exir::Instruction& inst : block->Instructions) followCall(inst);
                    followCall(block->Terminator);
                }
            }
        }

        // Sufixo unico por modulo para evitar conflitos de link (cada modulo tem copia privada)
        const std::string moduleSuffix = "_" + module.Name;

        // Mapa de renomeacao: nome base -> nome com sufixo do modulo. Cobre as
        // chamadas dentro das rotinas clonadas e as chamadas do codigo do
        // usuario criadas pelo lowering nao nativo.
        std::unordered_map<std::string, std::string> moduleNameMap;
        for (const auto& rtFunc : functions)
        {
            if (!rtFunc || !reachable.contains(rtFunc->Name)) continue;
            moduleNameMap[rtFunc->Name] = rtFunc->Name + moduleSuffix;
        }

        // Adiciona as funcoes do runtime com nomes unicos por modulo
        for (const auto& rtFunc : functions)
        {
            if (!rtFunc || !reachable.contains(rtFunc->Name)) continue;

            // Clona a funcao para cada modulo (deep clone com CFG)
            auto clone = rtFunc->Clone();

            // Renomeia a funcao clonada com sufixo do modulo
            clone->Name = clone->Name + moduleSuffix;

            // __emux_wcopy e o unico helper que o codegen referencia fora da
            // IR; fica exportado para o DCE o manter. Os restantes seguem o uso
            // real e sao removidos quando o inlining os torna inalcancaveis.
            clone->IsExported = rtFunc->Name == "__emux_wcopy";

            // Atualiza chamadas dentro da funcao clonada para usar os novos nomes
            for (auto& block : clone->Blocks)
            {
                if (!block) continue;
                for (auto& inst : block->Instructions)
                {
                    if (inst.Op == Exir::OpCode::Call && inst.Extra && !inst.Extra->Text.empty())
                    {
                        auto it = moduleNameMap.find(inst.Extra->Text);
                        if (it != moduleNameMap.end())
                        {
                            inst.Extra->Text = it->second;
                        }
                    }
                }
                // Tambem verifica o terminador
                if (block->Terminator.Op == Exir::OpCode::Call && block->Terminator.Extra && !block->Terminator.Extra->Text.empty())
                {
                    auto it = moduleNameMap.find(block->Terminator.Extra->Text);
                    if (it != moduleNameMap.end())
                    {
                        block->Terminator.Extra->Text = it->second;
                    }
                }
            }

            module.Ir.Functions.push_back(std::move(clone));
            ++totalInjected;
        }

        // Atualiza chamadas DO CODIGO DO USUARIO para as funcoes do runtime
        // (o lowering do usuario ja gerou calls para os nomes originais sem sufixo)
        for (auto& func : module.Ir.Functions)
        {
            if (!func) continue;
            // Pula as funcoes do runtime (ja processadas acima)
            if (func->Name.size() > moduleSuffix.size() &&
                func->Name.compare(func->Name.size() - moduleSuffix.size(), moduleSuffix.size(), moduleSuffix) == 0)
            {
                continue;
            }
            for (auto& block : func->Blocks)
            {
                if (!block) continue;
                for (auto& inst : block->Instructions)
                {
                    if (inst.Op == Exir::OpCode::Call && inst.Extra && !inst.Extra->Text.empty())
                    {
                        auto it = moduleNameMap.find(inst.Extra->Text);
                        if (it != moduleNameMap.end())
                        {
                            inst.Extra->Text = it->second;
                        }
                    }
                }
                if (block->Terminator.Op == Exir::OpCode::Call && block->Terminator.Extra && !block->Terminator.Extra->Text.empty())
                {
                    auto it = moduleNameMap.find(block->Terminator.Extra->Text);
                    if (it != moduleNameMap.end())
                    {
                        block->Terminator.Extra->Text = it->second;
                    }
                }
            }
        }

        // Propaga os imports nativos do runtime que as rotinas clonadas
        // realmente chamam (ex.: CreateThread/WaitForSingleObject). Sem isto o
        // gerador nao conhece a convencao nem emite o extern correspondente.
        std::unordered_set<std::string> calledSymbols;
        for (const auto& func : module.Ir.Functions)
        {
            if (!func) continue;
            for (const auto& block : func->Blocks)
            {
                if (!block) continue;
                auto collect = [&](const Exir::Instruction& inst)
                {
                    if (inst.Op == Exir::OpCode::Call && inst.Extra && !inst.Extra->Text.empty())
                        calledSymbols.insert(inst.Extra->Text);
                    else if (inst.Op == Exir::OpCode::Addr && inst.Extra && !inst.Extra->Text.empty())
                        calledSymbols.insert(inst.Extra->Text);
                };
                for (const Exir::Instruction& inst : block->Instructions) collect(inst);
                collect(block->Terminator);
            }
        }

        std::unordered_set<std::string> moduleImportSymbols;
        for (const Exir::Import& imp : module.Ir.Imports)
        {
            moduleImportSymbols.insert(imp.Symbol);
            moduleImportSymbols.insert(imp.Name);
        }
        for (const Exir::Import& imp : runtimeImports)
        {
            if (!calledSymbols.contains(imp.Symbol) && !calledSymbols.contains(imp.Name))
                continue;
            if (!moduleImportSymbols.insert(imp.Symbol).second) continue;
            moduleImportSymbols.insert(imp.Name);
            module.Ir.Imports.push_back(imp);
            auto& userExt = module.Ir.ExternalFunctions;
            userExt.erase(
                std::remove_if(userExt.begin(), userExt.end(),
                    [&](const std::string& name) {
                        return name == imp.Symbol || name == imp.Name;
                    }),
                userExt.end()
            );
        }

        // Remove simbolos do runtime de ExternalFunctions (evita extern + definicao local)
        std::unordered_set<std::string> rtNames;
        for (const auto& rtFunc : functions)
        {
            if (!rtFunc || !reachable.contains(rtFunc->Name)) continue;
            rtNames.insert(rtFunc->Name + moduleSuffix);
        }
        auto& extFuncs = module.Ir.ExternalFunctions;
        extFuncs.erase(
            std::remove_if(extFuncs.begin(), extFuncs.end(),
                [&rtNames](const std::string& name) { return rtNames.contains(name); }),
            extFuncs.end()
        );

        // Marca que o runtime foi injetado (para desativar EmitArchHelpers no gerador)
        module.Ir.Name = "RuntimeInjected"; // flag simples
    }

    if (!m_Options.quiet)
    {
        Logger::Info("Runtime injected: " + std::to_string(totalInjected) + " helper copy(ies) across " +
            std::to_string(modules.size()) + " module(s).");
    }
}

bool CompilerDriver::RunExirOptimization(std::vector<Module>& modules, unsigned optLevel)
{
    Exir::ExirOptimizer::Optimize(modules, static_cast<int>(optLevel));
    return true;
}

bool CompilerDriver::RunCodegen(
    std::vector<Module>& modules,
    const Config::Project& project,
    const BuildLayout& layout,
    unsigned jobs,
    Diagnostics& diagnostics,
    std::size_t& compiledCount
)
{
    std::vector<std::string> failures(modules.size());
    std::size_t reused = 0;
    for (const Module& m : modules) if (m.FromCache) ++reused;

    Parallel::For(modules.size(), jobs, [&](std::size_t i)
    {
        Module& module = modules[i];
        if (module.FromCache) return;
        try { failures[i] = CodegenSingleModule(module, project, layout.ArchName); }
        catch (const std::exception& e) { failures[i] = "Module '" + module.Name + "': " + e.what(); }
    });

    bool failed = false;
    for (std::size_t i = 0; i < modules.size(); ++i)
    {
        if (failures[i].empty()) continue;
        failed = true;
        diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{}, failures[i]);
        PrintToolLog(modules[i].LogPath);
    }
    if (failed) return false;

    compiledCount = modules.size() - reused;
    if (!m_Options.quiet && compiledCount > 0) Logger::Info("Compiled " + std::to_string(compiledCount) + " module(s).");
    if (!m_Options.quiet && reused > 0) Logger::Info("Reused " + std::to_string(reused) + " module(s) from cache.");
    return true;
}

bool CompilerDriver::RunLink(
    std::vector<Module>& modules,
    const Config::Project& project,
    const SemanticContext& projectInterface,
    const BuildLayout& layout,
    std::size_t compiledCount,
    Diagnostics& diagnostics
)
{
    // Um projeto do tipo 'static' não tem função de entrada: o ponto 'Start'
    // só é exigido para executáveis. Resolver a entrada antes de saber o tipo
    // fazia uma biblioteca estática falhar com E0405.
    const bool isStatic = project.type == "static";
    const ObjectFormat fmt =
        project.target == TargetFormat::Elf ? ObjectFormat::Elf : ObjectFormat::Coff;

    std::optional<std::string> entry;
    if (!isStatic)
    {
        entry = ResolveEntrySymbol(projectInterface, project.arch, fmt, diagnostics);
        if (!entry) return false;
    }

    WriteDebugExirSidecar(layout.Base, modules);

    const std::vector<std::string> libraries = CollectLinkLibraries(projectInterface);
    const std::string linkKey = ComputeLinkKey(layout, project, isStatic ? "" : *entry, libraries, modules);
    const fs::path stampPath = layout.CacheRoot / "link.stamp";

    const bool needLink = m_Options.forceRebuild || compiledCount > 0 ||
        !fs::exists(layout.ExePath) || ReadTextFile(stampPath) != linkKey;
    if (!needLink)
    {
        if (!m_Options.quiet) Logger::Info("Output is up to date.");
        return true;
    }

    std::vector<fs::path> objects;
    if (!CollectLinkObjects(modules, project, layout, m_Options.runtimeCacheDir, isStatic ? "" : *entry, objects, diagnostics))
        return false;

    if (!m_Options.quiet) Logger::Info("Linking " + layout.ExePath.string() + ".");
    std::error_code ec;
    fs::remove(stampPath, ec);

    const fs::path linkLog = layout.LinkDir / "link.log";
    LinkRequest request;
    request.Objects = objects;
    // Adiciona objetos .o gerados a partir de fontes .c em 'sources'
    // (compilados separadamente em CompileProject via libtcc), um por um.
    for (const fs::path& source : project.sources)
    {
        const std::string ext = source.extension().string();
        if (ext == ".c" || ext == ".C")
        {
            const fs::path cObjectPath = layout.ObjDir / (source.filename().string() + ".o");
            if (project.target == TargetFormat::Elf)
            {
                request.Objects.push_back(cObjectPath);
            }
            else
            {
                // Os objetos Emux para PE sao COFF; converte o objeto ELF produzido
                // pelo TinyCC para COFF antes de entregar ao linker.
                const fs::path coffObjectPath = layout.LinkDir / (source.filename().string() + ".coff.obj");
                std::string convertError;
                if (!ConvertElfObjectFileToCoff(cObjectPath, coffObjectPath, convertError))
                {
                    diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{},
                        "Could not convert project C object to COFF: " + convertError);
                    return false;
                }
                request.Objects.push_back(coffObjectPath);
            }
        }
    }
    request.Output = layout.ExePath;
    request.LogPath = linkLog;
    request.Arch = project.arch;
    request.Subsystem = project.subsystem;
    request.Entry = (project.target == TargetFormat::Elf)
        ? "emux_entry"
        : ((project.arch == Architecture::X86) ? "_emux_entry" : "emux_entry");
    request.Libraries = libraries;
    request.Kind = project.linker;
    request.Target = project.target;
    request.TccRuntimeDir =
        ExecutableDirectory(m_Options.executablePath) / "libs" / "tcc";
    request.CreateArchive = project.type == "static";

    // Coleta código C de todos os módulos.
    std::vector<std::string> cCodeBlocks;
    for (const auto& mod : modules)
    {
        for (const auto& cCode : mod.CCode)
        {
            cCodeBlocks.push_back(cCode);
        }
    }

    // Diretorios de include do projeto e dos fontes .c em sources.
    std::vector<fs::path> cIncludeDirs = project.include;
    for (const fs::path& source : project.sources)
    {
        const std::string ext = source.extension().string();
        if (ext == ".c" || ext == ".C")
        {
            cIncludeDirs.push_back(source.parent_path());
        }
    }

    if (!cCodeBlocks.empty())
    {
        // O libtcc gera apenas um objeto relocavel e o BuiltinLinker liga-o
        // aos objetos dos modulos.
        if (project.arch != Architecture::X86_64)
        {
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{},
                "Embedded C code requires the x86_64 architecture.");
            return false;
        }

        const fs::path cObjectPath = layout.LinkDir / "emux_c_code.o";
        std::string cError;
        if (!CompileCToObjectFile(cCodeBlocks, cIncludeDirs, cObjectPath, request.TccRuntimeDir, project.target, &cError))
        {
            diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{},
                "Could not compile embedded C code: " + cError);
            return false;
        }

        if (project.target == TargetFormat::Elf)
        {
            request.Objects.push_back(cObjectPath);
        }
        else
        {
            // Os objetos Emux para PE sao COFF; converte o objeto ELF produzido
            // pelo TinyCC para COFF antes de entregar ao linker.
            const fs::path coffObjectPath = layout.LinkDir / "emux_c_code.obj";
            std::string convertError;
            if (!ConvertElfObjectFileToCoff(cObjectPath, coffObjectPath, convertError))
            {
                diagnostics.Add(DiagnosticCode::E0400_CodegenError, DiagnosticLevel::Fatal, SourceLocation{},
                    "Could not convert embedded C object to COFF: " + convertError);
                return false;
            }
            request.Objects.push_back(coffObjectPath);
        }
    }

    std::unique_ptr<ILinker> linker = std::make_unique<BuiltinLinker>();

    const int linkResult = linker->Link(request);
    if (linkResult != 0)
    {
        diagnostics.Add(DiagnosticCode::E0405_LinkFailed, DiagnosticLevel::Fatal, SourceLocation{},
            "Linker (builtin) failed with exit code " + std::to_string(linkResult) + ".");
        PrintToolLog(linkLog);
        return false;
    }

    std::ofstream stamp(stampPath, std::ios::trunc);
    if (stamp) stamp << linkKey;
    return true;
}

bool CompilerDriver::CompileProject(Config::Project& project, Diagnostics& diagnostics)
{
    if (m_Options.quiet) Logger::SetQuiet(true);
    if (!PrepareProject(project, diagnostics)) return false;

    std::vector<Module> sourceModules;
    std::vector<fs::path> cSources;
    if (!SetupModules(project, sourceModules, cSources, diagnostics)) return false;

    const unsigned jobs = ResolveJobCount(project);
    if (!m_Options.quiet) Logger::Info("Using " + std::to_string(jobs) + " job(s).");

    if (!RunFrontend(sourceModules, jobs, diagnostics)) return false;

    // Interpreta headers C declarados via cimport e registra os simbolos
    // extraídos na tabela de símbolos unificada de cada módulo.
    // Isso deve ser feito ANTES do AggregateModules, pois as diretivas CImports
    // estão nos sourceModules individuais.
    std::vector<Module> modules;
    if (!AggregateModules(project, sourceModules, modules, diagnostics)) return false;
    if (diagnostics.HasErrors()) return false;

    // Arquivos .c em 'sources' sao unidades de traducao diretas: nao sao
    // injetados como CCode num unico modulo. Eles sao compilados como objetos
    // .o separados (veja abaixo, apos a criacao do layout) e ligados via
    // request.Objects. Apenas headers via cimport seguem o fluxo de CCode.
    if (!cSources.empty())
    {
        // Nao ha injecao aqui; a compilacao ocorre mais abaixo, quando
        // 'layout.ObjDir' ja esta disponivel.
    }

    // A traducao C e uma etapa opcional: so corre quando existe pelo menos
    // uma diretiva cimport nos modulos fonte.
    bool hasCImports = false;
    for (const Module& source : sourceModules)
    {
        if (!source.Frontend.CImports.empty())
        {
            hasCImports = true;
            break;
        }
    }
    if (hasCImports && !ProcessCImports(modules, sourceModules, cSources, project.target, diagnostics)) return false;

    // Primeira passagem de tipos, por modulo: classifica os tipos obvios e
    // guarda todas as expressões no TypeContext antes da semântica.
    TypeAnalyzer::AnalyzeAll(modules, PointerBits(project.arch));

    // SemanticAnalyzer(1): validacao estrutural por modulo, sem tipos
    // resolvidos. Corre antes da agregação de módulos.
    SemanticAnalyzer::AnalyzeStructure(modules, diagnostics);
    if (diagnostics.HasErrors()) return false;

    SemanticContext projectInterface;
    // Registra funcoes C importadas via cimport no SemanticContext, para que
    // o SemanticAnalyzer as reconheça como externas.
    RegisterCImportedFunctions(projectInterface);
    if (!RunSemantic(modules, project, diagnostics, projectInterface)) return false;

    BuildLayout layout;
    if (!PrepareBuildLayout(project, projectInterface, modules, layout, diagnostics)) return false;

    // Compila cada .c em 'sources' como um objeto .o separado via libtcc.
    // Cada fonte e uma unidade de traducao independente: um objeto por arquivo,
    // colocado em layout.ObjDir com nome baseado no ficheiro fonte (ex.: foo.c.o).
    if (!cSources.empty())
    {
        // Diretorios de include: do projeto mais o diretorio de cada fonte .c.
        std::vector<fs::path> cIncludeDirs = project.include;
        for (const fs::path& source : cSources)
        {
            cIncludeDirs.push_back(source.parent_path());
        }

        const fs::path tccRuntimeDir =
            ExecutableDirectory(m_Options.executablePath) / "libs" / "tcc";

        for (const fs::path& cSource : cSources)
        {
            std::ifstream cFile(cSource, std::ios::in | std::ios::binary);
            if (!cFile)
            {
                diagnostics.Add(
                    DiagnosticCode::E0400_CodegenError,
                    DiagnosticLevel::Fatal,
                    SourceLocation{},
                    "Could not read C source file '" + cSource.string() + "'."
                );
                return false;
            }
            std::stringstream cBuffer;
            cBuffer << cFile.rdbuf();

            const fs::path objectPath = layout.ObjDir / (cSource.filename().string() + ".o");
            std::string cError;
            if (!CompileCToObjectFile(
                    { cBuffer.str() },
                    cIncludeDirs,
                    objectPath,
                    tccRuntimeDir,
                    project.target,
                    &cError))
            {
                diagnostics.Add(
                    DiagnosticCode::E0400_CodegenError,
                    DiagnosticLevel::Fatal,
                    SourceLocation{},
                    "Could not compile C source file '" + cSource.string() + "': " + cError
                );
                return false;
            }
        }
    }

    if (m_Options.dumpAst) DumpAstSidecar(layout.Base, modules);
    if (!RunLowering(modules, project, jobs, diagnostics)) return false;

    // Carrega o runtime (escrito em Emux) antes do lowering nao nativo: e a
    // lista de helpers disponiveis que decide o que pode ser reescrito.
    std::vector<std::unique_ptr<Exir::Function>> runtimeFunctions;
    Exir::HelperSet runtimeAvailable;
    std::vector<Exir::Import> runtimeImports;
    if (!LoadRuntime(project, runtimeFunctions, runtimeAvailable, runtimeImports, diagnostics)) return false;

    // Reescreve as operacoes nao nativas em chamadas ao runtime, para que o
    // otimizador as veja (e possa inlinar os helpers pequenos) e o gerador so
    // tenha de baixar operacoes nativas. Os helpers efetivamente usados ficam
    // registados por modulo para a injecao seletiva.
    std::vector<Exir::HelperSet> usedHelpers(modules.size());
    for (std::size_t i = 0; i < modules.size(); ++i)
    {
        Module& module = modules[i];

        // Modulos vindos da cache nao tem IR carregado: reescrever apagaria o
        // texto guardado no objeto. Modulos sem AST tambem nao recebem o
        // runtime, por isso nao podem ficar com chamadas a ele.
        if (module.FromCache || !module.Frontend.AST) continue;

        RewriteNonNativeOps(module.Ir, runtimeAvailable, usedHelpers[i]);
    }

    // Regista chamadas diretas a helpers de runtime geradas pelo lowering de
    // bits (nao via NonNativeLowering::AppendCall) para que sejam injetadas.
    for (std::size_t i = 0; i < modules.size(); ++i)
    {
        Module& module = modules[i];
        if (module.FromCache || !module.Frontend.AST) continue;

        auto registerCall = [&](const Exir::Instruction& inst)
        {
            if (inst.Op == Exir::OpCode::Call && inst.Extra &&
                !inst.Extra->Text.empty() &&
                runtimeAvailable.contains(inst.Extra->Text))
            {
                usedHelpers[i].insert(inst.Extra->Text);
            }
        };

        for (auto& func : module.Ir.Functions)
        {
            if (!func) continue;
            for (auto& block : func->Blocks)
            {
                if (!block) continue;
                for (auto& inst : block->Instructions) registerCall(inst);
                registerCall(block->Terminator);
            }
        }
    }

    // Injeta so as rotinas do runtime alcancaveis a partir dessas chamadas.
    InjectRuntime(modules, runtimeFunctions, runtimeAvailable, runtimeImports, usedHelpers);

    for (Module& module : modules)
    {
        if (module.FromCache || !module.Frontend.AST) continue;

        // O texto do IR e o registo do que seguiu para o gerador; sem isto o
        // dump .pre.exir (e o .exir a -O0) mostraria o IR anterior a injecao.
        module.IrText = Exir::Printer::ToString(module.Ir);
    }
    if (m_Options.dumpExir) WriteDebugExirSidecar(layout.Base, modules, ".pre.exir");
    if (!RunExirOptimization(modules, project.opt)) return false;

    std::size_t compiledCount = 0;
    if (!RunCodegen(modules, project, layout, jobs, diagnostics, compiledCount)) return false;
    return RunLink(modules, project, projectInterface, layout, compiledCount, diagnostics);
}

bool CompilerDriver::CompileFile(
    const fs::path& sourceFile,
    const fs::path& outputFile,
    Diagnostics& diagnostics
)
{
    const fs::path absSource = fs::absolute(sourceFile).lexically_normal();
    Config::Project project;
    project.name = absSource.filename().string();
    project.type = "executable";
    project.arch = m_Options.arch.value_or(Architecture::X86_64);
    project.linker = m_Options.linker;
    project.generator = m_Options.generator.value_or(GeneratorKind::AsmJit);
    project.target = m_Options.target.value_or(DefaultTargetFormat());
    project.subsystem = m_Options.subsystem;
    project.semicolons = m_Options.semicolons;
    project.opt = m_Options.optLevel.value_or(0);
    project.output = outputFile.empty() ? absSource.stem() : outputFile;
    project.include = DefaultIncludeDirectories(absSource.parent_path(), m_Options.executablePath);
    project.sources = { absSource };
    return CompileProject(project, diagnostics);
}

} // namespace Emux
