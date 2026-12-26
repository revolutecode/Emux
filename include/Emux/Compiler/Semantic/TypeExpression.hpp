#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

// Forma de tamanho de um array numa expressao de tipo:
//   Fixed:    T[N]      (literal inteiro positivo em ArrayCount)
//   Expr:     T[expr]   (expressao comptime ou runtime em Text)
//   Auto:     T[auto]   (tamanho inferido do inicializador / slice em parametro)
//   Variadic: T[...]    (pack variadico passado achatado no call site)
enum class ArraySizeKind : std::uint8_t
{
    Fixed,
    Expr,
    Auto,
    Variadic
};

// Forma sintatica de uma expressao de tipo escrita na fonte. Nesta fase a
// expressao e apenas classificada e guardada no TypeContext; a resolucao
// semantica (typeof, ||, ternarios, where) acontece nas fases seguintes
// (TypeAnalyzer(2) e ComptimeResolver).
enum class TypeExpressionKind : std::uint8_t
{
    // Identificador simples ou qualificado ('i32' nao chega aqui; 'T',
    // 'Math::Pair', 'Row[2]' depois de separado, etc.).
    Name,
    // auto: qualquer tipo (usado em auto[...], inferencia, packs heterogeneos).
    Any,
    // u/i/f/q/b(auto): classe de tipo com qualquer largura.
    AnyWidth,
    // typeof(expr): tipo de uma expressao.
    Typeof,
    // <expr>*
    Pointer,
    // <expr>[N], <expr>[expr], <expr>[auto] ou <expr>[...]
    Array,
    // ^(param1, param2, ...) ret
    FunctionPointer,
    // <expr> || <expr>: decisao em tempo de compilacao (nao e uma uniao).
    Alternate,
    // <cond> ? <expr> : <expr>
    Conditional,
    // <expr> where <cond>
    Where,
    // <Tipo<Arg1, Arg2, ...>>: tipo generico (ex: atomic<i32>, future<T>).
    // Left e o tipo base; Text guarda os argumentos entre '<' e '>'.
    Generic,
    // Constrangimento implicito `T > 32`: produz T quando a condicao e
    // verdadeira e fica desconhecido quando e falsa. O texto guarda a condicao
    // completa tal como escrita.
    Constraint
};

struct TypeExpression
{
    TypeExpressionKind Kind = TypeExpressionKind::Name;

    // Nome/tipo literal para Name e AnyWidth (a letra da classe); texto da
    // expressao para Typeof e condicao para Where/Conditional.
    std::string Text;

    // Filhos por forma:
    //   Pointer:     Left = pointee
    //   Array:       Left = elemento
    //   Alternate:   Left, Right = alternativas
    //   Conditional: Left = resultado-verdadeiro; Right = resultado-falso;
    //                Text = condicao
    //   Where:       Left = tipo; Text = condicao
    std::shared_ptr<TypeExpression> Left;
    std::shared_ptr<TypeExpression> Right;

    // Numero de elementos de Array quando o tamanho e um literal.
    std::uint32_t ArrayCount = 0;

    // Semantica do tamanho quando Kind == Array.
    ArraySizeKind ArrayKind = ArraySizeKind::Fixed;

    // Tipos dos parametros quando Kind == FunctionPointer (Left guarda o retorno).
    std::vector<TypeExpression> Params;

    bool IsEmpty() const
    {
        return Kind == TypeExpressionKind::Name && Text.empty();
    }

    static TypeExpression MakeName(std::string text);
    static TypeExpression MakeAny();
    static TypeExpression MakeAnyWidth(std::string letter);
    static TypeExpression MakeTypeof(std::string expression);
    static TypeExpression MakePointer(TypeExpression pointee);
    static TypeExpression MakeArray(TypeExpression element, std::string sizeText = {},
        std::uint32_t count = 0, ArraySizeKind sizeKind = ArraySizeKind::Fixed);
    static TypeExpression MakeFunctionPointer(std::vector<TypeExpression> params,
        TypeExpression returnType);
    static TypeExpression MakeAlternate(TypeExpression left, TypeExpression right);
    static TypeExpression MakeConditional(std::string condition,
        TypeExpression thenExpression, TypeExpression elseExpression);
    static TypeExpression MakeWhere(TypeExpression type, std::string condition);
    static TypeExpression MakeConstraint(std::string condition);
    static TypeExpression MakeGeneric(TypeExpression base, std::string argsText);

    // Texto canonico para diagnosticos e para o dump da arvore de tipos.
    std::string ToString() const;
};

} // namespace Emux
