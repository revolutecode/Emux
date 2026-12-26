#include <Emux/Compiler/Semantic/ModuleAnalyzer.hpp>
#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>

#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/Comptime/ComptimeValue.hpp>
#include <Emux/Compiler/DiagnosticCode.hpp>
#include <Emux/Compiler/Module.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Compiler/Semantic/SemanticSupport.hpp>

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

namespace ModuleAnalyzer
{

// Valida o grafo de modulos a partir das seccoes presentes nos ASTs: imports e
// amigos tem de existir. Corre tanto no pipeline normal (modulos ja agregados)
// como no runner de diagnostico (um modulo por ficheiro), por isso le as
// seccoes diretamente da AST.
void ValidateModuleGraph(
    const std::vector<Module>& modules,
    ModuleDependencyGraph& graph,
    Diagnostics& diagnostics
)
{
    struct Info
    {
        std::vector<Token> Imports;
        std::vector<Token> Friends;
    };

    std::map<std::string, Info> info;
    for (const Module& module : modules)
    {
        if (!module.Frontend.AST) continue;
        for (const auto& child : module.Frontend.AST->Children)
        {
            if (!child || child->GetType() != NodeType::Section) continue;
            const SectionNode& section = static_cast<const SectionNode&>(*child);
            Info& entry = info[section.Name.Text];
            entry.Imports.insert(
                entry.Imports.end(),
                section.Imports.begin(),
                section.Imports.end());
            entry.Friends.insert(
                entry.Friends.end(),
                section.Friends.begin(),
                section.Friends.end());
        }
    }

    if (info.empty()) return;

    for (const auto& [name, entry] : info)
    {
        for (const Token& import : entry.Imports)
        {
            // Importar o mesmo modulo duas vezes e valido: a aresta e unica.
            if (!graph.Imports[name].insert(import.Text).second) continue;

            if (!info.contains(import.Text))
            {
                diagnostics.Add(
                    DiagnosticCode::E0406_DependencyNotFound,
                    DiagnosticLevel::Error,
                    import.Location,
                    "Module '" + name + "' imports unknown module '" + import.Text + "'."
                );
            }
        }

        for (const Token& friendName : entry.Friends)
        {
            if (!graph.Friends[name].insert(friendName.Text).second) continue;
            if (!info.contains(friendName.Text))
            {
                diagnostics.Add(
                    DiagnosticCode::E0406_DependencyNotFound,
                    DiagnosticLevel::Error,
                    friendName.Location,
                    "Module '" + name + "' declares unknown friend module '" +
                    friendName.Text + "'."
                );
            }
        }
    }
}

void ValidateModuleCalls(
    const SemanticContext& semantic,
    Diagnostics& diagnostics
)
{
    for (const auto& [name, signatures] : semantic.FunctionCalls)
    {
        auto it = semantic.Functions.find(name);

        if (it == semantic.Functions.end())
        {
            DiagnosticCode code = DiagnosticCode::E0201_UndefinedSymbol;
            std::string message = "Function '" + name + "' not defined.";

            if (semantic.PrivateFunctions.contains(name))
            {
                code = DiagnosticCode::E0221_PrivateSymbolAccess;
                message = "Function '" + name + "' is local to module '" +
                    ModuleOfSymbol(name) + "' and is not accessible here.";
            }
            else if (semantic.PublicFunctions.contains(name))
            {
                code = DiagnosticCode::E0231_ModuleNotImported;
                message = "Function '" + name + "' belongs to module '" +
                    ModuleOfSymbol(name) + "', which is not imported.";
            }

            for (const FunctionCallSignature& signature : signatures)
            {
                diagnostics.Add(code, signature.Location, message);
            }
            continue;
        }

        const FunctionSignature& functionSignature = it->second;
        const bool isCVariadic = functionSignature.IsVariadic;
        const bool isVariadic = functionSignature.VariadicElementType.has_value();
        std::size_t numberOfParams = functionSignature.ParameterTypes.size();
        const std::size_t fixedParams = isVariadic && numberOfParams > 0
            ? numberOfParams - 1
            : numberOfParams;

        for (const FunctionCallSignature& signature : signatures)
        {
            std::size_t numberOfParamsReceived = signature.ParameterTypes.size();

            if (isVariadic || isCVariadic)
            {
                if (numberOfParamsReceived < fixedParams)
                {
                    diagnostics.Add(
                        DiagnosticLevel::Error,
                        signature.Location,
                        "Function '" +
                        name + "' expects at least " + std::to_string(fixedParams) +
                        " argument(s), but received " + std::to_string(numberOfParamsReceived)
                    );
                    break;
                }
            }
            else if (numberOfParams != numberOfParamsReceived)
            {
                diagnostics.Add(
                    DiagnosticLevel::Error,
                    signature.Location,
                    "Function '" +
                    name + "' expects " + std::to_string(numberOfParams) +
                    ", but received " + std::to_string(numberOfParamsReceived)
                );
                break;
            }

            const std::size_t checkCount = isVariadic
                ? numberOfParamsReceived
                : (isCVariadic ? numberOfParams : numberOfParams);
            for (size_t i = 0; i < checkCount; ++i)
            {
                const Type& left = signature.ParameterTypes[i];
                const Type& right = (isVariadic && i >= fixedParams)
                    ? *functionSignature.VariadicElementType
                    : functionSignature.ParameterTypes[i];

                if (!left.IsValid() || !right.IsValid()) continue;

                // Um bloco b [[restrict]] nao converte implicitamente para
                // ponteiro; o chamador tem de usar static_cast.
                if (i < signature.RestrictedBuffers.size() &&
                    signature.RestrictedBuffers[i] &&
                    right.IsPointer() && left.IsBuffer())
                {
                    diagnostics.Add(
                        DiagnosticLevel::Error,
                        signature.Location,
                        "Buffer argument is declared [[restrict]]; conversion to '" +
                        right.DisplayName() + "' in function call '" + name +
                        "' requires an explicit static_cast."
                    );
                    break;
                }

                // Parametro de struct: a compatibilidade segue a copia —
                // identidade nominal por omissao, equivalencia estrutural quando
                // alguma das structs e [[unrestrict]]. [[restrict]] no parametro
                // exige o tipo nominal exato, rejeitando structs apenas com o
                // mesmo layout (e literais anonimos, que nao tem identidade).
                if (IsStructType(semantic, right))
                {
                    const bool strict =
                        i < functionSignature.ParameterRestricted.size() &&
                        functionSignature.ParameterRestricted[i];

                    const bool structOk = strict
                        ? (left.Kind == TypeKind::Nominal && left.Name == right.Name)
                        : (IsStructType(semantic, left) &&
                           StructsCompatible(semantic, right, left));

                    if (!structOk)
                    {
                        diagnostics.Add(
                            DiagnosticLevel::Error,
                            signature.Location,
                            strict
                                ? "Parametro [[restrict]] de '" + name +
                                  "' exige a struct nominal '" + right.DisplayName() +
                                  "'; '" + left.DisplayName() +
                                  "' nao e exatamente esse tipo (structs apenas com o "
                                  "mesmo layout ou literais anonimos sao rejeitados)."
                                : "Impossible conversion of " + left.DisplayName() +
                                  " to " + right.DisplayName() +
                                  " in function call '" + name + "'."
                        );
                        break;
                    }
                    continue;
                }

                const bool restricted =
                    i < functionSignature.ParameterRestricted.size() &&
                    functionSignature.ParameterRestricted[i];

                bool compatible = restricted
                    ? right.CanAssignFrom(left)
                    : right.Representation().CanAssignFrom(left.Representation());

                // Replacement (ideia 2): ponteiro Base* aceita Derived*
                if (!compatible && right.IsPointer() && left.IsPointer() &&
                    right.Pointee() && left.Pointee() &&
                    IsStructType(semantic, *right.Pointee()) && IsStructType(semantic, *left.Pointee()) &&
                    StructsCompatible(semantic, *right.Pointee(), *left.Pointee()))
                {
                    compatible = true;
                }

                if (!compatible &&
                    right.IsPointer() && left.IsInteger() &&
                    i < signature.LiteralValues.size() &&
                    signature.LiteralValues[i].has_value() &&
                    *signature.LiteralValues[i] == 0)
                {
                    // Ponteiro nulo constante: 0 e aceite sem cast.
                    compatible = true;
                }

                if (!compatible &&
                    i < signature.LiteralValues.size() &&
                    signature.LiteralValues[i].has_value() &&
                    FitsLiteral(right, *signature.LiteralValues[i]))
                {
                    compatible = true;
                }

                if (!compatible)
                {
                    diagnostics.Add(
                        DiagnosticLevel::Error,
                        signature.Location,
                        "Impossible conversion of " +
                        left.DisplayName() + " to " +
                        right.DisplayName() +
                        " in function call '"+
                        name +
                        "'."
                    );
                    break;
                }
            }
        }
    }
}

void ValidateProjectSemantic(
    SemanticContext& semantic,
    Diagnostics& diagnostics
)
{
    std::vector<std::string> entryModules;
    for (const auto& [name, scope] : semantic.Scopes)
    {
        (void)scope;
        if (IsEntryModuleName(name))
        {
            entryModules.push_back(name);
        }
    }

    if (entryModules.empty())
    {
        diagnostics.Add(
            DiagnosticLevel::Fatal,
            {},
            "Section 'Main' not found! This is the entry point."
        );
        return;
    }

    // [Main], [main] e [MAIN] são módulos distintos (identidade exata), mas
    // todos disputam o papel de entrada. Mais do que uma grafia é ambíguo.
    if (entryModules.size() > 1)
    {
        std::sort(entryModules.begin(), entryModules.end());
        std::string names;
        for (const std::string& name : entryModules)
        {
            if (!names.empty()) names += ", ";
            names += "[" + name + "]";
        }
        diagnostics.Add(
            DiagnosticLevel::Fatal,
            {},
            "Multiple entry modules found (" + names +
            "); the entry module may use only one spelling."
        );
        return;
    }

    const std::string entryModule = entryModules.front();
    semantic.EntryModule = entryModule;

    const std::string startKey = entryModule + "::Start";
    const std::string underscoreStartKey = entryModule + "::_Start";

    if (!semantic.Functions.contains(startKey) && !semantic.Functions.contains(underscoreStartKey))
    {
        diagnostics.Add(
            DiagnosticLevel::Fatal,
            {},
            "Function '" + entryModule + "::Start' or '" + entryModule + "::_Start' not found! This is the entry point."
        );
    }

    for (const std::string& entry : { startKey, underscoreStartKey })
    {
        if (semantic.Imports.contains(entry))
        {
            diagnostics.Add(
                DiagnosticLevel::Fatal,
                {},
                "Entry point function '" + entry + "' cannot be imported."
            );
        }
    }

    // A assinatura da entrada e validada aqui, na semantica, para que qualquer
    // consumidor (CLI, runner de diagnostico ou testes in-process) a rejeite
    // antes de gerar codigo.
    const FunctionSignature* entrySignature = nullptr;
    for (const std::string& entry : { startKey, underscoreStartKey })
    {
        const auto found = semantic.Functions.find(entry);
        if (found != semantic.Functions.end())
        {
            entrySignature = &found->second;
            break;
        }
    }

    if (!entrySignature)
    {
        return;
    }

    if (entrySignature->ReturnType.IsValid() && !entrySignature->ReturnType.IsInteger())
    {
        diagnostics.Add(
            DiagnosticCode::E0200_TypeMismatch,
            DiagnosticLevel::Fatal,
            {},
            "Entry point function must return an integer type, but returns '" +
            entrySignature->ReturnType.ToString() + "'."
        );
    }

    if (!entrySignature->ParameterTypes.empty())
    {
        diagnostics.Add(
            DiagnosticCode::E0208_ArgumentCountMismatch,
            DiagnosticLevel::Fatal,
            {},
            "Entry point function must not declare parameters."
        );
    }
}

void InitModuleSemantics(
    std::vector<Module>& modules,
    const ModuleDependencyGraph& graph,
    std::uint32_t ptrBits
)
{
    std::unordered_map<std::string, Module*> byName;
    for (Module& module : modules)
    {
        byName.emplace(module.Name, &module);
        module.Semantic.ModuleName = module.Name;

        if (const auto imports = graph.Imports.find(module.Name);
            imports != graph.Imports.end())
        {
            module.Semantic.ImportedModules = imports->second;
        }

        if (const auto friends = graph.Friends.find(module.Name);
            friends != graph.Friends.end())
        {
            module.Semantic.FriendDeclarations = friends->second;
        }

        RegisterBuiltinTypes(module.Semantic, ptrBits);
        for (const auto& [name, scope] : module.Frontend.Scopes)
        {
            module.Semantic.Scopes.emplace(name, scope);
        }
    }

    // 'friend B' em A concede a B acesso aos 'local' de A. A inversao da
    // relacao e feita aqui para que a distribuicao de simbolos privados saiba
    // quem sao os destinatarios.
    for (Module& module : modules)
    {
        for (const std::string& friendName : module.Semantic.FriendDeclarations)
        {
            const auto target = byName.find(friendName);
            if (target != byName.end())
            {
                target->second->Semantic.FriendModules.insert(module.Name);
            }
        }
    }
}

void CollectTypesAndScopes(
    const std::vector<Module>& modules,
    SemanticContext& projectInterface,
    Diagnostics& diagnostics
)
{
    for (const Module& module : modules)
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
            projectInterface.EnumElements.emplace(name, elem);
        for (const auto& [name, resolved] : module.Semantic.ResolvedTypes)
        {
            const auto sit = module.Semantic.Structs.find(name);
            if (sit != module.Semantic.Structs.end() && !sit->second.IsExported) continue;
            projectInterface.ResolvedTypes.emplace(name, resolved);
        }
        for (const auto& [name, info] : module.Semantic.Structs)
            if (info.IsExported) projectInterface.Structs.emplace(name, info);
        for (const auto& [name, scope] : module.Semantic.Scopes)
            projectInterface.Scopes.emplace(name, scope);
    }
}

void DistributeTypesAndScopes(std::vector<Module>& modules, const SemanticContext& projectInterface)
{
    for (Module& module : modules)
    {
        for (const auto& [name, alias] : projectInterface.TypeAliases)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.TypeAliases.emplace(name, alias);
        }
        for (const auto& [name, elem] : projectInterface.EnumElements)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.EnumElements.emplace(name, elem);
        }
        for (const auto& [name, resolved] : projectInterface.ResolvedTypes)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.ResolvedTypes.emplace(name, resolved);
        }
        for (const auto& [name, info] : projectInterface.Structs)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.Structs.emplace(name, info);
        }

        // Os escopos continuam globais: sao metadados de modulo usados para
        // detetar a entrada e nao simbolos que o utilizador possa referenciar.
        for (const auto& [name, scope] : projectInterface.Scopes)
            module.Semantic.Scopes.emplace(name, scope);
    }
}

void ConfigureTypeVisibility(std::vector<Module>& modules)
{
    std::unordered_set<std::string> publicTypes;
    std::unordered_map<std::string, StructInfo> privateStructs;
    std::unordered_map<std::string, Type> privateResolvedTypes;
    std::unordered_set<std::string> privateTypes;

    for (const Module& module : modules)
    {
        for (const auto& [name, alias] : module.Semantic.TypeAliases)
        {
            (void)alias;
            publicTypes.insert(name);
        }

        for (const auto& [name, info] : module.Semantic.Structs)
        {
            if (info.IsExported)
            {
                publicTypes.insert(name);
            }
            else
            {
                privateStructs.emplace(name, info);
                privateTypes.insert(name);
            }
        }

        for (const auto& [name, type] : module.Semantic.ResolvedTypes)
        {
            const auto structure = module.Semantic.Structs.find(name);
            if (structure == module.Semantic.Structs.end() || structure->second.IsExported)
            {
                publicTypes.insert(name);
            }
            else
            {
                privateResolvedTypes.emplace(name, type);
                privateTypes.insert(name);
            }
        }
    }

    for (Module& module : modules)
    {
        module.Semantic.PublicTypes = publicTypes;
        module.Semantic.PrivateTypes = privateTypes;
        module.Semantic.PrivateStructs = privateStructs;
        module.Semantic.PrivateResolvedTypes = privateResolvedTypes;

        // Amizade: copia os tipos privados dos modulos que concederam acesso.
        for (const std::string& friendName : module.Semantic.FriendModules)
        {
            for (const auto& [name, info] : privateStructs)
            {
                if (ModuleOfSymbol(name) == friendName)
                    module.Semantic.Structs.emplace(name, info);
            }
            for (const auto& [name, type] : privateResolvedTypes)
            {
                if (ModuleOfSymbol(name) == friendName)
                    module.Semantic.ResolvedTypes.emplace(name, type);
            }
        }
    }
}

void ConfigureValueVisibility(std::vector<Module>& modules)
{
    std::unordered_set<std::string> publicFunctions;
    std::unordered_set<std::string> publicVariables;
    std::unordered_map<std::string, FunctionSignature> privateFunctions;
    std::unordered_map<std::string, Type> privateVariables;
    std::unordered_set<std::string> privateConstVariables;
    std::unordered_set<std::string> privateRestrictedBuffers;

    for (const Module& module : modules)
    {
        for (const auto& [name, signature] : module.Semantic.Functions)
        {
            if (signature.IsExported) publicFunctions.insert(name);
            else privateFunctions.emplace(name, signature);
        }

        for (const auto& [name, type] : module.Semantic.Variables)
        {
            // Elementos de enum sao constantes publicas, nao variaveis
            // privadas: nao entram na classificacao de visibilidade.
            if (module.Semantic.EnumElements.contains(name)) continue;

            if (module.Semantic.ExportedVariables.contains(name))
            {
                publicVariables.insert(name);
            }
            else
            {
                privateVariables.emplace(name, type);
                if (module.Semantic.ConstVariables.contains(name))
                    privateConstVariables.insert(name);
                if (module.Semantic.RestrictedBuffers.contains(name))
                    privateRestrictedBuffers.insert(name);
            }
        }
    }

    for (Module& module : modules)
    {
        module.Semantic.PublicFunctions = publicFunctions;
        module.Semantic.PublicVariables = publicVariables;
        module.Semantic.PrivateFunctions = privateFunctions;
        module.Semantic.PrivateVariables = privateVariables;

        for (const std::string& friendName : module.Semantic.FriendModules)
        {
            for (const auto& [name, signature] : privateFunctions)
            {
                if (ModuleOfSymbol(name) == friendName)
                    module.Semantic.Functions.emplace(name, signature);
            }

            for (const auto& [name, type] : privateVariables)
            {
                if (ModuleOfSymbol(name) != friendName) continue;

                module.Semantic.Variables.emplace(name, type);
                if (privateConstVariables.contains(name))
                    module.Semantic.ConstVariables.insert(name);
                if (privateRestrictedBuffers.contains(name))
                    module.Semantic.RestrictedBuffers.insert(name);
            }
        }

        // Quem declara amigos tem de deixar os seus 'local' ligaveis no
        // objeto. A analise semantica continua a recusar o acesso a quem nao
        // seja amigo; isto so evita que o linker nao encontre o simbolo.
        if (!module.Semantic.FriendDeclarations.empty())
        {
            for (const auto& [name, signature] : privateFunctions)
            {
                (void)signature;
                if (ModuleOfSymbol(name) == module.Name)
                    module.Semantic.FriendLinkableSymbols.insert(name);
            }

            for (const auto& [name, type] : privateVariables)
            {
                (void)type;
                if (ModuleOfSymbol(name) == module.Name)
                    module.Semantic.FriendLinkableSymbols.insert(name);
            }
        }
    }
}

void CollectModuleExports(
    const Module& module,
    SemanticContext& projectInterface,
    std::unordered_map<std::string, std::string>& symbolOwner,
    Diagnostics& diagnostics
)
{
    for (const auto& [name, sig] : module.Semantic.Functions)
    {
        if (!sig.IsExported) continue;
        if (!projectInterface.Functions.emplace(name, sig).second)
        {
            diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, sig.Location,
                "Funcao '" + name + "' ja definida/exportada pelo modulo '" + symbolOwner[name] + "'.");
        }
        else symbolOwner[name] = module.Name;
    }

    for (const auto& name : module.Semantic.ExportedVariables)
    {
        auto varIt = module.Semantic.Variables.find(name);
        if (varIt == module.Semantic.Variables.end()) continue;
        if (!projectInterface.Variables.emplace(name, varIt->second).second)
        {
            diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, {},
                "Variavel '" + name + "' ja definida/exportada pelo modulo '" + symbolOwner[name] + "'.");
        }
        else
        {
            symbolOwner[name] = module.Name;
            if (module.Semantic.ConstVariables.contains(name)) projectInterface.ConstVariables.insert(name);
            if (module.Semantic.RestrictedBuffers.contains(name)) projectInterface.RestrictedBuffers.insert(name);
        }
    }

    for (const auto& [name, info] : module.Semantic.Imports)
    {
        auto [it, inserted] = projectInterface.Imports.emplace(name, info);
        if (!inserted && it->second.Symbol != info.Symbol)
        {
            diagnostics.Add(DiagnosticCode::E0202_RedeclaredSymbol, DiagnosticLevel::Error, {},
                "Import '" + name + "' com simbolo nativo diferente ja definido pelo modulo '" + symbolOwner[name] + "'.");
        }
        else if (inserted) symbolOwner[name] = module.Name;
    }
}

void DistributeExportsToModules(std::vector<Module>& modules, const SemanticContext& projectInterface)
{
    for (Module& module : modules)
    {
        for (const auto& [name, sig] : projectInterface.Functions)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.Functions.emplace(name, sig);
        }

        for (const auto& [name, type] : projectInterface.Variables)
        {
            if (!SymbolVisibleTo(module, name)) continue;

            if (module.Semantic.Variables.emplace(name, type).second)
            {
                if (projectInterface.ConstVariables.contains(name)) module.Semantic.ConstVariables.insert(name);
                if (projectInterface.RestrictedBuffers.contains(name)) module.Semantic.RestrictedBuffers.insert(name);
            }
        }

        for (const auto& [name, info] : projectInterface.Imports)
        {
            if (SymbolVisibleTo(module, name))
                module.Semantic.Imports.emplace(name, info);
        }
    }
}

bool AnalyzeProject(
    std::vector<Module>& modules,
    SemanticContext& projectInterface,
    Diagnostics& diagnostics,
    std::uint32_t pointerBits,
    bool requireEntryPoint
)
{
    ModuleDependencyGraph graph;
    ValidateModuleGraph(modules, graph, diagnostics);
    InitModuleSemantics(modules, graph, pointerBits);

    std::vector<std::unique_ptr<SemanticAnalyzer>> analyzers;
    analyzers.reserve(modules.size());

    // Estado de instanciacao partilhado por todos os modulos: uma chamada num
    // modulo pode obrigar o modulo dono do template a criar a instancia.
    TemplateAnalysisWorld templateWorld;

    for (Module& module : modules)
    {
        if (!module.Frontend.AST)
        {
            continue;
        }

        analyzers.push_back(std::make_unique<SemanticAnalyzer>(
            *module.Frontend.AST,
            module.Semantic,
            diagnostics,
            pointerBits,
            &module.Types));
        analyzers.back()->SetTemplateWorld(&templateWorld);
        templateWorld.Analyzers[module.Name] = analyzers.back().get();
    }

    for (auto& a : analyzers) a->RegisterTypeAliases();
    for (auto& a : analyzers) a->RegisterEnums();
    for (auto& a : analyzers) a->RegisterStructs();

    CollectTypesAndScopes(modules, projectInterface, diagnostics);
    DistributeTypesAndScopes(modules, projectInterface);
    ConfigureTypeVisibility(modules);

    for (auto& a : analyzers) a->RegisterDeclarations();
    ConfigureValueVisibility(modules);

    std::unordered_map<std::string, std::string> symbolOwner;
    for (const Module& module : modules)
        CollectModuleExports(module, projectInterface, symbolOwner, diagnostics);
    DistributeExportsToModules(modules, projectInterface);

    for (auto& a : analyzers) a->AnalyzeBodies();

    // Instancias cujo corpo ficou pendente (para nao reentrar na analise de um
    // corpo em curso) sao consumidas por rondas. Uma instancia pode chamar
    // outra funcao generica, que entra na fila seguinte.
    std::size_t rounds = 0;
    while (!templateWorld.Pending.empty())
    {
        if (++rounds > 4096)
        {
            diagnostics.Add(
                DiagnosticLevel::Error,
                {},
                "Template instantiation limit reached; check for recursive generic specialization."
            );
            break;
        }

        std::vector<TemplateInstantiationJob> pending =
            std::move(templateWorld.Pending);
        templateWorld.Pending.clear();

        for (TemplateInstantiationJob& job : pending)
        {
            if (job.Owner && job.Function)
            {
                job.Owner->AnalyzeTemplateInstance(
                    *job.Function, job.Substitutions, job.WidthSubstitutions);
            }
        }
    }

    for (const Module& module : modules) ModuleAnalyzer::ValidateModuleCalls(module.Semantic, diagnostics);
    if (requireEntryPoint)
    {
        ModuleAnalyzer::ValidateProjectSemantic(projectInterface, diagnostics);
    }

    return !diagnostics.HasErrors();
}

} // namespace ModuleAnalyzer

} // namespace Emux
