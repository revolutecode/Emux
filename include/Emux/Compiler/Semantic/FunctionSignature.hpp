#pragma once

#include <Emux/Compiler/Semantic/Type.hpp>
#include <Emux/Core/Abi.hpp>

#include <Emux/Compiler/SourceLocation.hpp>

#include <optional>
#include <vector>

namespace Emux
{

struct FunctionSignature
{
    Type ReturnType;
    std::vector<Type> ParameterTypes;
    // [[restrict]] por parametro; por omissao, usings restritos mantem a
    // restricao e tipos anonimos usam semelhanca estrutural.
    std::vector<bool> ParameterRestricted;
    // Quando definido, o ultimo parametro e um pack variadico homogeneo T[...]
    // passado na ABI como (T*, u64 length).
    std::optional<Type> VariadicElementType;
    // Verdadeiro para funcoes variadicas estilo C (...) importadas via cimport.
    bool IsVariadic = false;
    Abi CallingConvention = Abi::Cdecl;
    SourceLocation Location;
    bool IsExported = true;
};

}