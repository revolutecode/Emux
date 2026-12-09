#pragma once

#include <string_view>

#include "TypeExpression.hpp"

namespace Emux
{

// Decompoe o texto de um tipo nas formas de expressao de tipo aceites pela
// linguagem. Apenas classifica sintaticamente: nao resolve nomes, nao avalia
// condicoes e nao verifica larguras. A resolucao e das fases seguintes.
class TypeExpressionParser
{
public:
    static TypeExpression Parse(std::string_view text);
};

} // namespace Emux
