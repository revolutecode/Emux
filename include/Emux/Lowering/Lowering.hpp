#pragma once

#include "Emux/Lowering/LoweringContext.hpp"
#include "Emux/Compiler/AST/NodePtr.hpp"
#include "Emux/Compiler/Module.hpp"
#include "Emux/Compiler/Diagnostics.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Emux
{

class Program;
class Node;
class FunctionNode;
class FunctionCallNode;
class ReturnNode;
class DeclarationNode;
class AssignmentNode;
class BinaryNode;
class UnaryNode;
class EnumNode;
class IfNode;
class WhileNode;
class ForNode;
struct Type;
struct SemanticContext;

// Converte a AST tipada e as tabelas semanticas de um Module na Exir::Ir
// pronta para otimizacao e geracao de codigo. A IR e escrita diretamente em
// Module::Ir; o texto .exir fica em Module::IrText.
class Lowering
{
public:
    Lowering();
    ~Lowering();

    // Constroi module.Ir e module.IrText a partir de module.Frontend.AST.
    void Lower(Module& module, std::uint32_t pointerBits = 64);

    // Converte em paralelo todos os modulos nao reutilizados da cache.
    static bool LowerAll(
        std::vector<Module>& modules,
        std::uint32_t pointerBits,
        unsigned jobs,
        Diagnostics& diagnostics
    );

private:
    void LowerFunction(const FunctionNode& node);
    void LowerReturn(const ReturnNode& node);
    void LowerDeclaration(const DeclarationNode& node);
    void LowerEnum(const EnumNode& node);
    void LowerAssignment(const AssignmentNode& node);
    void LowerExpression(Node& node);
    void LowerStatements(const std::vector<NodePtr>& statements);
    void LowerIf(const IfNode& node);
    void LowerWhile(const WhileNode& node);
    void LowerFor(const ForNode& node);
    void LowerBreakContinue(const Node& node);

private:
    std::unique_ptr<LoweringContext> m_Context;
    const SemanticContext* m_Semantic = nullptr;
};

} // namespace Emux
