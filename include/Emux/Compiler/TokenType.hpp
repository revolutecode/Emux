#pragma once

namespace Emux
{

enum class TokenType
{
    // Palavras-chave. Cada uma tem o seu proprio valor: o parser compara
    // tipos em vez de textos. 'func' e 'var' foram removidos; 'static_cast'
    // e 'reinterpret_cast' sao operadores textualmente reservados.
    Return,
    Exir,
    Local,
    Global,
    Using,
    // Import explicito de outro modulo: 'import Nome' dentro da seccao.
    Import,
    // Amizade entre modulos: 'friend Nome' dentro da seccao.
    Friend,
    Enum,
    Struct,
    If,
    Else,
    While,
    For,
    Break,
    Continue,
    StaticCast,
    ReinterpretCast,
    // sizeof(Type) / sizeof(expr): constante de compilacao (largura em bytes).
    Sizeof,
    // bitsof(Type) / bitsof(expr): constante de compilacao (largura em bits).
    Bitsof,
    // trap: instrucao de trap explicita (ud2 em x86).
    Trap,
    // diretiva de importacao de header C: cimport Nome from "arquivo.h"
    CImport,

    // Identificadores
    Identifier,

    // Literais
    Number, // 0
    String, // ""
    Char,   // ''

    // Símbolos
    Hash, // # (prefixo de diretiva do preprocessador)

    LeftParen, // (
    RightParen, // )

    LeftBracket, // [
    RightBracket, // ]

    LeftBrace, // {
    RightBrace, // }

    Colon, // :
    DoubleColon, // :: (qualificador de módulo)
    Question, // ?
    Comma, // ,
    Dot, // . (acesso a campo: base.campo)
    Ellipsis, // ... (largura explicita na indexacao por bit: b[i...u7])
    Pointer, // ->

    Plus, // +
    Minus, // -
    Mul, // *
    Div, // /
    Mod, // %
    LeftShift, // <<
    RightShift, // >>
    Less, // <
    Greater, // >
    LessEqual, // <=
    GreaterEqual, // >=
    Equal, // ==
    NotEqual, // !=
    And, // &
    Or, // |
    Xor, // ^
    Not, // ~
    LogicalNot, // !
    LogicalAnd, // &&
    LogicalOr, // ||

    Assign, // = 
    PlusAssign, // +=
    MinusAssign, // -=
    MulAssign, // *=
    DivAssign, // /=
    ModAssign, // %=
    AndAssign, // &=
    OrAssign, // |=
    XorAssign, // ^=
    LeftShiftAssign, // <<=
    RightShiftAssign, // >>=

    PlusPlus, // ++
    MinusMinus, // --

    Semicolon, // ;

    // Controle
    NewLine, // \n
    EndOfFile, // \0

    Unknown
};

// Verdadeiro para os tokens que sao palavras-chave. Usado na recuperacao de
// erros e onde um nome de atributo pode coincidir com uma palavra reservada.
inline bool IsKeyword(TokenType type)
{
    switch (type)
    {
        case TokenType::Return:
        case TokenType::Exir:
        case TokenType::Local:
        case TokenType::Global:
        case TokenType::Using:
        case TokenType::Import:
        case TokenType::Friend:
        case TokenType::Enum:
        case TokenType::Struct:
        case TokenType::If:
        case TokenType::Else:
        case TokenType::While:
        case TokenType::For:
        case TokenType::Break:
        case TokenType::Continue:
        case TokenType::StaticCast:
        case TokenType::ReinterpretCast:
        case TokenType::Sizeof:
        case TokenType::Bitsof:
        case TokenType::Trap:
        case TokenType::CImport:
        case TokenType::DoubleColon:
            return true;
        default:
            return false;
    }
}

}
