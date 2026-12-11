#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/AST/NodePtr.hpp>
#include <Emux/Compiler/Token.hpp>
#include <cstdint>

namespace Emux
{

// Onde a declaracao vive. O resto da gramatica '<nome> : <tipo> [= valor]' e
// igual nos dois casos, por isso existe um unico no.
enum class StorageClass
{
    Global, // regiao estatica: .rdata, .data ou .bss
    Local   // slot da frame da funcao
};

class DeclarationNode final : public Node
{
public:

    DeclarationNode(
        StorageClass storage,
        const SourceLocation& location
    )
        :
        Node(
            NodeType::Declaration,
            location
        ),
        Storage(storage)
    {
    }

    // Token do tipo escrito (ParseTypeToken); o tipo resolvido fica em
    // EvaluatedType depois da analise semantica.
    Token Type;

    StorageClass Storage;

    // Visibilidade entre modulos. O prefixo 'local' na seccao torna a
    // declaracao privada; 'global' (ou a ausencia de prefixo num local de
    // corpo, onde isto nao se aplica) deixa-a exportada.
    bool IsExported = true;

    // Para VLAs (ex.: local a : i32[n]): expressao de contagem e tamanho de
    // cada elemento em bytes. Nulo em declaracoes de tamanho fixo.
    NodePtr VlaCountExpr;
    std::uint32_t VlaElementBytes = 0;
};

}
