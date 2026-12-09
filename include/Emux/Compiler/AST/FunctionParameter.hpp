#pragma once
#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/Token.hpp>
#include <Emux/Compiler/Semantic/Type.hpp>

namespace Emux
{
	
// Parâmetro de função
struct FunctionParameter
{
    Token Type;        // O tipo (int, float, etc)
    Token Name;        // O nome do parâmetro
    Token Value;       // O nome do parâmetro
    AttrList Attrs;     // Atributos do parâmetro ([[restrict]], [[unrestrict]])
    Emux::Type EvaluatedType; // Tipo resolvido pela análise semântica

    FunctionParameter(const Token& type, const Token& name)
        : Type(type), Name(name)
    {
    }

    FunctionParameter(const Token& type, const Token& name, AttrList attrs)
        : Type(type), Name(name), Attrs(attrs)
    {
    }
    
    FunctionParameter(const Token& type, const Token& name, const Token& value)
        : Type(type), Name(name), Value(value)
    {
    }
};

}
