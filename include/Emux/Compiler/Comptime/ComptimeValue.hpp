#pragma once

#include <cstdint>
#include <optional>

#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/Semantic/Type.hpp>
#include <Emux/Compiler/Token.hpp>
#include <Emux/Utilities/BigInt.hpp>

namespace Emux
{

class Node;

// Um valor em tempo de compilacao com conhecimento do seu tipo alvo.
//
// Este e o nucleo de tudo o que decide valores, larguras e dobra de constantes.
// A semantica nao deve tomar essas decisoes: ela constroi um ComptimeValue e
// delega aqui. O ComptimeResolver parte desta base e escolhe tambem tipos,
// caminhos de `||` e condicoes de template.
//
// A semantica so pode *consultar* valores (EvaluateConstExpr) e refinar o tipo
// de uma constante larga (RefineConstantType). Escrever FoldedValue na AST e
// otimizacao: fica para o lowering, que consulta EvaluateConstExpr quando
// precisa de materializar a constante.
//
// As funcoes livres mantidas abaixo (FitsLiteral, EvaluateConstExpr, etc.) sao
// wrappers finos sobre esta classe para nao quebrar chamadas existentes;
//
class ComptimeValue
{
public:
    // Valor arbitraramente grande e o tipo alvo/contexto (pode ser invalido
    // quando o tipo ainda nao e conhecido).
    BigInt value;
    Type type;

    ComptimeValue() = default;
    ComptimeValue(BigInt v, Type t = Type::MakeInvalid())
        : value(std::move(v)), type(std::move(t)) {}

    // Constrói a partir de um nó literal da AST.
    static ComptimeValue FromLiteral(const Node& node);

    // Propriedades
    const BigInt& getValue() const { return value; }
    const Type& getType() const { return type; }
    bool isValid() const { return type.IsValid(); }
    bool isInteger() const { return type.IsValid() && type.IsInteger(); }
    bool isZero() const { return value.IsZero(); }
    bool isNegative() const { return value.IsNegative(); }

    // Cabe na representacao do tipo alvo?
    bool fits(const Type& target) const;

    // Cabe num ponto fixo q<bits>.<scale>?
    bool fitsFixed(const Type& target) const;

    // Cabe num float fN sem arredondamento?
    bool fitsFloat(const Type& target) const;

    // Menor tipo inteiro que representa o valor exatamente.
    Type minimalType() const;

    // Aplica a semantica de largura fixa: resultado modulo 2^bits, como em
    // runtime.
    ComptimeValue wrapped(const Type& target) const;

    // Aritmetica binaria com outro ComptimeValue (mesmo tipo alvo).
    std::optional<ComptimeValue> apply(
        BinaryOperation op,
        const ComptimeValue& other
    ) const;

    // Operacao unaria.
    std::optional<ComptimeValue> unary(UnaryOperation op) const;

    // Dobra uma subarvore constante (literal, binario ou unario).
    static std::optional<ComptimeValue> Fold(const Node& node);

    // Inteiro constante zero: o unico valor que converte implicitamente para
    // ponteiro.
    static bool IsNullPointer(const Node& node);
};

// --- Wrappers finos sobre ComptimeValue (mantidos para compatibilidade) ---

bool FitsLiteral(const Type& type, std::int64_t value);
bool FitsLiteral(const Type& type, const BigInt& value);

bool FitsFixedLiteral(const Type& type, const BigInt& value);
bool FitsFloatLiteral(const Type& type, const BigInt& value);

std::optional<std::int64_t> LiteralValueOf(const Node& node);
std::optional<BigInt> LiteralBigValueOf(const Node& node);
std::optional<BigInt> ParseNumberLiteral(const Token& value);

bool IsDecimalLiteralNode(const Node& node);
bool ResolveDecimalLiteral(Node& node, const Type& target);

Type MinimalTypeForValue(const BigInt& value);
bool IsWideInteger(const Type& type);
bool RequiresX64Runtime(const Type& type);

bool IsReinterpretationConversion(const Type& to, const Type& from);
bool IsSignednessMismatch(const Type& to, const Type& from);

BigInt WrapValue(const BigInt& value, const Type& type);

std::optional<BigInt> ApplyBinaryConst(
    BinaryOperation operation,
    const BigInt& leftValue,
    const BigInt& rightValue,
    const Type& type
);

std::optional<BigInt> ApplyUnaryConst(
    UnaryOperation operation,
    const BigInt& value,
    const Type& type
);

std::optional<BigInt> EvaluateConstExpr(const Node& node);

bool IsNullPointerConstant(const Node& node);

// Refina o tipo de uma constante inteira larga (Bits > 64) para o tipo minimo
// que representa o valor. E uma regra de tipagem (o literal minimo ja nasce
// assim); nao escreve FoldedValue, por isso nao e otimizacao.
void RefineConstantType(Node& node);

// Anota FoldedValue na AST para o lowering emitir a constante sem descer aos
// filhos. So o lowering/otimizador a deve chamar, depois da semantica.
void FoldConstant(Node& node);

} // namespace Emux
