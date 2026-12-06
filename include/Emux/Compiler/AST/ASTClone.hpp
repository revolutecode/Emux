#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AST/NodePtr.hpp>

#include <memory>

namespace Emux
{

class FunctionNode;

// Copia profunda de um no sintatico, sem anotacoes semanticas (EvaluatedType,
// FoldedValue, offsets de campo, etc.). Usada para instanciar funcoes genericas:
// cada instanciacao parte da arvore original e volta a ser analisada com os
// parametros de tipo concretos.
std::unique_ptr<Node> CloneNode(const Node& node);

// Copia profunda de uma funcao, incluindo parametros e corpo.
std::unique_ptr<FunctionNode> CloneFunction(const FunctionNode& function);

}
