#pragma once

#include <optional>
#include <vector>

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/Token.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>

namespace Emux
{

// Campo escrito na fonte: 'nome : tipo'. O tipo resolvido e o offset calculado
// vivem no StructInfo do SemanticContext, nao aqui. Attrs guarda o [[align(N)]]
// por campo.
struct StructFieldDecl
{
    Token Name;
    Token Type;
    AttrList Attrs;
};

// Metodo Go-style: 'func (s: Struct) nome(params) ret { body }'.
// Receiver pode ser valor ('s: Struct') ou ponteiro ('s: Struct*').
struct MethodDecl
{
    Token ReceiverName;   // ex: 's'
    Token ReceiverType;   // ex: 'Struct' ou 'Struct*'
    bool IsPointerReceiver = false;
    std::unique_ptr<FunctionNode> Function;  // corpo do metodo
};

// [[packed]] struct Nome { x:u24, y:u8 }. Name e a chave canonica
// 'escopo::nome'; os atributos da struct (packed/align/unrestrict) ficam em
// Attrs. A semantica calcula o layout e regista o tipo nominal.
// Replacement: 'struct Derived replace Base { ... }' armazena o nome base em
// BaseName. Se presente, a semantica prefixa os campos de Base antes dos
// campos proprios de Derived (hierarquia sem vtable, Zero Runtime Bloat).
// Metodos Go-style sao armazenados em Methods.
class StructNode final : public Node
{
public:
    StructNode(
        const SourceLocation& location
    ):
        Node(NodeType::Struct, location)
    {
    }

    std::vector<StructFieldDecl> Fields;

    // Parametros de tipo generico (ex.: 'struct vec<T> { ... }').
    std::vector<Token> TemplateParams;

    bool IsTemplate() const
    {
        return !TemplateParams.empty();
    }

    // 'struct Derived replace Base': nome da struct base, sem qualificador de
    // escopo resolvido ainda (pode ser 'Base' ou 'Scope::Base'). Vazio se nao
    // houver replacement.
    std::optional<Token> BaseName;

    // Metodos Go-style associados a esta struct.
    std::vector<MethodDecl> Methods;

    // 'global struct' (ou struct sem keyword) e exportada entre modulos;
    // 'local struct' e privada ao modulo. Decidido pelo despacho de seccao.
    bool IsExported = true;
};

} // namespace Emux
