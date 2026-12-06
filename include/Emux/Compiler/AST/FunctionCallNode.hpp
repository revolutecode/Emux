#pragma once
#include <vector>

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
};

}