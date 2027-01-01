#include <Emux/Test/TestRunner.hpp>

#include <Emux/Compiler/CompilerDriver.hpp>
#include <Emux/Compiler/FrontendContext.hpp>
#include <Emux/CLI/FileReader.hpp>
#include <Emux/Compiler/Lexer/Lexer.hpp>
#include <Emux/Compiler/Preprocessor/Preprocessor.hpp>
#include <Emux/Compiler/Parser/Parser.hpp>
#include <Emux/Compiler/Semantic/ModuleAnalyzer.hpp>
#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>
#include <Emux/Compiler/Semantic/TypeAnalyzer.hpp>
#include <Emux/Compiler/DiagnosticCode.hpp>
#include <Emux/Core/Logger.hpp>

#include <nlohmann/json.hpp>

#include <iostream>
#include <fstream>
#include <sstream>
#include <chrono>
#include <thread>
#include <atomic>
#include <mutex>
#include <algorithm>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace Emux::Test
{

namespace
{

#ifdef _WIN32
struct ProcessOutput
{
    DWORD exitCode = 0;
    bool started = false;
    bool timedOut = false;
    std::string output;
};

ProcessOutput ExecProcess(const std::string& commandLine, DWORD timeoutMs = 15000, bool capture = false)
{
    ProcessOutput result;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags |= STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE hNul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE hReadPipe = NULL;
    HANDLE hWritePipe = NULL;
    if (capture)
    {
        if (CreatePipe(&hReadPipe, &hWritePipe, &sa, 0))
        {
            SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);
        }
    }

    BOOL inheritHandles = FALSE;
    if (hNul != INVALID_HANDLE_VALUE || hWritePipe != NULL)
    {
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdInput = hNul != INVALID_HANDLE_VALUE ? hNul : NULL;
        si.hStdOutput = hWritePipe != NULL ? hWritePipe : hNul;
        si.hStdError = hWritePipe != NULL ? hWritePipe : hNul;
        inheritHandles = TRUE;
    }

    std::vector<char> cmd(commandLine.begin(), commandLine.end());
    cmd.push_back('\0');

    if (!CreateProcessA(
        NULL,
        cmd.data(),
        NULL,
        NULL,
        inheritHandles,
        CREATE_NO_WINDOW,
        NULL,
        NULL,
        &si,
        &pi))
    {
        if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
        if (hReadPipe) CloseHandle(hReadPipe);
        if (hWritePipe) CloseHandle(hWritePipe);
        result.started = false;
        return result;
    }
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
    if (hWritePipe) CloseHandle(hWritePipe);

    result.started = true;
    if (hReadPipe)
    {
        char buf[512];
        DWORD readBytes = 0;
        while (ReadFile(hReadPipe, buf, sizeof(buf), &readBytes, NULL) && readBytes > 0)
        {
            result.output.append(buf, readBytes);
        }
        CloseHandle(hReadPipe);
    }
    DWORD waitResult = WaitForSingleObject(pi.hProcess, timeoutMs);
    if (waitResult == WAIT_TIMEOUT)
    {
        result.timedOut = true;
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 1000);
    }
    else
    {
        GetExitCodeProcess(pi.hProcess, &result.exitCode);
    }

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return result;
}
#endif

std::string Trim(std::string_view str)
{
    while (!str.empty() && (str.front() == ' ' || str.front() == '\t' || str.front() == '\r' || str.front() == '\n'))
        str.remove_prefix(1);
    while (!str.empty() && (str.back() == ' ' || str.back() == '\t' || str.back() == '\r' || str.back() == '\n'))
        str.remove_suffix(1);
    return std::string(str);
}

void AppendArchTokens(const std::string& spec, std::vector<Emux::Architecture>& out)
{
    std::istringstream iss(spec);
    std::string part;
    while (std::getline(iss, part, ','))
    {
        std::string tok = Trim(part);
        std::transform(tok.begin(), tok.end(), tok.begin(), ::tolower);
        if (tok.empty()) continue;

        const bool is64 = (tok == "x86_64" || tok == "x64" || tok == "64" || tok == "amd64");
        const bool is32 = (tok == "x86" || tok == "i386" || tok == "32");
        if (is64 && std::find(out.begin(), out.end(), Emux::Architecture::X86_64) == out.end())
            out.push_back(Emux::Architecture::X86_64);
        else if (is32 && std::find(out.begin(), out.end(), Emux::Architecture::X86) == out.end())
            out.push_back(Emux::Architecture::X86);
    }
}

} // namespace

TestRunner::TestRunner(Options options)
    : m_Options(std::move(options))
{
    if (m_Options.emuxPath.empty())
    {
        // Tenta localizar emux.exe no diretorio de execucao ou build
        if (fs::exists("build/release/emux.exe"))
            m_Options.emuxPath = fs::absolute("build/release/emux.exe");
        else if (fs::exists("build/emux.exe"))
            m_Options.emuxPath = fs::absolute("build/emux.exe");
        else if (fs::exists("emux.exe"))
            m_Options.emuxPath = fs::absolute("emux.exe");
        else if (fs::exists("build/debug/emux.exe"))
            m_Options.emuxPath = fs::absolute("build/debug/emux.exe");
    }
}

std::optional<TestDirective> TestRunner::ParseDirectives(const fs::path& file)
{
    std::ifstream stream(file);
    if (!stream.is_open())
        return std::nullopt;

    TestDirective directive;
    bool foundAny = false;

    std::string line;
    size_t lineCount = 0;
    while (std::getline(stream, line) && lineCount < 100)
    {
        ++lineCount;
        std::string trimmed = Trim(line);
        if (!trimmed.starts_with("//") && !trimmed.starts_with("#"))
            continue;

        // Procura marcas como "// test:" ou "// @test" ou "# test:"
        std::string content;
        if (trimmed.starts_with("// test:") || trimmed.starts_with("//test:"))
        {
            auto pos = trimmed.find(':');
            content = Trim(trimmed.substr(pos + 1));
        }
        else if (trimmed.starts_with("// @test"))
        {
            auto pos = trimmed.find("@test");
            content = Trim(trimmed.substr(pos + 5));
            if (!content.empty() && (content.front() == ':' || content.front() == ' '))
                content = Trim(content.substr(1));
        }
        else if (trimmed.starts_with("# test:") || trimmed.starts_with("#test:"))
        {
            auto pos = trimmed.find(':');
            content = Trim(trimmed.substr(pos + 1));
        }
        else
        {
            continue;
        }

        foundAny = true;

        std::istringstream iss(content);
        std::string token;
        while (iss >> token)
        {
            auto eqPos = token.find('=');
            if (eqPos == std::string::npos)
                eqPos = token.find(':');

            std::string key, val;
            if (eqPos != std::string::npos)
            {
                key = Trim(token.substr(0, eqPos));
                val = Trim(token.substr(eqPos + 1));
                if (val.empty())
                {
                    iss >> val;
                }
            }
            else
            {
                key = Trim(token);
                iss >> val;
            }

            if (val == "=")
            {
                iss >> val;
            }

            std::transform(key.begin(), key.end(), key.begin(), ::tolower);

            if (key == "exit")
            {
                directive.kind = ExpectationKind::ExitCode;
                try { directive.expectedExit = std::stoi(val); } catch (...) {}
            }
            else if (key == "error" || key == "errors" || key == "diagnostic" || key == "diag" || key == "code")
            {
                directive.kind = ExpectationKind::Diagnostic;
                std::istringstream valStream(val);
                std::string code;
                while (std::getline(valStream, code, ','))
                {
                    code = Trim(code);
                    if (!code.empty())
                        directive.expectedDiagnostics.push_back(code);
                }
            }
            else if (key == "trap" || key == "signal" || key == "fault")
            {
                directive.kind = ExpectationKind::Trap;
                std::string trapLower = val;
                std::transform(trapLower.begin(), trapLower.end(), trapLower.begin(), ::tolower);
                if (trapLower == "sigsegv" || trapLower == "segv" || trapLower == "access_violation" || trapLower == "139")
                {
                    directive.expectedTrap = ExpectedTrap::TrapSIGSEGV;
                }
                else
                {
                    directive.expectedTrap = ExpectedTrap::TrapUD2;
                }
            }
            else if (key == "arch")
            {
                directive.archSpecified = true;
                directive.archs.clear();
                AppendArchTokens(val, directive.archs);
                if (directive.archs.empty())
                    directive.archs.push_back(Emux::Architecture::X86_64);
            }
            else if (key == "opt")
            {
                directive.optLevels.clear();
                if (val.find('0') != std::string::npos) directive.optLevels.push_back(0);
                if (val.find('1') != std::string::npos) directive.optLevels.push_back(1);
                if (val.find('2') != std::string::npos) directive.optLevels.push_back(2);
                if (directive.optLevels.empty()) directive.optLevels.push_back(0);
            }
            else if (key == "export")
            {
                directive.requiredExport = val;
            }
        }
    }

    if (!foundAny)
        return std::nullopt;

    return directive;
}

std::vector<TestItem> TestRunner::DiscoverTests()
{
    std::vector<TestItem> items;

    fs::path target = m_Options.targetPath;
    if (target.empty())
    {
        if (fs::exists("tests/suite.json"))
            target = "tests/suite.json";
        else if (fs::exists("tests/cases"))
            target = "tests/cases";
        else
            target = ".";
    }

    // Um diretorio com suite.json descreve os testes (saida esperada, erros,
    // otimizacoes) melhor do que a varredura dos .emx: os casos de erro de
    // compilacao so podem ser distinguidos pela suite.
    if (fs::is_directory(target))
    {
        const fs::path suite = target / "suite.json";
        if (fs::is_regular_file(suite))
        {
            target = suite;
        }
    }

    // Se apontar para um suite.json
    if (fs::is_regular_file(target) && target.extension() == ".json")
    {
        std::ifstream file(target);
        if (file.is_open())
        {
            try
            {
                const auto json = nlohmann::json::parse(file);
                if (json.contains("tests") && json.at("tests").is_array())
                {
                    for (const auto& item : json.at("tests"))
                    {
                        std::string name = item.value("name", "");
                        std::string pathStr = item.value("path", "");
                        if (pathStr.empty() && item.contains("config"))
                        {
                            pathStr = item.value("config", "");
                        }
                        fs::path testPath = (target.parent_path() / pathStr).lexically_normal();
                        if (name.empty())
                            name = testPath.stem().string();

                        TestDirective dir;
                        if (item.contains("error") || item.contains("errors") || item.contains("diagnostic"))
                        {
                            dir.kind = ExpectationKind::Diagnostic;
                            const auto& errVal = item.contains("errors") ? item["errors"] : (item.contains("error") ? item["error"] : item["diagnostic"]);
                            if (errVal.is_array())
                            {
                                for (const auto& codeItem : errVal)
                                    dir.expectedDiagnostics.push_back(codeItem.get<std::string>());
                            }
                            else if (errVal.is_string())
                            {
                                std::istringstream valStream(errVal.get<std::string>());
                                std::string code;
                                while (std::getline(valStream, code, ','))
                                {
                                    code = Trim(code);
                                    if (!code.empty())
                                        dir.expectedDiagnostics.push_back(code);
                                }
                            }
                        }
                        else if (item.contains("trap"))
                        {
                            dir.kind = ExpectationKind::Trap;
                            std::string t = item.at("trap").get<std::string>();
                            std::transform(t.begin(), t.end(), t.begin(), ::tolower);
                            if (t == "sigsegv" || t == "segv")
                                dir.expectedTrap = ExpectedTrap::TrapSIGSEGV;
                            else
                                dir.expectedTrap = ExpectedTrap::TrapUD2;
                        }
                        else if (item.value("build", false) ||
                                 (item.contains("kind") && item.at("kind").is_string() &&
                                  item.at("kind").get<std::string>() == "build"))
                        {
                            // Projeto sem executavel (ex.: biblioteca estatica):
                            // valida apenas a compilacao e a geracao do artefacto.
                            dir.kind = ExpectationKind::Build;
                        }
                        else
                        {
                            dir.kind = ExpectationKind::ExitCode;
                            dir.expectedExit = item.value("exit", 0);
                        }

                        if (item.contains("messages") && item.at("messages").is_array())
                        {
                            for (const auto& msgItem : item.at("messages"))
                                dir.expectedMessages.push_back(msgItem.get<std::string>());
                        }
                        else if (item.contains("message") && item.at("message").is_string())
                        {
                            dir.expectedMessages.push_back(item.at("message").get<std::string>());
                        }

                        if (item.contains("arch"))
                        {
                            dir.archSpecified = true;
                            dir.archs.clear();
                            const auto& archVal = item.at("arch");
                            if (archVal.is_string())
                            {
                                AppendArchTokens(archVal.get<std::string>(), dir.archs);
                            }
                            else if (archVal.is_array())
                            {
                                for (const auto& a : archVal)
                                    if (a.is_string())
                                        AppendArchTokens(a.get<std::string>(), dir.archs);
                            }
                            if (dir.archs.empty())
                                dir.archs.push_back(Emux::Architecture::X86_64);
                        }

                        if (item.contains("opt"))
                        {
                            dir.optLevels.clear();
                            const auto& optVal = item.at("opt");
                            if (optVal.is_number())
                                dir.optLevels.push_back(optVal.get<unsigned>());
                            else if (optVal.is_array())
                            {
                                for (const auto& level : optVal)
                                    if (level.is_number())
                                        dir.optLevels.push_back(level.get<unsigned>());
                            }
                            if (dir.optLevels.empty())
                                dir.optLevels.push_back(0);
                        }

                        if (item.contains("targets") || item.contains("target"))
                        {
                            dir.targets.clear();
                            const auto& tVal = item.contains("targets") ? item.at("targets") : item.at("target");
                            auto addTarget = [&](const std::string& s)
                            {
                                if (auto parsed = Emux::TargetFormatFromString(s))
                                {
                                    if (std::find(dir.targets.begin(), dir.targets.end(), *parsed) == dir.targets.end())
                                        dir.targets.push_back(*parsed);
                                }
                            };
                            if (tVal.is_string()) addTarget(tVal.get<std::string>());
                            else if (tVal.is_array())
                            {
                                for (const auto& t : tVal)
                                    if (t.is_string()) addTarget(t.get<std::string>());
                            }
                            if (dir.targets.empty())
                            {
                                dir.targets = { Emux::TargetFormat::Pe, Emux::TargetFormat::Elf };
                            }
                        }

                        items.push_back({ name, testPath, dir });
                    }
                }
            }
            catch (...) {}
        }
        return ExpandMatrix(std::move(items));
    }

    // Se apontar para um unico arquivo .emx
    if (fs::is_regular_file(target) && target.extension() == ".emx")
    {
        auto dir = ParseDirectives(target);
        TestDirective directive = dir.value_or(TestDirective{});
        items.push_back({ target.stem().string(), fs::absolute(target), directive });
        return ExpandMatrix(std::move(items));
    }

    // Se for um diretorio, escaneia arquivos .emx
    if (fs::is_directory(target))
    {
        for (const auto& entry : fs::recursive_directory_iterator(target))
        {
            if (entry.is_regular_file() && entry.path().extension() == ".emx")
            {
                std::string name = entry.path().stem().string();

                auto dir = ParseDirectives(entry.path());
                TestDirective directive = dir.value_or(TestDirective{});
                items.push_back({ name, fs::absolute(entry.path()), directive });
            }
        }
    }

    return ExpandMatrix(std::move(items));
}

std::vector<TestItem> TestRunner::ExpandMatrix(std::vector<TestItem> items)
{
    std::vector<TestItem> expanded;
    expanded.reserve(items.size());

    for (auto item : items)
    {
        // Testes de diagnostico nao geram binario: o nivel de otimizacao
        // nao se aplica.
        if (item.directive.kind == ExpectationKind::Diagnostic)
        {
            if (m_Options.arch && !item.directive.archSpecified)
                item.directive.archs = { *m_Options.arch };
            if (m_Options.filter.empty() || item.name.find(m_Options.filter) != std::string::npos)
                expanded.push_back(item);
            continue;
        }

        if (!item.directive.targets.empty() &&
            std::find(item.directive.targets.begin(), item.directive.targets.end(), m_Options.target) ==
                item.directive.targets.end())
        {
            continue;
        }

        // Uma arquitetura selecionada na CLI (--target) aplica-se aos testes
        // que nao declaram arquitetura explicita.
        const auto archs = (m_Options.arch && !item.directive.archSpecified)
            ? std::vector<Emux::Architecture>{ *m_Options.arch }
            : (item.directive.archs.empty()
                ? std::vector<Emux::Architecture>{ Emux::Architecture::X86_64 }
                : item.directive.archs);
        const auto opts = item.directive.optLevels.empty()
            ? std::vector<unsigned>{ 0 }
            : item.directive.optLevels;

        for (const auto arch : archs)
        {
            if (m_Options.arch && *m_Options.arch != arch) continue;
            for (const auto opt : opts)
            {
                TestItem run = item;
                run.directive.archs = { arch };
                run.directive.optLevels = { opt };

                // Nomes estaveis: O0 mantem o nome base e O1/O2 ganham sufixo,
                // como as entradas antigas do suite.json.
                if (archs.size() > 1)
                    run.name += arch == Emux::Architecture::X86 ? "_x86" : "_x64";
                if (opt != 0)
                    run.name += "_O" + std::to_string(opt);

                if (!m_Options.filter.empty() && run.name.find(m_Options.filter) == std::string::npos)
                    continue;

                expanded.push_back(std::move(run));
            }
        }
    }

    return expanded;
}

TestResult TestRunner::RunDiagnosticTest(const TestItem& item)
{
    TestResult result;
    result.name = item.name;

    auto start = std::chrono::high_resolution_clock::now();

    try
    {
        const Emux::Architecture arch = item.directive.archs.empty()
            ? Emux::Architecture::X86_64
            : item.directive.archs.front();
        const unsigned ptrBits = PointerBits(arch);

        std::vector<Module> modules(1);
        Module& mod = modules[0];
        mod.Path = item.path;
        mod.Key = item.path.string();
        mod.Name = item.path.stem().string();
        FrontendContext& context = mod.Frontend;
        context.Project.arch = arch;
        context.Project.include = CompilerDriver::DefaultIncludeDirectories(
            item.path.parent_path(),
            m_Options.emuxPath
        );
        SourceFile file = FileReader::Read(item.path);
        const std::string sourceKey = file.GetName();
        context.Sources[sourceKey] = std::move(file);

        Lexer lexer(context, context.Sources[sourceKey]);
        lexer.Tokenize();

        if (!context.Diagnostics.HasErrors())
        {
            Preprocessor preprocessor(context);
            preprocessor.Process();
        }

        if (!context.Diagnostics.HasErrors())
        {
            Parser parser(context);
            parser.Parse();
        }

        if (!context.Diagnostics.HasErrors() && context.AST)
        {
            // Espelha a pipeline real: TypeAnalyzer(1) e SemanticAnalyzer(1)
            // correm antes da semantica que resolve tipos.
            TypeAnalyzer::AnalyzeAll(modules, ptrBits);
            SemanticAnalyzer::AnalyzeStructure(modules, context.Diagnostics);

            if (!context.Diagnostics.HasErrors())
            {
                SemanticContext projectInterface;
                ModuleAnalyzer::AnalyzeProject(modules, projectInterface, context.Diagnostics, ptrBits);
            }
        }

        bool passed = false;
        if (item.directive.expectedDiagnostics.empty() ||
            (item.directive.expectedDiagnostics.size() == 1 &&
             (item.directive.expectedDiagnostics[0] == "any" || item.directive.expectedDiagnostics[0] == "error")))
        {
            passed = context.Diagnostics.HasErrors();
            if (passed)
                result.message = "Compilation error reported as expected";
            else
                result.message = "Expected compilation error, but compilation succeeded";
        }
        else
        {
            std::vector<std::string> missingCodes;
            for (const auto& code : item.directive.expectedDiagnostics)
            {
                if (!context.Diagnostics.HasCode(code))
                    missingCodes.push_back(code);
            }

            if (missingCodes.empty())
            {
                passed = true;
                std::string codesStr;
                for (size_t i = 0; i < item.directive.expectedDiagnostics.size(); ++i)
                {
                    if (i > 0) codesStr += ", ";
                    codesStr += item.directive.expectedDiagnostics[i];
                }
                result.message = "Diagnostic [" + codesStr + "] correctly reported";
            }
            else
            {
                passed = false;
                std::string actualCodes;
                for (auto c : context.Diagnostics.GetCodes())
                {
                    if (!actualCodes.empty()) actualCodes += ", ";
                    actualCodes += DiagnosticCodeToString(c);
                }
                if (actualCodes.empty())
                    actualCodes = "none (compilation succeeded without errors)";

                std::string missingStr;
                for (size_t i = 0; i < missingCodes.size(); ++i)
                {
                    if (i > 0) missingStr += ", ";
                    missingStr += missingCodes[i];
                }

                result.message = "Missing expected diagnostic(s): [" + missingStr +
                                 "], got: [" + actualCodes + "]";
            }
        }
        if (passed && !item.directive.expectedMessages.empty())
        {
            std::vector<std::string> missingMessages;
            for (const auto& expected : item.directive.expectedMessages)
            {
                bool found = false;
                for (const auto& diag : context.Diagnostics.All())
                {
                    if (diag.message.find(expected) != std::string::npos)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                    missingMessages.push_back(expected);
            }

            if (!missingMessages.empty())
            {
                passed = false;
                result.message = "Missing expected diagnostic message(s):";
                for (const auto& missing : missingMessages)
                    result.message += "\n    - " + missing;
                result.message += "\n  actual diagnostics:";
                for (const auto& diag : context.Diagnostics.All())
                {
                    if (diag.level == DiagnosticLevel::Error || diag.level == DiagnosticLevel::Fatal)
                        result.message += "\n    - " + diag.message;
                }
            }
        }

        result.passed = passed;
    }
    catch (const std::exception& ex)
    {
        result.passed = false;
        result.message = std::string("Exception during analysis: ") + ex.what();
    }

    auto end = std::chrono::high_resolution_clock::now();
    result.durationMs = std::chrono::duration<double, std::milli>(end - start).count();
    return result;
}

TestResult TestRunner::RunBuildTest(const TestItem& item, Emux::Architecture arch, unsigned opt)
{
    TestResult result;
    result.name = item.name;

    auto start = std::chrono::high_resolution_clock::now();

    fs::path outDir = "tests/out";
    fs::create_directories(outDir);

    static std::atomic<uint64_t> s_BuildCounter{0};
    uint64_t id = ++s_BuildCounter;
    fs::path outPath = outDir / ("_b_" + std::to_string(id) + "_" + item.name);

    CompilerDriverOptions driverOpts;
    driverOpts.arch = arch;
    driverOpts.optLevel = opt;
    driverOpts.linker = m_Options.linker;
    driverOpts.generator = m_Options.generator;
    driverOpts.target = m_Options.target;
    driverOpts.output = outPath;
    driverOpts.executablePath = m_Options.emuxPath;
    driverOpts.runtimeCacheDir = outDir / ".runtime";
    driverOpts.forceRebuild = true;
    driverOpts.quiet = true;

    CompilerDriver driver(driverOpts);
    Diagnostics compileDiags;
    bool compileSuccess = false;

    if (item.path.filename() == "project.toml" || item.path.extension() == ".toml")
    {
        std::string loadError;
        auto loaded = Config::Load(item.path, loadError);
        if (!loaded)
        {
            result.passed = false;
            result.message = "Could not load project config: " + item.path.string() +
                (loadError.empty() ? std::string() : " (" + loadError + ")");
            auto end = std::chrono::high_resolution_clock::now();
            result.durationMs = std::chrono::duration<double, std::milli>(end - start).count();
            return result;
        }
        Config::Project project = *loaded;
        project.arch = arch;
        project.opt = opt;
        project.linker = m_Options.linker;
        project.generator = m_Options.generator;
        project.target = m_Options.target;
        project.output = outPath;

        std::unordered_set<std::string> visited;
        visited.insert(fs::absolute(item.path).lexically_normal().string());
        std::string depError;
        if (!CompilerDriver::ResolveProjectDependencies(project, visited, depError))
        {
            result.passed = false;
            result.message = "Project dependency error: " + depError;
            auto end = std::chrono::high_resolution_clock::now();
            result.durationMs = std::chrono::duration<double, std::milli>(end - start).count();
            return result;
        }

        compileSuccess = driver.CompileProject(project, compileDiags);

        // Projetos podem falhar por configuracao invalida (ex.: tipos
        // 'dynamic'/'interface' recusados). Nesse caso o teste de diagnostico
        // verifica os codigos e mensagens esperados, sem artefacto.
        if (item.directive.kind == ExpectationKind::Diagnostic)
        {
            std::vector<std::string> missingCodes;
            for (const auto& code : item.directive.expectedDiagnostics)
            {
                if (!compileDiags.HasCode(code)) missingCodes.push_back(code);
            }

            std::vector<std::string> missingMessages;
            for (const auto& expected : item.directive.expectedMessages)
            {
                bool found = false;
                for (const auto& diag : compileDiags.All())
                {
                    if (diag.message.find(expected) != std::string::npos)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found) missingMessages.push_back(expected);
            }

            if (!compileSuccess && compileDiags.HasErrors() &&
                missingCodes.empty() && missingMessages.empty())
            {
                result.passed = true;
                result.message = "Expected project configuration error reported";
            }
            else
            {
                result.passed = false;
                result.message = "Expected a project configuration error";
                if (compileSuccess || !compileDiags.HasErrors())
                {
                    result.message += " (configuration was accepted)";
                }
                for (const auto& missing : missingMessages)
                    result.message += "\n    - missing message: " + missing;
                for (const auto& missing : missingCodes)
                    result.message += "\n    - missing diagnostic: " + missing;
            }

            auto end = std::chrono::high_resolution_clock::now();
            result.durationMs = std::chrono::duration<double, std::milli>(end - start).count();
            return result;
        }

        // Projetos estaticos produzem <base>.a; executaveis PE produzem <base>.exe;
        // executaveis ELF usam o caminho de saida tal como pedido.
        fs::path artifact = outPath;
        artifact.replace_extension();
        if (project.type == "static")
        {
            artifact += ".a";
        }
        else if (project.target != TargetFormat::Elf)
        {
            artifact += ".exe";
        }
        const std::string artifactName = artifact.filename().string();

        std::error_code ec;
        const bool artifactExists = fs::exists(artifact, ec);
        fs::path cacheBase = artifact;
        cacheBase.replace_extension();
        fs::remove(artifact, ec);
        fs::remove_all(cacheBase.string() + ".emux", ec);
        fs::remove(cacheBase.string() + ".exir", ec);

        if (!compileSuccess || compileDiags.HasErrors())
        {
            result.passed = false;
            std::string err;
            for (const auto& diag : compileDiags.All())
            {
                if (diag.level == DiagnosticLevel::Error || diag.level == DiagnosticLevel::Fatal)
                {
                    err = diag.message;
                    break;
                }
            }
            if (err.empty()) err = "Compilation failed";
            result.message = "Build failed: " + err;
        }
        else if (!artifactExists)
        {
            result.passed = false;
            result.message = "Build succeeded but artifact '" + artifactName + "' was not produced";
        }
        else
        {
            result.passed = true;
            result.message = "Built " + artifactName;
        }
    }
    else
    {
        compileSuccess = driver.CompileFile(item.path, outPath, compileDiags);
        result.passed = compileSuccess && !compileDiags.HasErrors();
        result.message = result.passed ? "Build succeeded" : "Build failed";
    }

    auto end = std::chrono::high_resolution_clock::now();
    result.durationMs = std::chrono::duration<double, std::milli>(end - start).count();
    return result;
}

// Extrai apenas a parte de compilacao de RunBuildTest/RunExecutionTest.
// Devolve um CompiledTest com compileOk, artifactPath, compileError e
// compileDurationMs. Nao limpa o artefacto: ele e' necessário para a fase 2
// (execucao) nos testes de ExitCode/Trap.
CompiledTest TestRunner::CompileTest(const TestItem& item)
{
    CompiledTest compiled;
    compiled.item = item;
    compiled.arch = item.directive.archs.empty()
        ? Emux::Architecture::X86_64
        : item.directive.archs.front();
    compiled.opt = item.directive.optLevels.empty() ? 0u : item.directive.optLevels.front();
    compiled.kind = item.directive.kind;

    auto start = std::chrono::high_resolution_clock::now();

    fs::path outDir = "tests/out";
    fs::create_directories(outDir);

    static std::atomic<uint64_t> s_Counter{0};
    uint64_t id = ++s_Counter;

    fs::path outPath = outDir / ("_t_" + std::to_string(id) + "_" + item.name +
        (m_Options.target == Emux::TargetFormat::Elf ? ".out" : ".exe"));

    CompilerDriverOptions driverOpts;
    driverOpts.arch = compiled.arch;
    driverOpts.optLevel = compiled.opt;
    driverOpts.linker = m_Options.linker;
    driverOpts.generator = m_Options.generator;
    driverOpts.target = m_Options.target;
    driverOpts.output = outPath;
    driverOpts.executablePath = m_Options.emuxPath;
    driverOpts.runtimeCacheDir = outDir / ".runtime";
    driverOpts.forceRebuild = true;
    driverOpts.quiet = true;

    CompilerDriver driver(driverOpts);
    Diagnostics compileDiags;
    bool compileSuccess = false;

    if (item.path.filename() == "project.toml" || item.path.extension() == ".toml")
    {
        std::string loadError;
        auto loaded = Config::Load(item.path, loadError);
        if (!loaded)
        {
            compiled.compileOk = false;
            compiled.compileError = "Could not load project config: " + item.path.string() +
                (loadError.empty() ? std::string() : " (" + loadError + ")");
            auto end = std::chrono::high_resolution_clock::now();
            compiled.compileDurationMs = std::chrono::duration<double, std::milli>(end - start).count();
            return compiled;
        }
        Config::Project project = *loaded;
        project.arch = compiled.arch;
        project.opt = compiled.opt;
        project.linker = m_Options.linker;
        project.generator = m_Options.generator;
        project.target = m_Options.target;
        project.output = outPath;

        std::unordered_set<std::string> visited;
        visited.insert(fs::absolute(item.path).lexically_normal().string());
        std::string depError;
        if (!CompilerDriver::ResolveProjectDependencies(project, visited, depError))
        {
            compiled.compileOk = false;
            compiled.compileError = "Project dependency error: " + depError;
            auto end = std::chrono::high_resolution_clock::now();
            compiled.compileDurationMs = std::chrono::duration<double, std::milli>(end - start).count();
            return compiled;
        }

        compileSuccess = driver.CompileProject(project, compileDiags);

        // Para testes de Build, o artefacto real pode ter extensao .a ou .exe
        // diferente do outPath bruto (projetos staticos/PE).
        if (compiled.kind == ExpectationKind::Build)
        {
            fs::path artifact = outPath;
            artifact.replace_extension();
            if (project.type == "static")
            {
                artifact += ".a";
            }
            else if (project.target != TargetFormat::Elf)
            {
                artifact += ".exe";
            }
            compiled.artifactPath = artifact;
        }
        else
        {
            compiled.artifactPath = outPath;
        }
    }
    else
    {
        compileSuccess = driver.CompileFile(item.path, outPath, compileDiags);
        compiled.artifactPath = outPath;
    }

    compiled.compileOk = compileSuccess && !compileDiags.HasErrors();

    if (!compiled.compileOk)
    {
        std::string err;
        for (const auto& diag : compileDiags.All())
        {
            if (diag.level == DiagnosticLevel::Error || diag.level == DiagnosticLevel::Fatal)
            {
                err = diag.message;
                break;
            }
        }
        if (err.empty()) err = "Compilation failed";
        compiled.compileError = err;
    }

    auto end = std::chrono::high_resolution_clock::now();
    compiled.compileDurationMs = std::chrono::duration<double, std::milli>(end - start).count();
    return compiled;
}

TestResult TestRunner::RunExecutionTest(const TestItem& item, Emux::Architecture arch, unsigned opt)
{
    // Compatibilidade: compila e executa em um unico passo, reusando
    // CompileTest + ExecuteTest. Mede o tempo total (compilacao + execucao).
    CompiledTest compiled = CompileTest(item);
    if (!compiled.compileOk)
    {
        TestResult result;
        result.name = item.name;
        result.passed = false;
        result.message = "Compilation failed: " + compiled.compileError;
        result.durationMs = compiled.compileDurationMs;
        return result;
    }
    TestResult res = ExecuteTest(item, arch, opt, compiled.artifactPath);
    res.durationMs += compiled.compileDurationMs;
    return res;
}

// Extrai apenas a parte de execucao de RunExecutionTest.
// Recebe um artefacto ja compilado (artifactPath) e o executa com timeout
// adequado (60s para trap, 10s para exit code). Limpa ficheiros temporarios
// apos a execucao.
TestResult TestRunner::ExecuteTest(const TestItem& item, Emux::Architecture arch, unsigned opt,
                                   const std::filesystem::path& artifactPath)
{
    (void)arch;
    (void)opt;

    TestResult result;
    result.name = item.name;

    auto start = std::chrono::high_resolution_clock::now();

#ifdef _WIN32
    std::string execCmd;
    if (m_Options.useWsl)
    {
        execCmd = "wsl ";
        if (!m_Options.wslDistro.empty())
        {
            if (m_Options.wslDistro.find(' ') != std::string::npos)
                execCmd += "-d \"" + m_Options.wslDistro + "\" ";
            else
                execCmd += "-d " + m_Options.wslDistro + " ";
        }
        const std::string linuxPath = "./" + artifactPath.generic_string();
        if (linuxPath.find(' ') != std::string::npos)
            execCmd += "-- \"" + linuxPath + "\"";
        else
            execCmd += "-- " + linuxPath;
    }
    else
    {
        execCmd = "\"" + artifactPath.string() + "\"";
    }

    // Testes de trap podem demorar mais para executar (execucao isolada na
    // fase 2, sem competencia de compilacao paralela).
    DWORD execTimeoutMs = (item.directive.kind == ExpectationKind::Trap)
        ? 60000u
        : 10000u;

    ProcessOutput runProc = ExecProcess(execCmd, execTimeoutMs, m_Options.useWsl);

    // Remove executavel temporario e artefactos do driver (o cache .emux e o
    // .exir usam o caminho sem extensao, nao o nome do .exe).
    std::error_code ec;
    fs::path artifactBase = artifactPath;
    artifactBase.replace_extension();
    fs::remove(artifactPath, ec);
    fs::remove(artifactBase.string() + ".exir", ec);
    fs::remove_all(artifactBase.string() + ".emux", ec);

    if (runProc.timedOut)
    {
        result.passed = false;
        result.message = "Execution timed out";
    }
    else if (item.directive.kind == ExpectationKind::Trap)
    {
        if (item.directive.expectedTrap == ExpectedTrap::TrapUD2)
        {
            // STATUS_ILLEGAL_INSTRUCTION = 0xC000001D, bash = 132, wsl direct SIGILL = 4
            bool isUD2 = (runProc.exitCode == 0xC000001Du) || (runProc.exitCode == 132u) ||
                         (m_Options.useWsl && runProc.exitCode == 4u);
            if (isUD2)
            {
                result.passed = true;
                result.message = "Trap UD2 / Illegal Instruction triggered as expected";
            }
            else
            {
                result.passed = false;
                result.message = "Expected trap UD2 (0xC000001D / 132), but got exit code " +
                                 std::to_string(runProc.exitCode);
            }
        }
        else if (item.directive.expectedTrap == ExpectedTrap::TrapSIGSEGV)
        {
            // STATUS_ACCESS_VIOLATION = 0xC0000005, bash = 139, wsl direct SIGSEGV = 11
            bool isSegv = (runProc.exitCode == 0xC0000005u) || (runProc.exitCode == 139u) ||
                          (m_Options.useWsl && runProc.exitCode == 11u);
            if (isSegv)
            {
                result.passed = true;
                result.message = "Trap SIGSEGV / Access Violation triggered as expected";
            }
            else
            {
                result.passed = false;
                result.message = "Expected trap SIGSEGV (0xC0000005 / 139), but got exit code " +
                                 std::to_string(runProc.exitCode);
            }
        }
    }
    else
    {
        // ExpectationKind::ExitCode
        bool matches = (runProc.exitCode == (DWORD)item.directive.expectedExit) ||
                       (item.directive.expectedExit >= 0 && item.directive.expectedExit <= 255 &&
                        (runProc.exitCode & 0xFF) == (DWORD)item.directive.expectedExit);
        if (matches)
        {
            result.passed = true;
            result.message = "Exit code " + std::to_string(runProc.exitCode);
        }
        else
        {
            result.passed = false;
            result.message = "Expected exit " + std::to_string(item.directive.expectedExit) +
                             ", but got " + std::to_string(runProc.exitCode);
            if (!runProc.output.empty())
            {
                result.message += " (" + Trim(runProc.output) + ")";
            }
        }
    }
#else
    result.passed = false;
    result.message = "Execution runner only implemented for Windows host";
#endif

    auto end = std::chrono::high_resolution_clock::now();
    result.durationMs = std::chrono::duration<double, std::milli>(end - start).count();
    return result;
}

// Fase 1 (paralela): compila testes que geram binario (Build, ExitCode, Trap)
// e analisa testes de Diagnostico, usando `jobs` threads. Guarda CompiledTest
// para a fase 2 nos testes de ExitCode/Trap que compilarem com sucesso.
int TestRunner::RunPhase1ParallelCompile(const std::vector<TestItem>& tests,
                                         std::vector<TestResult>& diagResults,
                                         std::vector<CompiledTest>& compiled,
                                         std::vector<TestResult>& buildResults)
{
    unsigned jobs = m_Options.jobs > 0 ? m_Options.jobs : std::thread::hardware_concurrency();
    if (jobs == 0) jobs = 4;

    std::atomic<size_t> nextIndex{0};
    std::mutex resultMutex;

    auto worker = [&]()
    {
        while (true)
        {
            size_t idx = nextIndex.fetch_add(1);
            if (idx >= tests.size())
                break;

            const auto& testItem = tests[idx];

            if (testItem.directive.kind == ExpectationKind::Diagnostic)
            {
                // Testes de diagnostico de projeto (.toml) sao validados pelo
                // pipeline de build; testes .emx sao analisados in-process.
                TestResult res;
                if (testItem.path.extension() == ".toml")
                {
                    const Emux::Architecture arch = testItem.directive.archs.empty()
                        ? Emux::Architecture::X86_64 : testItem.directive.archs.front();
                    const unsigned opt = testItem.directive.optLevels.empty() ? 0u : testItem.directive.optLevels.front();
                    res = RunBuildTest(testItem, arch, opt);
                }
                else
                {
                    res = RunDiagnosticTest(testItem);
                }
                std::lock_guard<std::mutex> lock(resultMutex);
                diagResults.push_back(res);
            }
            else if (testItem.directive.kind == ExpectationKind::Build)
            {
                CompiledTest ct = CompileTest(testItem);
                TestResult res;
                res.name = testItem.name;
                res.durationMs = ct.compileDurationMs;
                if (ct.compileOk)
                {
                    std::error_code ec;
                    if (fs::exists(ct.artifactPath, ec))
                    {
                        res.passed = true;
                        res.message = "Built " + ct.artifactPath.filename().string();
                    }
                    else
                    {
                        res.passed = false;
                        res.message = "Build succeeded but artifact '" +
                                      ct.artifactPath.filename().string() + "' was not produced";
                    }
                }
                else
                {
                    res.passed = false;
                    res.message = "Build failed: " + ct.compileError;
                }
                std::lock_guard<std::mutex> lock(resultMutex);
                buildResults.push_back(res);
            }
            else // ExpectationKind::ExitCode ou ExpectationKind::Trap
            {
                CompiledTest ct = CompileTest(testItem);
                if (ct.compileOk)
                {
                    std::lock_guard<std::mutex> lock(resultMutex);
                    compiled.push_back(ct);
                }
                else
                {
                    TestResult res;
                    res.name = testItem.name;
                    res.passed = false;
                    res.message = "Compilation failed: " + ct.compileError;
                    res.durationMs = ct.compileDurationMs;
                    std::lock_guard<std::mutex> lock(resultMutex);
                    buildResults.push_back(res); // falha de compilacao na fase 1
                }
            }
        }
    };

    std::vector<std::thread> threads;
    for (unsigned i = 0; i < jobs; ++i)
    {
        threads.emplace_back(worker);
    }
    for (auto& t : threads)
    {
        if (t.joinable())
            t.join();
    }

    return 0;
}

// Fase 2 (sequencial): executa cada CompiledTest um por um (1 thread efetiva),
// evitando que testes de trap excedam o timeout sob carga de paralelismo.
int TestRunner::RunPhase2SequentialExecute(const std::vector<CompiledTest>& compiled,
                                           std::vector<TestResult>& execResults)
{
    for (const auto& ct : compiled)
    {
        TestResult res = ExecuteTest(ct.item, ct.arch, ct.opt, ct.artifactPath);
        execResults.push_back(res);
    }
    return 0;
}

TestResult TestRunner::RunSingleTest(const TestItem& item)
{
    if (item.directive.kind == ExpectationKind::Diagnostic)
    {
        // Erros de configuracao de projeto (project.toml) sao validados pelo
        // pipeline de build, nao pela analise de um ficheiro .emx isolado.
        if (item.path.extension() == ".toml")
        {
            return RunBuildTest(item, Emux::Architecture::X86_64, 0);
        }
        return RunDiagnosticTest(item);
    }

    Emux::Architecture arch = item.directive.archs.empty() ? Emux::Architecture::X86_64 : item.directive.archs.front();
    unsigned opt = item.directive.optLevels.empty() ? 0 : item.directive.optLevels.front();

    if (item.directive.kind == ExpectationKind::Build)
    {
        return RunBuildTest(item, arch, opt);
    }

    return RunExecutionTest(item, arch, opt);
}

int TestRunner::Run()
{
    // O runner compila in-process: sem silenciar, cada modulo despeja o
    // ruido normal do compilador entre os resultados dos testes.
    const bool previousQuiet = Logger::IsQuiet();
    Logger::SetQuiet(true);

    std::cout << "=== Emux Integrated Test Runner ===\n";

    auto tests = DiscoverTests();
    if (tests.empty())
    {
        std::cout << "[WARN] No tests discovered matching criteria.\n";
        return 0;
    }

    std::cout << "Discovered " << tests.size() << " test(s).\n\n";

    // Pre-aquece o runtime numerico x64 uma unica vez em cache partilhada,
    // evitando recompilar o mesmo C com gcc em cada teste de execucao.
    bool needsX64Runtime = false;
    (void)needsX64Runtime;
    for (const auto& t : tests)
    {
        if (t.directive.kind != ExpectationKind::Diagnostic)
        {
            const Emux::Architecture a = t.directive.archs.empty()
                ? Emux::Architecture::X86_64
                : t.directive.archs.front();
            if (a == Emux::Architecture::X86_64)
            {
                needsX64Runtime = true;
                break;
            }
        }
    }

    auto startTime = std::chrono::high_resolution_clock::now();

    // Fase 1 (paralela, `jobs` workers): compilacao de testes que geram
    // binario (Build, ExitCode, Trap) e analise de testes de Diagnostico.
    std::vector<TestResult> diagResults;
    std::vector<TestResult> buildResults;
    std::vector<CompiledTest> compiled;

    RunPhase1ParallelCompile(tests, diagResults, compiled, buildResults);

    // Fase 2 (sequencial, 1 thread): execucao dos artefactos compilados um
    // por um, com timeout adequado (60s trap / 10s exit code).
    std::vector<TestResult> execResults;
    RunPhase2SequentialExecute(compiled, execResults);

    // Agrega todos os resultados (diagnostico, build, execucao).
    std::vector<TestResult> allResults;
    allResults.reserve(diagResults.size() + buildResults.size() + execResults.size());
    allResults.insert(allResults.end(), diagResults.begin(), diagResults.end());
    allResults.insert(allResults.end(), buildResults.begin(), buildResults.end());
    allResults.insert(allResults.end(), execResults.begin(), execResults.end());

    std::atomic<size_t> passedCount{0};
    std::atomic<size_t> failedCount{0};
    std::mutex printMutex;

    for (const auto& res : allResults)
    {
        std::lock_guard<std::mutex> lock(printMutex);
        if (res.passed)
        {
            ++passedCount;
            std::cout << "  [PASS] " << res.name
                      << " (" << res.message << ") ["
                      << static_cast<int>(res.durationMs) << "ms]\n" << std::flush;
        }
        else
        {
            ++failedCount;
            std::cout << "  [FAIL] " << res.name
                      << ": " << res.message << " ["
                      << static_cast<int>(res.durationMs) << "ms]\n" << std::flush;
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    double totalSeconds = std::chrono::duration<double>(endTime - startTime).count();

    std::cout << "\n==================================================\n";
    std::cout << "Summary: " << passedCount.load() << " passed, "
              << failedCount.load() << " failed of "
              << tests.size() << " tests.\n";
    std::cout << "Completed in " << totalSeconds << "s.\n";
    std::cout << "==================================================\n";

    Logger::SetQuiet(previousQuiet);

    return failedCount.load() == 0 ? 0 : 1;
}

}
