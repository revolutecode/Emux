#pragma once
#include <vector>
#include <memory>

#include <Emux/Compiler/AST/Node.hpp>

#include <Emux/Compiler/Token.hpp>
#include <Emux/Compiler/SourceLocation.hpp>

namespace Emux
{
	
class FunctionCallNode final: public Node
{
public:
	FunctionCallNode(
		const Token& name,
        const SourceLocation& location
	);

    // Argumentos de tipo de uma chamada generica, como escritos:
    // 'Ident<i32>(x)' guarda "i32" em TemplateArgs. A analise semantica
    // resolve-os, instancia a funcao e substitui Name pelo nome mangled.
    std::vector<Token> TemplateArgs;

    // Se verdadeiro, esta e uma chamada de metodo Go-style:
    // 'receiver.metodo(args)'. CalleeBase guarda o no base do MemberAccess
    // (o receiver) para que a semantica possa passar o receiver como primeiro
    // argumento da chamada.
    bool IsMethodCall = false;
    std::unique_ptr<Node> CalleeBase;
};

} // namespace Emux
