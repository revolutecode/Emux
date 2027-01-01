#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <optional>

#include <Emux/Core/Arch.hpp>
#include <Emux/Core/GeneratorKind.hpp>
#include <Emux/Core/LinkerKind.hpp>
#include <Emux/Core/ObjectFormat.hpp>
#include <Emux/Compiler/DiagnosticCode.hpp>

namespace Emux::Test
{

enum class ExpectationKind
{
    ExitCode,
    Diagnostic,
    Trap,
    // Compila o projeto e verifica que o artefacto existe (ex.: biblioteca
    // estatica .a), sem o executar.
    Build
};

enum class ExpectedTrap
{
    TrapUD2,
    TrapSIGSEGV
};

struct TestDirective
{
    ExpectationKind kind = ExpectationKind::ExitCode;
    int expectedExit = 0;
    std::vector<std::string> expectedDiagnostics; // Ex: {"E0201"} ou {"E0201", "E0208"}
    std::vector<std::string> expectedMessages;    // Substrings de diagnostico (suite consolidada)
    ExpectedTrap expectedTrap = ExpectedTrap::TrapUD2;
    std::vector<Emux::Architecture> archs = { Emux::Architecture::X86_64 };
    bool archSpecified = false;
    std::vector<unsigned> optLevels = { 0 };
    std::vector<Emux::TargetFormat> targets = { Emux::TargetFormat::Pe, Emux::TargetFormat::Elf };
    std::string requiredExport;
};

struct TestItem
{
    std::string name;
    std::filesystem::path path;
    TestDirective directive;
};

struct TestResult
{
    std::string name;
    bool passed = false;
    std::string message;
    double durationMs = 0.0;
};

// Resultado da fase de compilacao de um teste. Contem o item, arquitetura,
// nivel de otimizacao, tipo de expectativa, caminho do artefacto gerado e
// indicador de sucesso/falha da compilacao, com mensagem de erro e duracao.
struct CompiledTest
{
    TestItem item;
    Emux::Architecture arch;
    unsigned opt;
    ExpectationKind kind;
    std::filesystem::path artifactPath;
    bool compileOk = false;
    std::string compileError;
    double compileDurationMs = 0.0;
};

class TestRunner
{
public:
    struct Options
    {
        std::filesystem::path targetPath; // diretorio, ficheiro ou suite.json
        std::string filter;               // filtro de nome
        std::filesystem::path emuxPath;   // caminho para o emux.exe
        unsigned jobs = 0;                // 0 = auto (threads de hardware)
        LinkerKind linker = LinkerKind::Builtin;
        GeneratorKind generator = GeneratorKind::AsmJit;
        std::optional<Architecture> arch;
        TargetFormat target = DefaultTargetFormat();
        bool useWsl = false;
        std::string wslDistro;
    };

    explicit TestRunner(Options options);

    // Executa todos os testes descobertos. Devolve 0 em caso de sucesso geral, 1 se houver falhas.
    int Run();

    // Analisa diretivas de teste embutidas nos comentarios do ficheiro .emx
    static std::optional<TestDirective> ParseDirectives(const std::filesystem::path& file);

private:
    Options m_Options;

    std::vector<TestItem> DiscoverTests();
    // Expande cada item em (arquitetura, otimizacao) e aplica o filtro de nome.
    std::vector<TestItem> ExpandMatrix(std::vector<TestItem> items);
    TestResult RunSingleTest(const TestItem& item);
    TestResult RunDiagnosticTest(const TestItem& item);
    TestResult RunBuildTest(const TestItem& item, Emux::Architecture arch, unsigned opt);
    TestResult RunExecutionTest(const TestItem& item, Emux::Architecture arch, unsigned opt);

    // Fase 1 (paralela): compilacao de testes que geram binario.
    CompiledTest CompileTest(const TestItem& item);
    int RunPhase1ParallelCompile(const std::vector<TestItem>& tests,
                                 std::vector<TestResult>& diagResults,
                                 std::vector<CompiledTest>& compiled,
                                 std::vector<TestResult>& buildResults);

    // Fase 2 (sequencial): execucao de artefactos ja compilados.
    TestResult ExecuteTest(const TestItem& item, Emux::Architecture arch, unsigned opt,
                           const std::filesystem::path& artifactPath);
    int RunPhase2SequentialExecute(const std::vector<CompiledTest>& compiled,
                                   std::vector<TestResult>& execResults);
};

}
