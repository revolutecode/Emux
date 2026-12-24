#include "Emux/Compiler/Semantic/TypeExpression.hpp"

#include <utility>

namespace Emux
{

TypeExpression TypeExpression::MakeName(std::string text)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Name;
    expression.Text = std::move(text);
    return expression;
}

TypeExpression TypeExpression::MakeAnyWidth(std::string letter)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::AnyWidth;
    expression.Text = std::move(letter);
    return expression;
}

TypeExpression TypeExpression::MakeTypeof(std::string expression)
{
    TypeExpression result;
    result.Kind = TypeExpressionKind::Typeof;
    result.Text = std::move(expression);
    return result;
}

TypeExpression TypeExpression::MakePointer(TypeExpression pointee)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Pointer;
    expression.Left = std::make_shared<TypeExpression>(std::move(pointee));
    return expression;
}

TypeExpression TypeExpression::MakeArray(TypeExpression element, std::string sizeText,
    std::uint32_t count)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Array;
    expression.Left = std::make_shared<TypeExpression>(std::move(element));
    expression.Text = std::move(sizeText);
    expression.ArrayCount = count;
    return expression;
}

TypeExpression TypeExpression::MakeAlternate(TypeExpression left, TypeExpression right)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Alternate;
    expression.Left = std::make_shared<TypeExpression>(std::move(left));
    expression.Right = std::make_shared<TypeExpression>(std::move(right));
    return expression;
}

TypeExpression TypeExpression::MakeConditional(std::string condition,
    TypeExpression thenExpression, TypeExpression elseExpression)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Conditional;
    expression.Text = std::move(condition);
    expression.Left = std::make_shared<TypeExpression>(std::move(thenExpression));
    expression.Right = std::make_shared<TypeExpression>(std::move(elseExpression));
    return expression;
}

TypeExpression TypeExpression::MakeWhere(TypeExpression type, std::string condition)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Where;
    expression.Left = std::make_shared<TypeExpression>(std::move(type));
    expression.Text = std::move(condition);
    return expression;
}

TypeExpression TypeExpression::MakeConstraint(std::string condition)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Constraint;
    expression.Text = std::move(condition);
    return expression;
}

TypeExpression TypeExpression::MakeGeneric(TypeExpression base, std::string argsText)
{
    TypeExpression expression;
    expression.Kind = TypeExpressionKind::Generic;
    expression.Left = std::make_shared<TypeExpression>(std::move(base));
    expression.Text = std::move(argsText);
    return expression;
}

std::string TypeExpression::ToString() const
{
    const std::string left = Left ? Left->ToString() : std::string{};
    const std::string right = Right ? Right->ToString() : std::string{};

    switch (Kind)
    {
        case TypeExpressionKind::Name:
            return Text;
        case TypeExpressionKind::AnyWidth:
            return Text + "(auto)";
        case TypeExpressionKind::Typeof:
            return "typeof(" + Text + ")";
        case TypeExpressionKind::Pointer:
            return left + "*";
        case TypeExpressionKind::Array:
            return left + "[" + (ArrayCount != 0 ? std::to_string(ArrayCount) : Text) + "]";
        case TypeExpressionKind::Alternate:
            return "(" + left + " || " + right + ")";
        case TypeExpressionKind::Conditional:
            return "(" + Text + " ? " + left + " : " + right + ")";
        case TypeExpressionKind::Where:
            return "(" + left + " where " + Text + ")";
        case TypeExpressionKind::Constraint:
            return "(" + Text + ")";
        case TypeExpressionKind::Generic:
            return left + Text;
    }

    return Text;
}

} // namespace Emux
