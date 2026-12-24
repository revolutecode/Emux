#pragma once

namespace Emux
{

enum class NodeType
{
    Program,
    // Seccao [Nome]: identidade do modulo e dona das suas declaracoes.
    Section,
    Using,
    // Declaracao '<nome> : <tipo> [= valor]'. StorageClass distingue a regiao
    // estatica (global) do slot da frame (local).
    Declaration,
    VariableCall,
    Function,
    FunctionCall,
    Assign,
    Binary,
    Unary,
    Index,
    // base.campo: acesso a um campo de struct.
    MemberAccess,
    // Literal agregado anonimo '{ a, b, ... }' para inicializar/atribuir structs.
    Aggregate,
    Cast,
    // bytesof(Type) / bytesof(expr): constante inteira de compilacao.
    Size,
    Enum,
    // Declaracao de struct (tipo nominal com layout de campos).
    Struct,
    Literal,
    Return,
    // Corpo '{ ... }' de uma construcao de controlo de fluxo.
    Block,
    If,
    While,
    For,
    Break,
    Continue,
    IR,
    // Operador ternario: cond ? a : b
    Ternary,
    // trap: instrucao de trap explicita (ud2 em x86).
    Trap,
    // lock mtx { bloco } / unlock mtx / thread f(args) / yield:
    // construcoes de concorrencia unificadas em um unico no ConcurrencyNode.
    Concurrency
};

}
