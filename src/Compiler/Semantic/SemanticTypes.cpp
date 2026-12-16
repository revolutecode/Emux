#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>

#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/AST/ControlFlowNodes.hpp>
#include <Emux/Compiler/AST/DeclarationNode.hpp>
#include <Emux/Compiler/AST/EnumNode.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/UsingNode.hpp>
#include <Emux/Compiler/DiagnosticCode.hpp>
#include <Emux/Compiler/Semantic/ComptimeResolver.hpp>
#include <Emux/Compiler/Semantic/SemanticSupport.hpp>
#include <Emux/Compiler/Semantic/StructLayout.hpp>
#include <Emux/Compiler/Semantic/TypeAnalyzer.hpp>
#include <Emux/Compiler/Semantic/TypeContext.hpp>
#include <Emux/Compiler/Semantic/TypeExpression.hpp>
#include <Emux/Compiler/Semantic/TypeExpressionParser.hpp>
#include <Emux/Compiler/Semantic/TypeParser.hpp>
#include <Emux/Compiler/Parser/Parser.hpp>
#include <Emux/Compiler/Comptime/ComptimeValue.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace Emux
{

std::optional<Type> SemanticAnalyzer::ResolveAlias(
    const std::string& key,
    int depth,
    std::optional<SourceLocation> useLoc
)
{
    return m_TypeAnalyzer.ResolveAlias(key, depth, useLoc);
}

std::optional<Type> SemanticAnalyzer::ResolveNamedType(
    std::string_view name,
    const std::string& scope,
    std::optional<SourceLocation> useLoc
)
{
    return m_TypeAnalyzer.ResolveNamedType(name, scope, useLoc);
}

std::optional<Type> SemanticAnalyzer::ResolveType(
    std::string_view text,
    const std::string& scope,
    std::optional<SourceLocation> loc
)
{
    const std::string resolvedScope = scope.empty() ? m_CurrentScopePrefix : scope;
    return m_TypeAnalyzer.ResolveType(text, scope, loc,
        [this, resolvedScope](std::string_view exprText) -> std::optional<Type>
        {
            NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, resolvedScope);
            if (!expr) return std::nullopt;
            const Type t = AnalyzeExpression(*expr);
            if (!t.IsValid()) return std::nullopt;
            return t;
        });
}

std::optional<Type> SemanticAnalyzer::ResolveTypeExpressionWithWidths(
    const TypeExpression& expr,
    const std::string& scope
)
{
    ComptimeResolver::Context ctx = MakeComptimeContext(scope);
    return m_TypeAnalyzer.ResolveTypeExpressionWithWidths(expr, ctx);
}

Type SemanticAnalyzer::ResolveDeferredTypes(const Type& type) const
{
    return m_TypeAnalyzer.ResolveDeferredTypes(type);
}

Type SemanticAnalyzer::ResolveDeferredWithHint(
    const Type& type,
    const Type& hint,
    Node* node
)
{
    return m_TypeAnalyzer.ResolveDeferredWithHint(type, hint, node);
}

void SemanticAnalyzer::UnifyDeferredType(
    SourceLocation loc,
    const Type& concrete
){
    m_TypeAnalyzer.UnifyDeferredType(loc, concrete);
}

bool SemanticAnalyzer::UnifyDeferredWithLiteral(
    SourceLocation loc,
    const std::string& pattern,
    const BigInt& value
){
    return m_TypeAnalyzer.UnifyDeferredWithLiteral(loc, pattern, value);
}

TypeAnalyzer::ResolveContext SemanticAnalyzer::MakeTypeResolverContext(
    std::string_view scopePrefix
)
{
    return m_TypeAnalyzer.MakeTypeResolverContext(scopePrefix);
}

ComptimeResolver::Context SemanticAnalyzer::MakeComptimeContext(
    std::string_view scopePrefix
)
{
    const std::string scope = scopePrefix.empty() ? m_CurrentScopePrefix : std::string(scopePrefix);
    return m_TypeAnalyzer.MakeComptimeContext(scopePrefix,
        [this, scope](std::string_view exprText) -> std::optional<Type>
        {
            NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, scope);
            if (!expr) return std::nullopt;
            const Type t = AnalyzeExpression(*expr);
            if (!t.IsValid()) return std::nullopt;
            return t;
        },
        [this, scope](const Node* node) -> std::optional<Type>
        {
            if (!node) return std::nullopt;
            if (node->GetType() == NodeType::VariableCall)
            {
                const auto& var = static_cast<const VariableCallNode&>(*node);
                if (const auto t = ResolveType(var.Name.Text, scope); t && t->IsValid())
                {
                    return t;
                }
            }
            const Type t = AnalyzeExpression(*const_cast<Node*>(node));
            if (!t.IsValid()) return std::nullopt;
            return t;
        }
    );
}

void SemanticAnalyzer::RegisterEnums()
{
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Enum)
        {
            continue;
        }

        AnalyzeEnum(*static_cast<EnumNode*>(child));
    }
}

void SemanticAnalyzer::RegisterStructs()
{
    m_TypeAnalyzer.RegisterStructs(m_Program);
}

void SemanticAnalyzer::ComputeStructLayout(
    StructNode& node
)
{
    m_TypeAnalyzer.ComputeStructLayout(node);
}

bool SemanticAnalyzer::IsStructType(
    const Type& type
) const
{
    return Emux::IsStructType(m_Semantic, type);
}

const StructInfo* SemanticAnalyzer::FindStruct(
    const Type& type
) const
{
    return Emux::FindStruct(m_Semantic, type);
}

bool SemanticAnalyzer::StructsCompatible(
    const Type& dst,
    const Type& src
) const
{
    return Emux::StructsCompatible(m_Semantic, dst, src);
}

} // namespace Emux
