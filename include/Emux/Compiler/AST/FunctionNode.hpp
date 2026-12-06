#pragma once

#include <vector>
#include <Emux/Compiler/AST/NodePtr.hpp>
#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AST/FunctionParameter.hpp>
#include <Emux/Compiler/Scope.hpp>

#include <Emux/Compiler/Token.hpp>

namespace Emux
{

// O nó de função
class FunctionNode : public Node
{
public:
    
    FunctionNode(
        const Token& returnType,
        const Token& name,
        const SourceLocation& location
    );

    FunctionNode(
        const Token& name,
        const SourceLocation& location
    );

    // Metadata
    Token ReturnType;  // Tipo de retorno
    std::vector<FunctionParameter> Parameters;  // Parâmetros

    // Parametros de tipo para funcoes genericas (templates): ex: 'T' em
    // 'global Ident<T>(T x) T'. Vazio em funcoes nao-genericas.
    std::vector<Token> TemplateParams;

    // Verdadeiro num clone concreto criado pela instanciacao de um template.
    // O corpo so pode ser analisado pelo dono, com as substituicoes de tipo
    // ativas, por isso AnalyzeBodies salta estes nos.
    bool IsTemplateInstance = false;

    bool IsTemplate() const
    {
        return !TemplateParams.empty();
    }

    // Visibilidade entre modulos: 'global' exporta, 'local' restringe ao
    // modulo/arquivo.
    bool IsExported = true;
};

} // namespace Emux
