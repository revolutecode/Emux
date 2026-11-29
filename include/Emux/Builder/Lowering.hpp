#pragma once

#include "Emux/Builder/IRContext.hpp"
#include "Emux/Compiler/AST/NodePtr.hpp"
#include "Emux/Compiler/BuildModule.hpp"
#include "Emux/Compiler/Diagnostics.hpp"
#include "Emux/Compiler/Semantic/FunctionSignature.hpp"
#include "Emux/Compiler/Semantic/ImportInfo.hpp"
#include "Emux/Exir/Exir.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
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

// Converte a AST tipada e o contexto semantico de um modulo na representacao
// Exir pronta para otimizacao e geracao de codigo.
class Lowering
{
public:
    Lowering();
    ~Lowering();

    // Retorna o Modulo Exir nativo construido em memoria.
    std::unique_ptr<Exir::Module> LowerModule(
        const Program& program,
        const std::unordered_map<std::string, Type>* globalVariables,
        const std::unordered_map<std::string, ImportInfo>* imports = nullptr,
        const std::unordered_map<std::string, FunctionSignature>* functions = nullptr,
        std::uint32_t pointerBits = 64
    );

    // Converte em paralelo todos os modulos nao reutilizados da cache.
    static bool Lower(
        std::vector<BuildModule>& modules,
        std::uint32_t pointerBits,
        unsigned jobs,
        Diagnostics& diagnostics
    );

    // Compatibilidade: exporta o modulo como texto .exir para debug.
    std::string LowerToText(
        const Program& program,
        const std::unordered_map<std::string, Type>* globalVariables,
        const std::unordered_map<std::string, ImportInfo>* imports = nullptr,
        const std::unordered_map<std::string, FunctionSignature>* functions = nullptr,
        std::uint32_t pointerBits = 64
    );

private:
    void BuildFunction(const FunctionNode& node);
    void BuildExport(const Node& node, std::string_view irName, std::string_view rawName);
    void BuildReturn(const ReturnNode& node);
    void BuildDeclaration(const DeclarationNode& node);
    void BuildEnum(const EnumNode& node);
    void BuildAssignment(const AssignmentNode& node);
    void BuildExpression(Node& node);
    void BuildStatements(const std::vector<NodePtr>& statements);
    void BuildIf(const IfNode& node);
    void BuildWhile(const WhileNode& node);
    void BuildFor(const ForNode& node);
    void BuildBreakContinue(const Node& node);

private:
    std::unique_ptr<IRContext> m_Context;
};

} // namespace Emux
