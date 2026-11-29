#pragma once

#include "Emux/Exir/Exir.hpp"

#include <vector>

namespace Emux
{
struct BuildModule;
}

namespace Emux::Exir
{

// Otimizador modular sobre a representacao Exir (TAC), executado apos o
// Lowering e antes do Generator, sem qualquer dependencia da AST.
class ExirOptimizer
{
public:
    // Nivel 0 nao altera o modulo; 1+ aplica os passes gerais em ponto fixo.
    static void Optimize(Module& module, int optLevel);

    // Otimiza todos os modulos fora da cache na colecao de build.
    static void Optimize(std::vector<Emux::BuildModule>& modules, int optLevel);
};

} // namespace Emux::Exir
