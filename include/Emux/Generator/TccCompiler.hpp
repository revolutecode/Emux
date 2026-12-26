#pragma once

#include <Emux/Core/Arch.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
struct TCCState;
#endif

namespace Emux
{

// Wrapper sobre o libtcc (TinyCC). Encapsula um TCCState e permite:
//   - compilar codigo C a partir de uma string em memoria;
//   - adicionar simbolos externos ao estado (para chamar funcoes Emux/C ja conhecidas);
//   - consultar simbolos definidos pelo codigo C compilado (nome -> endereço).
//
// O ciclo de vida do TCCState e gerido por esta classe: criado no construtor,
// liberado com tcc_delete no destrutor.
//
// Nota: esta fase cobre Windows/PE (TCC_TARGET_X86_64). Noutros TCCState
// nao e criado e todas as operacoes devolvem erro claro.
class TccCompiler
{
public:
    TccCompiler();
    ~TccCompiler();

    TccCompiler(const TccCompiler&) = delete;
    TccCompiler& operator=(const TccCompiler&) = delete;

    // Compila o codigo C em memoria. Devolve true se sucessos.
    // Erros de sintaxe/semantica são capturados e devolvidos em outError.
    bool compileString(std::string_view code, std::string* outError = nullptr);

    // Adiciona um simbolo externo (ja conhecido) ao estado TCC, para que o
    // codigo C compilado possa chamar-lo. addr e o ponteiro para a funcao.
    bool addSymbol(std::string_view name, void* addr);

    // Obtem o endereço de um simbolo definido pelo codigo C compilado.
    // Devolve nullptr se nao existir.
    void* getSymbol(std::string_view name) const;

    // Lista os nomes dos simbolos de funcao encontrados no codigo C (extraidos
    // por expressao regular antes da compilar). Usado para registar externas
    // no modulo Exir.
    const std::vector<std::string>& definedSymbols() const { return m_DefinedSymbols; }

    // Extrai nomes de funcoes C de um trecho de codigo (regex simples:
    // <tipo> <nome>(...)). Usado para saber quais simbolos registar como
    // externas depois de compilar.
    static std::vector<std::string> ExtractFunctionNames(std::string_view code);

    // Define o caminho de include usado pelo TinyCC para encontrar headers.
    void setIncludePath(std::filesystem::path path);

    // Adiciona uma biblioteca para ser vinculada pelo estado TCC.
    bool addLibrary(std::string_view name);

    // Indica se o estado TCC esta disponível (só em Windows com libtcc linkado).
    bool isAvailable() const { return m_State != nullptr; }

private:
#ifdef _WIN32
    TCCState* m_State = nullptr;
#endif
    std::vector<std::string> m_DefinedSymbols;
    std::filesystem::path m_IncludePath;
    bool m_HasError = false;
    std::string m_ErrorLog;
};

// Compila um ou mais blocos de codigo C (na mesma unidade TinyCC) para um
// objeto relocavel ELF usando libtcc com TCC_OUTPUT_OBJ. Usado pelas rotas de
// linker que nao sao o TinyCC: o libtcc apenas gera o objeto relocavel e o
// linker escolhido (builtin, gcc, etc.) liga-o aos restantes objetos.
bool CompileCToObjectFile(
    const std::vector<std::string>& codeBlocks,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& outputPath,
    const std::filesystem::path& tccRuntimeDir,
    std::string* outError = nullptr
);

// Pre-processa um arquivo C/header usando libtcc (TCC_OUTPUT_PREPROCESS),
// expandindo macros (#define), condicionais (#ifdef) e #include.
bool PreprocessCFile(
    const std::filesystem::path& sourcePath,
    const std::vector<std::filesystem::path>& includeDirs,
    const std::filesystem::path& tccRuntimeDir,
    std::string& outPreprocessed,
    std::string* outError = nullptr
);

} // namespace Emux
