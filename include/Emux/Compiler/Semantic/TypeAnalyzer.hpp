#pragma once

#include <cstdint>
#include <vector>

#include "Emux/Compiler/Semantic/TypeExpression.hpp"

namespace Emux
{

struct Module;

// Primeira passagem de analise de tipos, por modulo. Reconhece apenas os tipos
// obvios (primitivos, ponteiros e arrays de tamanho literal sobre eles) e
// guarda no TypeContext todas as expressoes encontradas, incluindo as
// diferidas (usings, structs, templates, typeof, ||, ternarios, where e
// constrangimentos). Nao emite diagnosticos: os nomes desconhecidos continuam
// a ser reportados pela analise semantica.
class TypeAnalyzer
{
public:
    // Corre sobre todos os modulos. A ordem nao importa porque cada modulo tem
    // o seu proprio TypeContext e esta passagem nao resolve nomes.
    static void AnalyzeAll(std::vector<Module>& modules, std::uint32_t pointerBits);
};

} // namespace Emux
