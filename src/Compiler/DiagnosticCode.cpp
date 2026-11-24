#include <Emux/Compiler/DiagnosticCode.hpp>
#include <unordered_map>

namespace Emux
{

#define EMUX_DIAG_ENTRY(name, str, desc) \
    case DiagnosticCode::name: return str;

std::string_view DiagnosticCodeToString(DiagnosticCode code)
{
    switch (code)
    {
        case DiagnosticCode::None: return "E0000";
        case DiagnosticCode::E0000_GenericError: return "E0000";
        case DiagnosticCode::W0000_GenericWarning: return "W0000";
        case DiagnosticCode::I0000_GenericInfo: return "I0000";

        // Lexer & Preprocessor
        case DiagnosticCode::E0001_UnexpectedCharacter: return "E0001";
        case DiagnosticCode::E0002_UnterminatedString: return "E0002";
        case DiagnosticCode::E0003_InvalidNumberLiteral: return "E0003";
        case DiagnosticCode::E0004_MacroNotFound: return "E0004";
        case DiagnosticCode::E0005_MacroRedefinition: return "E0005";
        case DiagnosticCode::E0006_InvalidIncludeDirective: return "E0006";
        case DiagnosticCode::E0007_IncludeFileNotFound: return "E0007";
        case DiagnosticCode::E0008_UnterminatedPreprocessorBlock: return "E0008";
        case DiagnosticCode::E0009_UnexpectedPreprocessorDirective: return "E0009";
        case DiagnosticCode::E0010_InvalidMacroArguments: return "E0010";

        // Parser & Syntax
        case DiagnosticCode::E0100_SyntaxError: return "E0100";
        case DiagnosticCode::E0101_UnexpectedToken: return "E0101";
        case DiagnosticCode::E0102_ExpectedIdentifier: return "E0102";
        case DiagnosticCode::E0103_ExpectedExpression: return "E0103";
        case DiagnosticCode::E0104_ExpectedType: return "E0104";
        case DiagnosticCode::E0105_ExpectedSemicolon: return "E0105";
        case DiagnosticCode::E0106_ExpectedClosingParen: return "E0106";
        case DiagnosticCode::E0107_ExpectedClosingBrace: return "E0107";
        case DiagnosticCode::E0108_ExpectedClosingBracket: return "E0108";
        case DiagnosticCode::E0109_InvalidAttribute: return "E0109";
        case DiagnosticCode::E0110_InvalidFunctionDeclaration: return "E0110";
        case DiagnosticCode::E0111_InvalidStatement: return "E0111";
        case DiagnosticCode::E0112_ExpectedColon: return "E0112";
        case DiagnosticCode::E0113_ExpectedAssign: return "E0113";

        // Semantic Analysis: Symbols & Scopes
        case DiagnosticCode::E0200_TypeMismatch: return "E0200";
        case DiagnosticCode::E0201_UndefinedSymbol: return "E0201";
        case DiagnosticCode::E0202_RedeclaredSymbol: return "E0202";
        case DiagnosticCode::E0203_CannotAssignToConst: return "E0203";
        case DiagnosticCode::E0204_InvalidCast: return "E0204";
        case DiagnosticCode::E0205_InvalidBinaryOperandTypes: return "E0205";
        case DiagnosticCode::E0206_InvalidUnaryOperandType: return "E0206";
        case DiagnosticCode::E0207_NotAFunction: return "E0207";
        case DiagnosticCode::E0208_ArgumentCountMismatch: return "E0208";
        case DiagnosticCode::E0209_ArgumentTypeMismatch: return "E0209";
        case DiagnosticCode::E0210_MissingReturnValue: return "E0210";
        case DiagnosticCode::E0211_UnexpectedReturnValue: return "E0211";
        case DiagnosticCode::E0212_BreakOutsideLoop: return "E0212";
        case DiagnosticCode::E0213_ContinueOutsideLoop: return "E0213";
        case DiagnosticCode::E0214_InvalidSubscript: return "E0214";
        case DiagnosticCode::E0215_NoSuchField: return "E0215";
        case DiagnosticCode::E0216_InvalidMemberAccess: return "E0216";
        case DiagnosticCode::E0217_DuplicateField: return "E0217";
        case DiagnosticCode::E0218_IncompleteType: return "E0218";
        case DiagnosticCode::E0219_InvalidBufferInit: return "E0219";
        case DiagnosticCode::E0220_InvalidStructInit: return "E0220";
        case DiagnosticCode::E0221_PrivateSymbolAccess: return "E0221";
        case DiagnosticCode::E0222_CircularTypeDefinition: return "E0222";
        case DiagnosticCode::E0223_ConstexprEvaluationFailed: return "E0223";
        case DiagnosticCode::E0224_DivisionByZero: return "E0224";
        case DiagnosticCode::E0225_ArrayBoundsExceeded: return "E0225";
        case DiagnosticCode::E0226_UninitializedConstant: return "E0226";
        case DiagnosticCode::E0227_ImmutableModification: return "E0227";
        case DiagnosticCode::E0228_InvalidAddressOf: return "E0228";
        case DiagnosticCode::E0229_InvalidDereference: return "E0229";
        case DiagnosticCode::E0230_StructRestrictionViolation: return "E0230";

        // Backend, Generator, Project & Dependency
        case DiagnosticCode::E0400_CodegenError: return "E0400";
        case DiagnosticCode::E0401_UnsupportedArchitecture: return "E0401";
        case DiagnosticCode::E0402_EntryPointNotFound: return "E0402";
        case DiagnosticCode::E0403_DuplicateExport: return "E0403";
        case DiagnosticCode::E0404_AssemblyFailed: return "E0404";
        case DiagnosticCode::E0405_LinkFailed: return "E0405";
        case DiagnosticCode::E0406_DependencyNotFound: return "E0406";
        case DiagnosticCode::E0407_CircularDependency: return "E0407";
        case DiagnosticCode::E0408_InvalidProjectConfig: return "E0408";

        // Warnings
        case DiagnosticCode::W0001_UnusedVariable: return "W0001";
        case DiagnosticCode::W0002_UnusedFunction: return "W0002";
        case DiagnosticCode::W0003_UnreachableCode: return "W0003";
        case DiagnosticCode::W0004_ImplicitCast: return "W0004";
        case DiagnosticCode::W0005_ShadowedSymbol: return "W0005";
        case DiagnosticCode::W0006_DeprecatedFeature: return "W0006";
        case DiagnosticCode::W0007_SuspiciousOperation: return "W0007";

        // Notes / Info
        case DiagnosticCode::I0001_PreviousDeclaration: return "I0001";
        case DiagnosticCode::I0002_CandidateFunction: return "I0002";
        case DiagnosticCode::I0003_ExpandedFromMacro: return "I0003";
        case DiagnosticCode::I0004_InlinedFunction: return "I0004";
    }
    return "E0000";
}

DiagnosticCode DiagnosticCodeFromString(std::string_view str)
{
    // Ignora colchetes opcionais, ex: "[E0201]" -> "E0201"
    if (str.size() >= 2 && str.front() == '[' && str.back() == ']')
    {
        str.remove_prefix(1);
        str.remove_suffix(1);
    }

    static const std::unordered_map<std::string_view, DiagnosticCode> map = {
        {"E0000", DiagnosticCode::E0000_GenericError},
        {"W0000", DiagnosticCode::W0000_GenericWarning},
        {"I0000", DiagnosticCode::I0000_GenericInfo},

        {"E0001", DiagnosticCode::E0001_UnexpectedCharacter},
        {"E0002", DiagnosticCode::E0002_UnterminatedString},
        {"E0003", DiagnosticCode::E0003_InvalidNumberLiteral},
        {"E0004", DiagnosticCode::E0004_MacroNotFound},
        {"E0005", DiagnosticCode::E0005_MacroRedefinition},
        {"E0006", DiagnosticCode::E0006_InvalidIncludeDirective},
        {"E0007", DiagnosticCode::E0007_IncludeFileNotFound},
        {"E0008", DiagnosticCode::E0008_UnterminatedPreprocessorBlock},
        {"E0009", DiagnosticCode::E0009_UnexpectedPreprocessorDirective},
        {"E0010", DiagnosticCode::E0010_InvalidMacroArguments},

        {"E0100", DiagnosticCode::E0100_SyntaxError},
        {"E0101", DiagnosticCode::E0101_UnexpectedToken},
        {"E0102", DiagnosticCode::E0102_ExpectedIdentifier},
        {"E0103", DiagnosticCode::E0103_ExpectedExpression},
        {"E0104", DiagnosticCode::E0104_ExpectedType},
        {"E0105", DiagnosticCode::E0105_ExpectedSemicolon},
        {"E0106", DiagnosticCode::E0106_ExpectedClosingParen},
        {"E0107", DiagnosticCode::E0107_ExpectedClosingBrace},
        {"E0108", DiagnosticCode::E0108_ExpectedClosingBracket},
        {"E0109", DiagnosticCode::E0109_InvalidAttribute},
        {"E0110", DiagnosticCode::E0110_InvalidFunctionDeclaration},
        {"E0111", DiagnosticCode::E0111_InvalidStatement},
        {"E0112", DiagnosticCode::E0112_ExpectedColon},
        {"E0113", DiagnosticCode::E0113_ExpectedAssign},

        {"E0200", DiagnosticCode::E0200_TypeMismatch},
        {"E0201", DiagnosticCode::E0201_UndefinedSymbol},
        {"E0202", DiagnosticCode::E0202_RedeclaredSymbol},
        {"E0203", DiagnosticCode::E0203_CannotAssignToConst},
        {"E0204", DiagnosticCode::E0204_InvalidCast},
        {"E0205", DiagnosticCode::E0205_InvalidBinaryOperandTypes},
        {"E0206", DiagnosticCode::E0206_InvalidUnaryOperandType},
        {"E0207", DiagnosticCode::E0207_NotAFunction},
        {"E0208", DiagnosticCode::E0208_ArgumentCountMismatch},
        {"E0209", DiagnosticCode::E0209_ArgumentTypeMismatch},
        {"E0210", DiagnosticCode::E0210_MissingReturnValue},
        {"E0211", DiagnosticCode::E0211_UnexpectedReturnValue},
        {"E0212", DiagnosticCode::E0212_BreakOutsideLoop},
        {"E0213", DiagnosticCode::E0213_ContinueOutsideLoop},
        {"E0214", DiagnosticCode::E0214_InvalidSubscript},
        {"E0215", DiagnosticCode::E0215_NoSuchField},
        {"E0216", DiagnosticCode::E0216_InvalidMemberAccess},
        {"E0217", DiagnosticCode::E0217_DuplicateField},
        {"E0218", DiagnosticCode::E0218_IncompleteType},
        {"E0219", DiagnosticCode::E0219_InvalidBufferInit},
        {"E0220", DiagnosticCode::E0220_InvalidStructInit},
        {"E0221", DiagnosticCode::E0221_PrivateSymbolAccess},
        {"E0222", DiagnosticCode::E0222_CircularTypeDefinition},
        {"E0223", DiagnosticCode::E0223_ConstexprEvaluationFailed},
        {"E0224", DiagnosticCode::E0224_DivisionByZero},
        {"E0225", DiagnosticCode::E0225_ArrayBoundsExceeded},
        {"E0226", DiagnosticCode::E0226_UninitializedConstant},
        {"E0227", DiagnosticCode::E0227_ImmutableModification},
        {"E0228", DiagnosticCode::E0228_InvalidAddressOf},
        {"E0229", DiagnosticCode::E0229_InvalidDereference},
        {"E0230", DiagnosticCode::E0230_StructRestrictionViolation},

        {"E0400", DiagnosticCode::E0400_CodegenError},
        {"E0401", DiagnosticCode::E0401_UnsupportedArchitecture},
        {"E0402", DiagnosticCode::E0402_EntryPointNotFound},
        {"E0403", DiagnosticCode::E0403_DuplicateExport},
        {"E0404", DiagnosticCode::E0404_AssemblyFailed},
        {"E0405", DiagnosticCode::E0405_LinkFailed},
        {"E0406", DiagnosticCode::E0406_DependencyNotFound},
        {"E0407", DiagnosticCode::E0407_CircularDependency},
        {"E0408", DiagnosticCode::E0408_InvalidProjectConfig},

        {"W0001", DiagnosticCode::W0001_UnusedVariable},
        {"W0002", DiagnosticCode::W0002_UnusedFunction},
        {"W0003", DiagnosticCode::W0003_UnreachableCode},
        {"W0004", DiagnosticCode::W0004_ImplicitCast},
        {"W0005", DiagnosticCode::W0005_ShadowedSymbol},
        {"W0006", DiagnosticCode::W0006_DeprecatedFeature},
        {"W0007", DiagnosticCode::W0007_SuspiciousOperation},

        {"I0001", DiagnosticCode::I0001_PreviousDeclaration},
        {"I0002", DiagnosticCode::I0002_CandidateFunction},
        {"I0003", DiagnosticCode::I0003_ExpandedFromMacro},
        {"I0004", DiagnosticCode::I0004_InlinedFunction}
    };

    auto it = map.find(str);
    if (it != map.end())
        return it->second;

    return DiagnosticCode::None;
}

std::string_view DiagnosticCodeToDescription(DiagnosticCode code)
{
    switch (code)
    {
        case DiagnosticCode::E0001_UnexpectedCharacter: return "Caractere inesperado";
        case DiagnosticCode::E0002_UnterminatedString: return "Cadeia de caracteres nao terminada";
        case DiagnosticCode::E0003_InvalidNumberLiteral: return "Literal numerico invalido";
        case DiagnosticCode::E0004_MacroNotFound: return "Macro nao encontrada";
        case DiagnosticCode::E0005_MacroRedefinition: return "Redefinicao de macro";
        case DiagnosticCode::E0006_InvalidIncludeDirective: return "Diretiva #include invalida";
        case DiagnosticCode::E0007_IncludeFileNotFound: return "Ficheiro de include nao encontrado";
        case DiagnosticCode::E0008_UnterminatedPreprocessorBlock: return "Bloco condicional de preprocessador nao terminado";
        case DiagnosticCode::E0009_UnexpectedPreprocessorDirective: return "Diretiva de preprocessador inesperada";
        case DiagnosticCode::E0010_InvalidMacroArguments: return "Argumentos invalidos para macro";

        case DiagnosticCode::E0100_SyntaxError: return "Erro de sintaxe";
        case DiagnosticCode::E0101_UnexpectedToken: return "Token inesperado";
        case DiagnosticCode::E0102_ExpectedIdentifier: return "Identificador esperado";
        case DiagnosticCode::E0103_ExpectedExpression: return "Expressao esperada";
        case DiagnosticCode::E0104_ExpectedType: return "Tipo esperado";
        case DiagnosticCode::E0105_ExpectedSemicolon: return "Ponto e virgula esperado";
        case DiagnosticCode::E0106_ExpectedClosingParen: return "Parentese de fecho ')' esperado";
        case DiagnosticCode::E0107_ExpectedClosingBrace: return "Chave de fecho '}' esperada";
        case DiagnosticCode::E0108_ExpectedClosingBracket: return "Colchete de fecho ']' esperado";
        case DiagnosticCode::E0109_InvalidAttribute: return "Atributo invalido";
        case DiagnosticCode::E0110_InvalidFunctionDeclaration: return "Declaracao de funcao invalida";
        case DiagnosticCode::E0111_InvalidStatement: return "Instrucao invalida";
        case DiagnosticCode::E0112_ExpectedColon: return "Dois pontos ':' esperados";
        case DiagnosticCode::E0113_ExpectedAssign: return "Operador de atribuicao '=' esperado";

        case DiagnosticCode::E0200_TypeMismatch: return "Incompatibilidade de tipos";
        case DiagnosticCode::E0201_UndefinedSymbol: return "Simbolo indefinido";
        case DiagnosticCode::E0202_RedeclaredSymbol: return "Simbolo redeclarado";
        case DiagnosticCode::E0203_CannotAssignToConst: return "Nao e permitido atribuir a constante";
        case DiagnosticCode::E0204_InvalidCast: return "Conversao de tipo invalida";
        case DiagnosticCode::E0205_InvalidBinaryOperandTypes: return "Tipos de operandos invalidos para operacao binaria";
        case DiagnosticCode::E0206_InvalidUnaryOperandType: return "Tipo de operando invalido para operacao unaria";
        case DiagnosticCode::E0207_NotAFunction: return "O simbolo chamado nao e uma funcao";
        case DiagnosticCode::E0208_ArgumentCountMismatch: return "Numero incorreto de argumentos";
        case DiagnosticCode::E0209_ArgumentTypeMismatch: return "Tipo de argumento incompativel";
        case DiagnosticCode::E0210_MissingReturnValue: return "Retorno ausente em funcao nao-void";
        case DiagnosticCode::E0211_UnexpectedReturnValue: return "Valor de retorno inesperado em funcao void";
        case DiagnosticCode::E0212_BreakOutsideLoop: return "'break' fora de loop";
        case DiagnosticCode::E0213_ContinueOutsideLoop: return "'continue' fora de loop";
        case DiagnosticCode::E0214_InvalidSubscript: return "Operacao de subscrito/indice invalida";
        case DiagnosticCode::E0215_NoSuchField: return "Campo nao encontrado";
        case DiagnosticCode::E0216_InvalidMemberAccess: return "Acesso a membro invalido";
        case DiagnosticCode::E0217_DuplicateField: return "Campo duplicado na definicao de struct";
        case DiagnosticCode::E0218_IncompleteType: return "Tipo incompleto";
        case DiagnosticCode::E0219_InvalidBufferInit: return "Inicializacao de buffer invalida";
        case DiagnosticCode::E0220_InvalidStructInit: return "Inicializacao de struct invalida";
        case DiagnosticCode::E0221_PrivateSymbolAccess: return "Acesso a simbolo privado nao permitido";
        case DiagnosticCode::E0222_CircularTypeDefinition: return "Definicao circular de tipos";
        case DiagnosticCode::E0223_ConstexprEvaluationFailed: return "Falha ao avaliar expressao constante";
        case DiagnosticCode::E0224_DivisionByZero: return "Divisao por zero em expressao constante";
        case DiagnosticCode::E0225_ArrayBoundsExceeded: return "Indice fora dos limites do array/buffer";
        case DiagnosticCode::E0226_UninitializedConstant: return "Constante nao inicializada";
        case DiagnosticCode::E0227_ImmutableModification: return "Tentativa de modificar valor imutavel";
        case DiagnosticCode::E0228_InvalidAddressOf: return "Nao e possivel obter endereco de rvalue";
        case DiagnosticCode::E0229_InvalidDereference: return "Desreferenciacao de ponteiro invalida";
        case DiagnosticCode::E0230_StructRestrictionViolation: return "Violacao de restricao de tipo struct nominal";

        case DiagnosticCode::E0400_CodegenError: return "Erro na geracao de codigo";
        case DiagnosticCode::E0401_UnsupportedArchitecture: return "Arquitetura nao suportada";
        case DiagnosticCode::E0402_EntryPointNotFound: return "Ponto de entrada (Start) nao encontrado";
        case DiagnosticCode::E0403_DuplicateExport: return "Export duplicado de simbolo";
        case DiagnosticCode::E0404_AssemblyFailed: return "Montagem com NASM falhou";
        case DiagnosticCode::E0405_LinkFailed: return "Link de executavel falhou";
        case DiagnosticCode::E0406_DependencyNotFound: return "Dependencia de projeto nao encontrada";
        case DiagnosticCode::E0407_CircularDependency: return "Dependencia circular de projetos";
        case DiagnosticCode::E0408_InvalidProjectConfig: return "Configuracao de projeto invalida";

        case DiagnosticCode::W0001_UnusedVariable: return "Variavel declarada mas nao utilizada";
        case DiagnosticCode::W0002_UnusedFunction: return "Funcao declarada mas nao utilizada";
        case DiagnosticCode::W0003_UnreachableCode: return "Codigo inalcancavel";
        case DiagnosticCode::W0004_ImplicitCast: return "Conversao implicita de tipos";
        case DiagnosticCode::W0005_ShadowedSymbol: return "Simbolo sombreia declaracao anterior";
        case DiagnosticCode::W0006_DeprecatedFeature: return "Recurso obsoleto";
        case DiagnosticCode::W0007_SuspiciousOperation: return "Operacao suspeita";

        case DiagnosticCode::I0001_PreviousDeclaration: return "Declaracao anterior aqui";
        case DiagnosticCode::I0002_CandidateFunction: return "Funcao candidata considerada";
        case DiagnosticCode::I0003_ExpandedFromMacro: return "Expandido a partir da macro";
        case DiagnosticCode::I0004_InlinedFunction: return "Funcao incorporada via inlining";

        default: return "";
    }
}

}
