#pragma once

#include <Emux/Compiler/AST/Node.hpp>
#include <Emux/Compiler/Token.hpp>
#include <Emux/Compiler/Semantic/Type.hpp>
#include <string>

namespace Emux
{

// Tipo de construcao de concorrencia representada por um ConcurrencyNode.
enum class ConcurrencyKind
{
    // lock mtx { bloco }: adquire mutex mtx e executa o bloco.
    // Children[0] = expressao do mutex; Children[1] = bloco.
    Lock,
    // unlock mtx: libera o mutex mtx.
    // Children[0] = expressao do mutex.
    Unlock,
    // thread f(args): spawn de thread imediato, retorna future<T>.
    // Children[0] = expressao da funcao; Children[1..] = argumentos.
    ThreadSpawn,
    // yield: cede controle ao scheduler (backend intrinsic).
    // Sem filhos.
    Yield
};

// Unificacao de LockNode, UnlockNode, ThreadSpawnNode e YieldNode em um
// unico no com enum + children, simplificando o AST e o lowering.
class ConcurrencyNode final : public Node
{
public:
    ConcurrencyNode(
        ConcurrencyKind kind,
        const SourceLocation& location
    ):
        Node(NodeType::Concurrency, location),
        m_Kind(kind)
    {
    }

    ConcurrencyKind GetKind() const
    {
        return m_Kind;
    }

    // Metadados preenchidos pela semantica para lock estrutural (Q20):
    //   lock expr { .metodo(...) }
    // quando 'expr' e uma struct (ou ponteiro) com metodos lock() e unlock().
    bool IsStructLock = false;
    bool LockTakesPointer = false;
    bool UnlockOnGuard = false;
    bool UnlockTakesPointer = false;
    std::string LockFuncName;
    std::string UnlockFuncName;
    std::string GuardLocalName;
    Type GuardType;

private:
    ConcurrencyKind m_Kind;
};

} // namespace Emux
