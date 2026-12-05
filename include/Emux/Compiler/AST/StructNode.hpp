#pragma once

#include <optional>
#include <vector>

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/Token.hpp>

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

// [[packed]] struct Nome { x:u24, y:u8 }. Name e a chave canonica
// 'escopo::nome'; os atributos da struct (packed/align/unrestrict) ficam em
// Attrs. A semantica calcula o layout e regista o tipo nominal.
// Replacement: 'struct Derived : Base { ... }' armazena o nome base em
// BaseName. Se presente, a semantica prefixa os campos de Base antes dos
// campos proprios de Derived (hierarquia sem vtable, Zero Runtime Bloat).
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

    // 'struct Derived : Base': nome da struct base, sem qualificador de escopo
    // resolvido ainda (pode ser 'Base' ou 'Scope::Base'). Vazio se nao houver.
    std::optional<Token> BaseName;

    // 'global struct' (ou struct sem keyword) e exportada entre modulos;
    // 'local struct' e privada ao modulo. Decidido pelo despacho de seccao.
    bool IsExported = true;
};

}