#pragma once

#include <cstdint>
#include <string_view>
#include <string>

namespace Emux
{

enum class DiagnosticCode : std::uint32_t
{
    None = 0,

    // Generic fallbacks (0000)
    E0000_GenericError,
    W0000_GenericWarning,
    I0000_GenericInfo,

    // Lexer & Preprocessor (0001 - 0099)
    E0001_UnexpectedCharacter,
    E0002_UnterminatedString,
    E0003_InvalidNumberLiteral,
    E0004_MacroNotFound,
    E0005_MacroRedefinition,
    E0006_InvalidIncludeDirective,
    E0007_IncludeFileNotFound,
    E0008_UnterminatedPreprocessorBlock,
    E0009_UnexpectedPreprocessorDirective,
    E0010_InvalidMacroArguments,

    // Parser & Syntax (0100 - 0199)
    E0100_SyntaxError,
    E0101_UnexpectedToken,
    E0102_ExpectedIdentifier,
    E0103_ExpectedExpression,
    E0104_ExpectedType,
    E0105_ExpectedSemicolon,
    E0106_ExpectedClosingParen,
    E0107_ExpectedClosingBrace,
    E0108_ExpectedClosingBracket,
    E0109_InvalidAttribute,
    E0110_InvalidFunctionDeclaration,
    E0111_InvalidStatement,
    E0112_ExpectedColon,
    E0113_ExpectedAssign,

    // Semantic Analysis: Symbols & Scopes (0200 - 0249)
    E0200_TypeMismatch,
    E0201_UndefinedSymbol,
    E0202_RedeclaredSymbol,
    E0203_CannotAssignToConst,
    E0204_InvalidCast,
    E0205_InvalidBinaryOperandTypes,
    E0206_InvalidUnaryOperandType,
    E0207_NotAFunction,
    E0208_ArgumentCountMismatch,
    E0209_ArgumentTypeMismatch,
    E0210_MissingReturnValue,
    E0211_UnexpectedReturnValue,
    E0212_BreakOutsideLoop,
    E0213_ContinueOutsideLoop,
    E0214_InvalidSubscript,
    E0215_NoSuchField,
    E0216_InvalidMemberAccess,
    E0217_DuplicateField,
    E0218_IncompleteType,
    E0219_InvalidBufferInit,
    E0220_InvalidStructInit,
    E0221_PrivateSymbolAccess,
    E0222_CircularTypeDefinition,
    E0223_ConstexprEvaluationFailed,
    E0224_DivisionByZero,
    E0225_ArrayBoundsExceeded,
    E0226_UninitializedConstant,
    E0227_ImmutableModification,
    E0228_InvalidAddressOf,
    E0229_InvalidDereference,
    E0230_StructRestrictionViolation,

    // Backend, Generator, Project & Dependency (0400 - 0499)
    E0400_CodegenError,
    E0401_UnsupportedArchitecture,
    E0402_EntryPointNotFound,
    E0403_DuplicateExport,
    E0404_AssemblyFailed,
    E0405_LinkFailed,
    E0406_DependencyNotFound,
    E0407_CircularDependency,
    E0408_InvalidProjectConfig,

    // Warnings (W0001 - W0999)
    W0001_UnusedVariable,
    W0002_UnusedFunction,
    W0003_UnreachableCode,
    W0004_ImplicitCast,
    W0005_ShadowedSymbol,
    W0006_DeprecatedFeature,
    W0007_SuspiciousOperation,

    // Notes / Information (I0001 - I0999)
    I0001_PreviousDeclaration,
    I0002_CandidateFunction,
    I0003_ExpandedFromMacro,
    I0004_InlinedFunction
};

std::string_view DiagnosticCodeToString(DiagnosticCode code);
DiagnosticCode DiagnosticCodeFromString(std::string_view str);
std::string_view DiagnosticCodeToDescription(DiagnosticCode code);

}
