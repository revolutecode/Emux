#include <Emux/Compiler/Semantic/SemanticAnalyzer.hpp>
#include <Emux/Compiler/AttrList.hpp>
#include <Emux/Compiler/AST/ConcurrencyNode.hpp>
#include <Emux/Compiler/AST/ASTClone.hpp>
#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/CastNode.hpp>
#include <Emux/Compiler/AST/ControlFlowNodes.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/LiteralNode.hpp>
#include <Emux/Compiler/AST/MemberAccessNode.hpp>
#include <Emux/Compiler/AST/ReturnNode.hpp>
#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/AST/SizeNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/UsingNode.hpp>
#include <Emux/Compiler/Semantic/TypeExpressionParser.hpp>
#include <Emux/Compiler/Parser/Parser.hpp>
#include <Emux/Compiler/Semantic/SemanticSupport.hpp>
#include <Emux/Compiler/Semantic/SymbolTable.hpp>
#include <Emux/Compiler/Comptime/ComptimeValue.hpp>
#include <Emux/Utilities/BigInt.hpp>
#include <Emux/Utilities/NumericLiteral.hpp>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Emux
{

namespace
{

// Localizacao da ocorrencia diferida (i(auto)/u(auto)/etc.) quando o tipo e
// um Deferred direto ou um using (Nominal) que o embrulha.
std::optional<SourceLocation> PendingDeferredLocation(const Type& type)
{
    if (type.IsDeferred())
    {
        return type.DeferredLoc;
    }

    if (type.IsNominal() && type.SubType && type.SubType->IsDeferred())
    {
        return type.SubType->DeferredLoc;
    }

    return std::nullopt;
}

// Tipo Deferred em si (direto ou dentro de um using).
const Type& PendingDeferredType(const Type& type)
{
    if (type.IsDeferred())
    {
        return type;
    }

    return *type.SubType;
}

// Valor de um literal numerico, aceitando o prefixo unario '-'.
std::optional<BigInt> LiteralValueOf(const Node* init)
{
    if (!init)
    {
        return std::nullopt;
    }

    bool negated = false;

    if (init->GetType() == NodeType::Unary)
    {
        const auto& un = static_cast<const UnaryNode&>(*init);
        if (un.Operation != UnaryOperation::Neg || un.Children.empty())
        {
            return std::nullopt;
        }

        negated = true;
        init = un.Children[0].get();
    }

    if (!init || init->GetType() != NodeType::Literal)
    {
        return std::nullopt;
    }

    const auto& lit = static_cast<const LiteralNode&>(*init);
    if (lit.Value.Type != TokenType::Number)
    {
        return std::nullopt;
    }

    auto numeric = ParseNumberLiteral(lit.Value);
    if (!numeric.has_value())
    {
        return std::nullopt;
    }

    return negated ? -*numeric : *numeric;
}

} // namespace



SemanticAnalyzer::SemanticAnalyzer(
    Program& program,
    SemanticContext& semantic,
    Diagnostics& diagnostics,
    std::uint32_t pointerBits,
    TypeContext* types
):
    m_Program(program),
    m_Semantic(semantic),
    m_Diagnostics(diagnostics),
    m_PointerBits(pointerBits),
    m_Types(types),
    m_TypeAnalyzer(semantic, diagnostics, pointerBits, types, &m_Program)
{
}


void SemanticAnalyzer::RegisterTypeAliases()
{
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Using)
        {
            continue;
        }

        UsingNode& alias = static_cast<UsingNode&>(*child);
        const std::string key = alias.Name.Text;

        const auto separator = key.rfind("::");
        const std::string simple = separator == std::string::npos
            ? key
            : key.substr(separator + 2);

        if (simple == "bool" || simple == "usize" || simple == "isize" ||
            simple == "uptr" || simple == "iptr")
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                alias.Name.Location,
                "Type alias '" + alias.Name.Text + "' cannot redefine a built-in type."
            );
            continue;
        }

        if (m_Semantic.TypeAliases.contains(key) || m_Semantic.ResolvedTypes.contains(key))
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0202_RedeclaredSymbol,
                DiagnosticLevel::Error,
                alias.Name.Location,
                "Type alias '" + alias.Name.Text + "' already defined."
            );
            continue;
        }

        TypeAliasDefinition definition;
        definition.Name = alias.Name.Text;
        definition.Target = alias.Type.Text;
        definition.Scope = ScopePrefixOf(alias.Name.Text);
        definition.Unrestricted =
            alias.Attrs.BoolValue(AttrId::Restrict) == false;
        definition.IsConst = alias.Attrs.Has(AttrId::Const);
        definition.Location = alias.Name.Location;

        m_Semantic.TypeAliases.emplace(key, std::move(definition));
    }
}


Type SemanticAnalyzer::AnalyzeMember(
    MemberAccessNode& node
)
{
    if (node.Children.empty() || !node.Children[0])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    Type baseType = AnalyzeExpression(*node.Children[0]);
    if (baseType.IsPointer() && baseType.Pointee())
    {
        baseType = *baseType.Pointee();
    }

    // Propriedade .length para arrays fixos: devolve o numero de elementos (u64).
    if (baseType.IsArray() && node.FieldName.Text == "length")
    {
        node.EvaluatedType = Type::MakeUnsigned(64);
        node.FoldedValue = BigInt::FromUInt64(baseType.ElementCount);
        return node.EvaluatedType;
    }

    // Propriedade .length para VLAs e parametros variadicos T[...]: valor em runtime (u64).
    if (node.FieldName.Text == "length" &&
        node.Children[0]->GetType() == NodeType::VariableCall)
    {
        const std::string& varName =
            static_cast<const VariableCallNode&>(*node.Children[0]).Name.Text;
        if (m_VlaVariables.contains(varName))
        {
            node.EvaluatedType = Type::MakeUnsigned(64);
            return node.EvaluatedType;
        }
    }

    const StructInfo* info = FindStruct(baseType);

    if (!info || !info->LaidOut)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Cannot access field '" + node.FieldName.Text + "' on '" +
            baseType.DisplayName() + "'; expected a struct."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    const StructField* field = nullptr;
    for (const auto& candidate : info->Fields)
    {
        if (candidate.Name == node.FieldName.Text)
        {
            field = &candidate;
            break;
        }
    }

    if (!field)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.FieldName.Location,
            "Struct '" + info->Name + "' has no field '" + node.FieldName.Text + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    node.FieldOffsetBytes = field->OffsetBytes;
    node.EvaluatedType = field->Ty;
    return node.EvaluatedType;
}

bool SemanticAnalyzer::AnalyzeAggregate(
    AggregateNode& node,
    const Type& structType
)
{
    // Inicializador agregado para arrays: { e0, e1, ... }
    if (structType.IsArray() && structType.SubType)
    {
        node.EvaluatedType = structType;
        if (node.Children.size() > structType.ElementCount)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Array initializer has " + std::to_string(node.Children.size()) +
                " element(s) but array has capacity " +
                std::to_string(structType.ElementCount) + "."
            );
            return false;
        }

        const Type& elemTy = *structType.SubType;
        const std::uint32_t elemBytes = elemTy.GetByteSize();
        bool ok = true;
        node.FieldOffsets.clear();
        node.FieldTypes.clear();

        for (std::size_t i = 0; i < node.Children.size(); ++i)
        {
            Node& element = *node.Children[i];
            node.FieldOffsets.push_back(static_cast<std::uint32_t>(i) * elemBytes);
            node.FieldTypes.push_back(elemTy);

            if (element.GetType() == NodeType::Aggregate)
            {
                ok = AnalyzeAggregate(static_cast<AggregateNode&>(element), elemTy) && ok;
                continue;
            }

            const Type elemInitTy = AnalyzeExpression(element);
            if (!elemInitTy.IsValid())
            {
                ok = false;
            }
        }
        return ok;
    }

    const StructInfo* info = FindStruct(structType);
    if (!info || !info->LaidOut)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Aggregate initializer requires a struct type; got '" +
            structType.DisplayName() + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return false;
    }

    node.EvaluatedType = structType;

    if (node.Children.size() != info->Fields.size())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Aggregate has " + std::to_string(node.Children.size()) +
            " element(s) but struct '" + info->Name + "' has " +
            std::to_string(info->Fields.size()) + " field(s)."
        );
        return false;
    }

    bool ok = true;
    node.FieldOffsets.clear();
    node.FieldTypes.clear();

    for (std::size_t i = 0; i < info->Fields.size(); ++i)
    {
        const StructField& field = info->Fields[i];
        Node& element = *node.Children[i];

        node.FieldOffsets.push_back(field.OffsetBytes);
        node.FieldTypes.push_back(field.Ty);

        // Campo struct: aceita um agregado aninhado ou a copia de uma struct
        // compativel (nominal, ou estrutural com [[restrict(off)]]).
        if (IsStructType(field.Ty))
        {
            if (element.GetType() == NodeType::Aggregate)
            {
                ok = AnalyzeAggregate(static_cast<AggregateNode&>(element), field.Ty) && ok;
                continue;
            }

            if (element.GetType() == NodeType::VariableCall)
            {
                auto& var = static_cast<VariableCallNode&>(element);
                        const auto found = m_Semantic.Variables.find(var.Name.Text);

                if (found != m_Semantic.Variables.end() && IsStructType(found->second))
                {
                    var.EvaluatedType = found->second;

                    if (!StructsCompatible(field.Ty, found->second))
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            element.GetLocation(),
                            "Cannot initialize field '" + field.Name + "' from '" +
                            var.Name.Text + "'; distinct struct types need [[restrict(off)]] "
                            "for structural equivalence."
                        );
                        ok = false;
                    }
                    else if (found->second.GetByteSize() > field.Ty.GetByteSize())
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            element.GetLocation(),
                            "Struct '" + var.Name.Text + "' of " +
                            std::to_string(found->second.GetByteSize()) +
                            " bytes does not fit in field '" + field.Name + "' of " +
                            std::to_string(field.Ty.GetByteSize()) + " bytes."
                        );
                        ok = false;
                    }
                    continue;
                }
            }

            AnalyzeExpression(element);
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.GetLocation(),
                "Field '" + field.Name + "' is a struct; expected '{ .. }' or a "
                "compatible struct variable."
            );
            ok = false;
            continue;
        }

        // Campo escalar: mesma verificacao de encaixe dos locais (intervalo de
        // constantes, sinal e reinterpretacao), com o tipo do campo como alvo.
        Type exprType = AnalyzeExpression(element);

        if (field.Ty.IsValid() && IsDecimalLiteralNode(element) &&
            ResolveDecimalLiteral(element, field.Ty))
        {
            exprType = field.Ty;
        }

        if (!exprType.IsValid() || exprType.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.GetLocation(),
                "Cannot initialize field '" + field.Name + "' with this expression."
            );
            ok = false;
            continue;
        }

        bool compatible = field.Ty.CanAssignFrom(exprType);

        if (!compatible && field.Ty.IsPointer() && exprType.IsInteger() &&
            IsNullPointerConstant(element))
        {
            compatible = true;
        }

        bool outOfRange = false;
        bool constantFits = false;
        if (field.Ty.IsNumeric())
        {
            if (const auto value = EvaluateConstExpr(element); value.has_value())
            {
                constantFits = FitsLiteral(field.Ty, *value);

                if (!constantFits)
                {
                    compatible = false;
                    outOfRange = true;
                }
            }
        }

        if (!compatible)
        {
            if (outOfRange)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    element.GetLocation(),
                    "Constant value does not fit in type '" + field.Ty.DisplayName() +
                    "' for field '" + field.Name + "'."
                );
                ok = false;
            }
            else
            {
                const DiagnosticLevel level =
                    IsReinterpretationConversion(field.Ty, exprType)
                        ? DiagnosticLevel::Error
                        : DiagnosticLevel::Warning;

                m_Diagnostics.Add(
                    level,
                    element.GetLocation(),
                    "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                    field.Ty.DisplayName() + "' in aggregate field '" + field.Name + "'."
                );

                if (level == DiagnosticLevel::Error)
                {
                    ok = false;
                }
            }
        }
        else if (IsSignednessMismatch(field.Ty, exprType) && !constantFits)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.GetLocation(),
                "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                field.Ty.DisplayName() + "' reinterprets the value; use an explicit cast."
            );
            ok = false;
        }
    }

    return ok;
}

std::optional<std::string> SemanticAnalyzer::ResolveEnumElement(
    const std::string& name
) const
{
    if (m_Semantic.EnumElements.contains(name))
    {
        return name;
    }

    // Dentro do proprio enum o parser qualifica com o escopo ('main::A'), mas o
    // elemento vive em 'main::mixed::A'. Tenta-se primeiro o enum em analise.
    if (!m_CurrentEnumKey.empty())
    {
        const auto separator = name.rfind("::");
        const std::string key = m_CurrentEnumKey + "::" +
            (separator == std::string::npos ? name : name.substr(separator + 2));

        if (m_Semantic.EnumElements.contains(key))
        {
            return key;
        }
    }

    // 'Color::Red' chega do parser como 'color::Red', sem o escopo do enum.
    // Aceita-se quando o sufixo identifica um unico elemento.
    const std::string suffix = "::" + name;
    std::optional<std::string> unique;

    for (const auto& [key, info] : m_Semantic.EnumElements)
    {
        (void)info;

        if (key.size() <= suffix.size() ||
            key.compare(key.size() - suffix.size(), suffix.size(), suffix) != 0)
        {
            continue;
        }

        if (unique.has_value())
        {
            return std::nullopt; // ambiguo entre escopos
        }

        unique = key;
    }

    return unique;
}

void SemanticAnalyzer::AnalyzeEnum(
    EnumNode& node
)
{
    // Nomeado: 'escopo::nome'. Anonimo: a chave e apenas o escopo, e os
    // elementos ficam diretamente nele.
    const std::string enumKey = node.Name.Text;
    const std::string scope = node.IsAnonymous ? enumKey : ScopePrefixOf(enumKey);

    const auto underlying = m_TypeAnalyzer.ResolveType(node.ElementType.Text, scope, {},
        [this, &scope](std::string_view exprText) -> std::optional<Type>
        {
            NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, std::string(scope));
            if (!expr) return std::nullopt;
            const Type t = AnalyzeExpression(*expr);
            if (!t.IsValid()) return std::nullopt;
            return t;
        });

    if (!underlying.has_value() || !underlying->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.ElementType.Location,
            "Unknown or invalid type '" + node.ElementType.Text + "' in enum."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    Type elementType = *underlying;

    if (!node.IsAnonymous)
    {
        if (m_Semantic.TypeAliases.contains(enumKey) ||
            m_Semantic.ResolvedTypes.contains(enumKey))
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0202_RedeclaredSymbol,
                DiagnosticLevel::Error,
                node.Name.Location,
                "Type '" + node.Name.Text + "' already defined."
            );
            return;
        }

        // O enum e um using restrito sobre o tipo dos elementos: [[restrict(off)]]
        // remove-lhe a identidade, exatamente como num using.
        TypeAliasDefinition definition;
        definition.Name = node.Name.Text;
        definition.Target = node.ElementType.Text;
        definition.Scope = scope;
        definition.Unrestricted =
            node.Attrs.BoolValue(AttrId::Restrict) == false;
        definition.Location = node.Name.Location;

        m_Semantic.TypeAliases.emplace(enumKey, std::move(definition));

        if (const auto nominal = m_TypeAnalyzer.ResolveAlias(enumKey, 0); nominal.has_value())
        {
            elementType = *nominal;
        }
    }

    node.EvaluatedType = elementType;

    if (m_PointerBits == 32 && RequiresX64Runtime(elementType))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.ElementType.Location,
            "Enum de tipo '" + elementType.DisplayName() +
            "' exige x86_64; inteiros largos, float e ponto fixo nao tem runtime em x86."
        );
    }

    // Somar e exato em inteiros e ponto fixo, cujo valor e um inteiro
    // escalado. Float, ponteiro e buffer exigem valor explicito em cada
    // elemento.
    const bool incrementable = elementType.IsInteger() || elementType.IsFixed();

    std::optional<BigInt> step;
    if (incrementable)
    {
        step = BigInt(1);
    }

    if (node.Attrs.Has(AttrId::Step))
    {
        const std::string text(node.Attrs.Value(AttrId::Step));

        if (text == "off")
        {
            step.reset();
        }
        else if (!incrementable)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Enum of type '" + elementType.DisplayName() +
                "' has no auto-increment; remove [[step]] and give every element a value."
            );
        }
        else if (const auto parsed = BigInt::Parse(text, 10); parsed.has_value())
        {
            step = *parsed;
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "[[step]] expects an integer or 'off', got '" + text + "'."
            );
        }
    }

    std::optional<BigInt> next =
        step.has_value() ? std::optional<BigInt>(BigInt(0)) : std::nullopt;

    m_CurrentEnumKey = enumKey;

    for (EnumElement& element : node.Elements)
    {
        element.Key = enumKey + "::" + element.Name.Text;
        element.EvaluatedType = elementType;

        if (m_Semantic.Variables.contains(element.Key) ||
            m_Semantic.EnumElements.contains(element.Key))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.Name.Location,
                "Enum element '" + element.Name.Text + "' is already defined."
            );
            continue;
        }

        std::optional<BigInt> value;

        if (element.Value)
        {
            if (elementType.IsBuffer())
            {
                if (element.Value->GetType() != NodeType::Literal ||
                    static_cast<const LiteralNode&>(*element.Value).Value.Type != TokenType::String)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "Enum element '" + element.Name.Text +
                        "' of buffer type must be a string literal."
                    );
                    continue;
                }

                const auto& literal = static_cast<const LiteralNode&>(*element.Value);
                const std::size_t required = literal.Value.Text.size();
                const std::uint32_t capacity = elementType.GetByteSize();

                if (required > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "String literal of " + std::to_string(required) +
                        " bytes does not fit in enum element '" + element.Name.Text +
                        "' of " + std::to_string(capacity) + " bytes."
                    );
                    continue;
                }
            }
            else if (!elementType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    element.Name.Location,
                    "Enum of type '" + elementType.DisplayName() +
                    "' is not supported; use an integer, float, fixed-point or buffer type."
                );
                continue;
            }
            else
            {
                (void)AnalyzeExpression(*element.Value);
                RefineConstantType(*element.Value);

                value = EvaluateConstExpr(*element.Value);

                if (!value.has_value())
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "Enum element '" + element.Name.Text +
                        "' must be a compile-time constant."
                    );
                    continue;
                }

                if (!FitsLiteral(elementType, *value))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        element.Value->GetLocation(),
                        "Value of enum element '" + element.Name.Text +
                        "' is not exactly representable in '" +
                        elementType.DisplayName() + "'."
                    );
                    continue;
                }
            }
        }
        else if (next.has_value() && step.has_value())
        {
            value = *next;

            if (!FitsLiteral(elementType, *value))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    element.Name.Location,
                    "Auto-incremented value of enum element '" + element.Name.Text +
                    "' is not exactly representable in '" + elementType.DisplayName() + "'."
                );
                continue;
            }
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                element.Name.Location,
                "Enum element '" + element.Name.Text +
                "' needs an explicit value: the auto-increment is off."
            );
            continue;
        }

        if (value.has_value() && step.has_value())
        {
            next = *value + *step;
        }

        element.FoldedValue = value;

        m_Semantic.Variables.emplace(element.Key, elementType);
        m_Semantic.ConstVariables.insert(element.Key);
        m_Semantic.EnumElements.emplace(element.Key, EnumElementInfo{
            elementType,
            value,
            enumKey,
            element.Name.Location
        });
    }

    m_CurrentEnumKey.clear();
}

void SemanticAnalyzer::RegisterDeclarations()
{
    // Variáveis globais primeiro: funções podem usá-las em qualquer ordem.
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Declaration) continue;
        AnalyzeDeclaration(*static_cast<DeclarationNode*>(child));
    }

    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Function) continue;
        auto* fn = static_cast<FunctionNode*>(child);
        DeclareFunction(*fn, fn->IsMethod ? m_Semantic.ModuleName : std::string{});
    }

    // Registra métodos Go-style de structs como funções na tabela de símbolos.
    // O nome qualificado é 'escopo::Struct::metodo' e o receiver é o primeiro
    // parâmetro da assinatura.
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Struct) continue;
        auto* sn = static_cast<StructNode*>(child);
        for (auto& methodDecl : sn->Methods)
        {
            auto* fn = methodDecl.Function.get();
            if (!fn) continue;

            // Nome qualificado: 'escopo::Struct::metodo'
            std::string structShortName = sn->Name.Text;
            auto colonPos = structShortName.rfind("::");
            if (colonPos != std::string::npos)
                structShortName = structShortName.substr(colonPos + 2);
            std::string qualifiedName = m_Semantic.ModuleName + "::" +
                structShortName + "::" + fn->Name.Text;

            // Clona o FunctionNode com o nome qualificado.
            auto methodFn = std::make_unique<FunctionNode>(
                Token{TokenType::Identifier, qualifiedName, fn->Name.Location},
                fn->Name.Location
            );
            methodFn->ReturnType = fn->ReturnType;
            methodFn->IsExported = fn->IsExported;
            methodFn->Attrs = fn->Attrs;

            // Copia os parametros do metodo original (incluindo o receiver,
            // ja adicionado pelo parser em ParseMethod).
            for (auto& param : fn->Parameters)
            {
                methodFn->Parameters.push_back(param);
            }

            // Copia o corpo do metodo para que o codegen possa emit-lo
            // como uma funcao de nivel superior.
            for (auto& child : fn->Children)
            {
                if (child)
                {
                    methodFn->Children.push_back(CloneNode(*child));
                }
            }

            // Registra a funcao antes de mover para o AST.
            // Usa o nome do modulo como escopo de resolucao de tipos, para que
            // tipos como 'Point' (registrados como 'Main::Point') sejam
            // encontrados ao resolver o tipo de retorno/parametros do metodo.
            DeclareFunction(*methodFn, m_Semantic.ModuleName);

            // Adiciona ao AST para que o codegen encontre a funcao.
            // Insere como no de nivel superior na secao da struct.
            bool inserted = false;
            for (auto& progChild : m_Program.Children)
            {
                if (progChild && progChild->GetType() == NodeType::Section)
                {
                    auto* section = static_cast<SectionNode*>(progChild.get());
                    section->Children.push_back(std::move(methodFn));
                    inserted = true;
                    break;
                }
            }
            if (!inserted)
            {
                m_Program.Children.push_back(std::move(methodFn));
            }
        }
    }
}

void SemanticAnalyzer::AnalyzeBodies()
{
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Function) continue;
        auto* fn = static_cast<FunctionNode*>(child);
        if (fn->IsTemplate() || fn->IsImplicitTemplate || fn->IsTemplateInstance) continue;
        AnalyzeFunctionBody(*fn);
    }

    // Analisa corpos de metodos Go-style de structs. O nome temporario do
    // no e ajustado para o nome qualificado registrado (ex: Main::Point::add)
    // para que AnalyzeFunctionBody encontre a assinatura na tabela.
    for (Node* child : TopLevelNodes(m_Program))
    {
        if (!child || child->GetType() != NodeType::Struct) continue;
        auto* sn = static_cast<StructNode*>(child);
        for (auto& methodDecl : sn->Methods)
        {
            auto* fn = methodDecl.Function.get();
            if (!fn) continue;

            std::string originalName = fn->Name.Text;
            std::string structShortName = sn->Name.Text;
            auto colonPos = structShortName.rfind("::");
            if (colonPos != std::string::npos)
                structShortName = structShortName.substr(colonPos + 2);
            std::string qualifiedName = m_Semantic.ModuleName + "::" +
                structShortName + "::" + originalName;

            // Copia os tipos de parametro resolvidos da assinatura registrada
            // para os parametros do no, para que AnalyzeFunctionBody nao os pule.
            auto sigIt = m_Semantic.Functions.find(qualifiedName);
            if (sigIt != m_Semantic.Functions.end())
            {
                const auto& sigParamTypes = sigIt->second.ParameterTypes;
                for (std::size_t i = 0; i < fn->Parameters.size() &&
                     i < sigParamTypes.size(); ++i)
                {
                    fn->Parameters[i].EvaluatedType = sigParamTypes[i];
                }
            }

            fn->Name.Text = qualifiedName;
            AnalyzeFunctionBody(*fn);
            fn->Name.Text = originalName;
        }
    }

    ResolveDeferredDeclarations();
}

void SemanticAnalyzer::ResolveDeferredDeclarations()
{
    for (DeclarationNode* node : m_TypeAnalyzer.DeferredDeclNodes())
    {
        if (!node)
        {
            continue;
        }

        Type resolved = m_TypeAnalyzer.ResolveDeferredTypes(node->EvaluatedType);

        if (PendingDeferredLocation(resolved).has_value())
        {
            const Type& deferred = PendingDeferredType(resolved);
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node->Type.Location,
                "Cannot infer width of '" + deferred.Name +
                "' without an initializer."
            );
            resolved = Type::MakeInvalid();
        }

        node->EvaluatedType = resolved;
        m_Semantic.Variables[node->Name.Text] = resolved;
    }

    m_TypeAnalyzer.DeferredDeclNodes().clear();
}

void SemanticAnalyzer::AnalyzeDeclaration(
    DeclarationNode& variable
)
{
    const bool isLocal = variable.Storage == StorageClass::Local;
    std::string name = variable.Name.Text;

    if(m_Semantic.Variables.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            variable.Name.Location,
            std::string(isLocal ? "Local variable '" : "Variable '") + name +
            "' already defined."
        );
        return;
    }

    auto type = m_TypeAnalyzer.ResolveType(variable.Type.Text,
        ScopePrefixOf(name).empty() ? m_CurrentScopePrefix : ScopePrefixOf(name),
        variable.Type.Location,
        [this](std::string_view exprText) -> std::optional<Type>
        {
            NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, m_CurrentScopePrefix);
            if (!expr) return std::nullopt;
            const Type t = AnalyzeExpression(*expr);
            if (!t.IsValid()) return std::nullopt;
            return t;
        });

    // Se o tipo e um Deferred (i(auto)/u(auto)/etc.) ou um using (Nominal)
    // que o embrulha, e ha um inicializador, analisa o inicializador primeiro
    // para unificar a largura no ponto de uso. Isso deve acontecer antes da
    // validacao do inicializador e do calculo do tamanho da frame.
    if (type.has_value() && type->IsValid() &&
        !variable.Children.empty() && variable.Children[0])
    {
        // Detecta se o tipo (ou um using que o embrulha) contem um Deferred
        // ainda nao resolvido.
        const std::optional<SourceLocation> deferredLoc =
            PendingDeferredLocation(*type);

        if (deferredLoc.has_value())
        {
            Node* initNode = variable.Children[0].get();
            const Type initType = AnalyzeExpression(*initNode);

            // Literais numericos (incluindo -N) usam largura exata por valor:
            // i(auto)=5 -> i4, i(auto)=255 -> i9, u(auto)=255 -> u8.
            bool unified = false;
            if (auto literal = LiteralValueOf(initNode); literal.has_value())
            {
                unified = m_TypeAnalyzer.UnifyDeferredWithLiteral(
                    *deferredLoc,
                    PendingDeferredType(*type).Name,
                    *literal);
            }

            if (!unified && initType.IsValid())
            {
                m_TypeAnalyzer.UnifyDeferredType(*deferredLoc, initType);
            }

            // Re-resolve o tipo: agora o using/Deferred aponta para o
            // tipo concreto unificado.
            {
                const std::string resolvedScope = ScopePrefixOf(name).empty() ? m_CurrentScopePrefix : ScopePrefixOf(name);
                type = m_TypeAnalyzer.ResolveType(variable.Type.Text, resolvedScope, variable.Type.Location);
            }
            if (type.has_value() && type->IsValid())
            {
                *type = m_TypeAnalyzer.ResolveDeferredTypes(*type);
            }
        }
    }

    // Se continua diferido, a largura ainda pode ser inferida por um uso
    // posterior (atribuicao, retorno, etc.); a passagem final decide entre
    // resolver ou emitir o erro "cannot infer width".
    if (type.has_value() && type->IsValid() &&
        PendingDeferredLocation(*type).has_value())
    {
        variable.EvaluatedType = *type;
        m_TypeAnalyzer.DeferredDeclNodes().push_back(&variable);
    }

    if (!type.has_value() || !type->IsValid())
    {
        const TypeExpression expr = TypeExpressionParser::Parse(variable.Type.Text);
        if (expr.Kind == TypeExpressionKind::Array && expr.Left &&
            expr.ArrayKind == ArraySizeKind::Auto)
        {
            const auto elemType = TypeAnalyzer::ResolveTypeExpression(
                *expr.Left, m_TypeAnalyzer.MakeTypeResolverContext(ScopePrefixOf(name)));
            if (elemType && elemType->IsValid())
            {
                std::uint32_t inferredCount = 0;
                Node* init = (!variable.Children.empty() && variable.Children[0])
                    ? variable.Children[0].get()
                    : nullptr;
                if (!init)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        variable.Type.Location,
                        "Array '" + name + "' with 'auto' size requires an initializer."
                    );
                }
                else if (init->GetType() == NodeType::Aggregate)
                {
                    inferredCount = static_cast<std::uint32_t>(init->Children.size());
                }
                else
                {
                    const Type initTy = AnalyzeExpression(*init);
                    if (initTy.IsArray())
                    {
                        inferredCount = initTy.ElementCount;
                    }
                }

                if (inferredCount > 0)
                {
                    type = Type::MakeArray(*elemType, inferredCount);
                }
                else if (init)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        variable.Type.Location,
                        "Cannot infer array size for '" + name + "' from initializer."
                    );
                }
            }
        }
        else if (expr.Kind == TypeExpressionKind::Array && expr.Left &&
            expr.ArrayKind == ArraySizeKind::Expr && !expr.Text.empty())
        {
            const auto elemType = TypeAnalyzer::ResolveTypeExpression(
                *expr.Left, m_TypeAnalyzer.MakeTypeResolverContext(ScopePrefixOf(name)));
            if (elemType && elemType->IsValid())
            {
                if (!isLocal)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        variable.Type.Location,
                        "Variable-length array '" + name + "' is only allowed for 'local' variables."
                    );
                }
                else if (m_CurrentFunctionNoFrame)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        variable.Type.Location,
                        "Variable-length array '" + name + "' cannot be used in a [[frame(off)]] function."
                    );
                }
                else if (NodePtr vlaExpr = Parser::ParseStandaloneExpression(
                             expr.Text, m_Diagnostics, m_CurrentScopePrefix))
                {
                    const Type countTy = AnalyzeExpression(*vlaExpr);
                    if (countTy.IsValid() && countTy.IsInteger())
                    {
                        variable.VlaCountExpr = std::move(vlaExpr);
                        variable.VlaElementBytes = elemType->GetByteSize();
                        type = Type::MakePointer(*elemType, m_PointerBits);
                        m_VlaVariables.insert(name);
                    }
                    else if (countTy.IsValid())
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            variable.Type.Location,
                            "VLA size expression must have integer type, but got '" +
                            countTy.DisplayName() + "'."
                        );
                    }
                }
            }
        }
    }

    if(!type.has_value() || !type->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Type.Location,
            "Unknown or invalid type '" + variable.Type.Text + "'."
        );
        variable.EvaluatedType = Type::MakeInvalid();
        m_Semantic.Variables.emplace(name, variable.EvaluatedType);

        if (isLocal)
        {
            m_BodyLocals.push_back(name);
        }

        return;
    }

    variable.EvaluatedType = *type;
    m_Semantic.Variables.emplace(name, *type);

    if (isLocal)
    {
        m_BodyLocals.push_back(name);
    }
    else
    {
        if (variable.IsExported)
        {
            m_Semantic.ExportedVariables.insert(name);
        }
    }

    if (m_PointerBits == 32 && RequiresX64Runtime(*type))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Type.Location,
            "Variavel '" + name + "' de tipo '" + type->DisplayName() +
            "' exige x86_64; inteiros largos, float e ponto fixo nao tem runtime em x86."
        );
    }

    // Um 'local' vive na frame da funcao. Acumula-se o tamanho de todos os
    // locais do corpo e rejeita-se em comptime quem exceda o orcamento, com o
    // mesmo limite em x86 e x64, em vez de rebentar a pilha em execucao.
    if (isLocal)
    {
        const std::uint64_t localBytes = type->GetByteSize();
        m_CurrentFrameBytes += localBytes;

        if (m_CurrentFrameBytes > kMaxFrameBytes)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Type.Location,
                "Frame da funcao '" + m_CurrentFunctionName + "' excede o limite de " +
                std::to_string(kMaxFrameBytes) + " bytes (local '" + name + "' soma " +
                std::to_string(m_CurrentFrameBytes) + " bytes). Reduza o tamanho dos locais."
            );
        }
    }

    if (variable.Attrs.Has(AttrId::Const))
    {
        m_Semantic.ConstVariables.insert(name);
    }

    // O inicializador e valido com ou sem [[const]]: com [[const]] vive em
    // .rdata, sem ele e uma variavel mutavel inicializada em .data.
    ValidateInitializer(variable, *type, isLocal);

    if (variable.Attrs.BoolValue(AttrId::Restrict) == true)
    {
        if (type->IsBuffer())
        {
            m_Semantic.RestrictedBuffers.insert(name);
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                "[[restrict]] is only supported on buffer variables."
            );
        }
    }

    // [[frame]] e a garantia de um slot estavel na stack; [[frame(off)]] pertence a funcao.
    if (variable.Attrs.Has(AttrId::Frame))
    {
        const AttrValue& frameVal = variable.Attrs.TypedValue(AttrId::Frame);
        const bool isFrameOff = frameVal.ValKind == AttrValue::Kind::Bool && !frameVal.BoolVal;
        if (isFrameOff)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                std::string("[[frame(off)]] is a function attribute; it cannot be applied to a '") +
                (isLocal ? "local'." : "var'.")
            );
        }
        else if (!isLocal)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                "[[frame]] guarantees a stable stack slot; it only applies to a 'local' declared inside a function."
            );
        }
    }

    if (variable.Attrs.Has(AttrId::Export))
    {
        if (isLocal)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                "Cannot export '" + name + "': a local lives on the stack frame."
            );
        }
        else
        {
            std::string symbol = variable.Attrs.Value(AttrId::Export).empty()
                ? RawFunctionName(name)
                : std::string(variable.Attrs.Value(AttrId::Export));

            if (!IsValidSymbolName(symbol))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    variable.Name.Location,
                    "Invalid export symbol '" + symbol + "' for variable '" + name + "'."
                );
            }
            else
            {
                RegisterExportSymbol(symbol, "variable '" + name + "'", variable.Name.Location);
            }
        }
    }

    // Vincula emprestimos pendentes de 'thread fn(&x)' a esta variavel future<T> (Q19).
    if (!m_PendingThreadBorrows.empty())
    {
        if (type && type->IsValid() && type->IsFuture())
        {
            for (const std::string& borrowed : m_PendingThreadBorrows)
            {
                m_VarStates[borrowed] = VarState::SharedThread;
                m_VarStateOwners[borrowed] = name;
            }
        }
        m_PendingThreadBorrows.clear();
    }
}

void SemanticAnalyzer::ValidateInitializer(
    DeclarationNode& variable,
    const Type& type,
    bool isLocal
)
{
    const std::string& name = variable.Name.Text;
    const bool isConst = variable.Attrs.Has(AttrId::Const);

    // As globais vivem em .rdata/.data/.bss e os locais num slot; as
    // mensagens dizem qual dos dois falhou, e a lista de tipos aceites tambem
    // muda porque um bloco b nao cabe numa frame.
    const std::string noun = isConst
        ? (isLocal ? "Const local '" : "Const variable '")
        : (isLocal ? "Local '" : "Variable '");
    const std::string lowerNoun = isConst
        ? (isLocal ? "const local '" : "const variable '")
        : (isLocal ? "local '" : "variable '");
    const std::string scalarList = isLocal
        ? "integer, float or fixed-point type"
        : "integer, float, fixed-point or buffer type";

    Node* init = variable.Children.empty() || !variable.Children[0]
        ? nullptr
        : variable.Children[0].get();

    // Sem inicializador a declaracao continua valida: o bloco/escalar fica a
    // zero (imutavel em .rdata, mutavel em .bss).
    if (!init)
    {
        if (isConst && !type.IsBuffer() && !type.IsNumeric())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                variable.Name.Location,
                "Const declarations of type '" + type.DisplayName() +
                "' are not supported; use an " + scalarList + "."
            );
        }
        return;
    }

    // Struct: nasce zero, por copia de outra struct compativel
    // (nominal/estrutural), ou por um literal agregado anonimo {..} (locais).
    if (IsStructType(type))
    {
        if (init->GetType() == NodeType::Aggregate)
        {
            if (!isLocal)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Global struct '" + name +
                    "' cannot take an aggregate initializer; declare it without an "
                    "initializer (zeroed) and assign the fields at runtime."
                );
            }
            else
            {
                AnalyzeAggregate(static_cast<AggregateNode&>(*init), type);
            }
            return;
        }

        if (init->GetType() == NodeType::VariableCall)
        {
            auto& source = static_cast<VariableCallNode&>(*init);
            const auto found = m_Semantic.Variables.find(source.Name.Text);

            if (found != m_Semantic.Variables.end() && IsStructType(found->second))
            {
                source.EvaluatedType = found->second;

                if (!StructsCompatible(type, found->second))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Cannot initialize struct '" + name + "' from '" + source.Name.Text +
                        "'; distinct struct types need [[restrict(off)]] for structural equivalence."
                    );
                }
                else if (!isLocal)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Global struct '" + name +
                        "' cannot be initialized by copy; declare it without an initializer (zeroed)."
                    );
                }
                else if (found->second.GetByteSize() > type.GetByteSize())
                {
                    // Replacement (ideia 2): se 'src' deriva de 'dst',
                    // a copia e um slice dos primeiros dst.SizeBytes da
                    // regiao de src -- nao e erro de tamanho.
                    const StructInfo* dstInfo = FindStruct(type);
                    const StructInfo* srcInfo = FindStruct(found->second);
                    bool isReplacement = false;
                    if (dstInfo && srcInfo)
                    {
                        const StructInfo* cur = srcInfo;
                        while (!cur->BaseName.empty())
                        {
                            auto it = m_Semantic.Structs.find(cur->BaseName);
                            if (it == m_Semantic.Structs.end()) break;
                            cur = &it->second;
                            if (cur->Name == dstInfo->Name)
                            {
                                isReplacement = true;
                                break;
                            }
                        }
                    }
                    if (!isReplacement)
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            init->GetLocation(),
                            "Struct '" + source.Name.Text + "' of " +
                            std::to_string(found->second.GetByteSize()) +
                            " bytes does not fit in local '" + name + "' of " +
                            std::to_string(type.GetByteSize()) + " bytes."
                        );
                    }
                }
                return;
            }
        }

        // Qualquer expressao cujo tipo e uma struct compativel (ex.: uma
        // chamada de funcao que retorna a struct por valor).
        const Type initType = AnalyzeExpression(*init);
        if (IsStructType(initType))
        {
            if (!StructsCompatible(type, initType))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Cannot initialize struct '" + name + "' from a value of type '" +
                    initType.DisplayName() +
                    "'; distinct struct types need [[restrict(off)]] for structural equivalence."
                );
            }
            else if (!isLocal)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Global struct '" + name +
                    "' cannot be initialized by copy; declare it without an initializer (zeroed)."
                );
            }
            else if (initType.GetByteSize() > type.GetByteSize())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Struct value of " + std::to_string(initType.GetByteSize()) +
                    " bytes does not fit in local '" + name + "' of " +
                    std::to_string(type.GetByteSize()) + " bytes."
                );
            }
            return;
        }

        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            "Struct '" + name +
            "' must be left zeroed or initialized from a compatible struct."
        );
        return;
    }

    if (type.IsArray() && init->GetType() == NodeType::Aggregate)
    {
        if (!isLocal)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                init->GetLocation(),
                "Global array '" + name +
                "' cannot take an aggregate initializer; declare it without an "
                "initializer (zeroed) and assign the elements at runtime."
            );
        }
        else
        {
            AnalyzeAggregate(static_cast<AggregateNode&>(*init), type);
        }
        return;
    }

    if (type.IsBuffer())
    {
        const std::uint32_t capacity = type.GetByteSize();

        if (init->GetType() == NodeType::Literal &&
            static_cast<const LiteralNode&>(*init).Value.Type == TokenType::String)
        {
            const auto& literal = static_cast<const LiteralNode&>(*init);
            const std::size_t required = literal.Value.Text.size();

            if (required > capacity)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "String literal of " + std::to_string(required) +
                    " bytes does not fit in buffer '" + name + "' of " +
                    std::to_string(capacity) + " bytes."
                );
            }
            return;
        }

        // Um 'local' e escrito em tempo de execucao, por isso pode herdar o
        // conteudo de outra regiao (bloco ou struct); um 'var' precisa de bytes
        // estaticos. A conversao struct->buffer expoe o layout em bytes: copia
        // os bytes da struct para um buffer de tamanho igual ou superior.
        if (isLocal)
        {
            if (init->GetType() == NodeType::VariableCall)
            {
                auto& source = static_cast<VariableCallNode&>(*init);
                const auto found = m_Semantic.Variables.find(source.Name.Text);

                if (found != m_Semantic.Variables.end() && found->second.IsBuffer())
                {
                    // O tipo do bloco fonte tambem interessa ao IR: sem ele a
                    // referencia nao decai para endereco e a copia leria um valor.
                    source.EvaluatedType = found->second;

                    const std::uint32_t size = found->second.GetByteSize();

                    if (size > capacity)
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            init->GetLocation(),
                            "Buffer '" + source.Name.Text + "' of " +
                            std::to_string(size) + " bytes does not fit in local '" +
                            name + "' of " + std::to_string(capacity) + " bytes."
                        );
                    }
                    return;
                }
            }

            // Qualquer expressao cujo tipo e uma regiao (struct ou bloco): um
            // membro struct (`o.inner`), uma view, ou uma chamada que retorna a
            // struct por valor. O gate e o mesmo: a origem tem de caber no alvo.
            const Type initType = AnalyzeExpression(*init);
            if (initType.IsBuffer())
            {
                if (initType.GetByteSize() > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Region of " + std::to_string(initType.GetByteSize()) +
                        " bytes does not fit in local '" + name + "' of " +
                        std::to_string(capacity) + " bytes."
                    );
                }
                return;
            }
        }

        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            isLocal
                ? std::string("Local '") + name +
                  "' must be initialized with a string literal or another buffer."
                : std::string(isConst ? "Const buffer '" : "Buffer '") + name +
                  "' must be initialized with a string literal."
        );
        return;
    }

    // Um 'local' e um slot escrito a execucao: aceita qualquer expressao cujo
    // tipo caiba no declarado. Um 'var' precisa de bytes estaticos e continua
    // a exigir literal.
    if (isLocal && init->GetType() != NodeType::Literal)
    {
        // Passa o tipo alvo quando e um ponteiro para funcao, para que o
        // '&funcao' possa inferir larguras de um template implicito (ex:
        // &println com expected ^(B74, u32) i32).
        const Type exprType = AnalyzeExpression(*init,
            type.IsFunctionPointer() ? &type : nullptr);

        if (exprType.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                init->GetLocation(),
                "Cannot initialize local '" + name + "' with a void expression."
            );
        }
        else if (type.IsValid() && exprType.IsValid())
        {
            bool compatible = type.CanAssignFrom(exprType);

            // Replacement (ideia 2): ponteiro Base* aceita Derived*
            if (!compatible && type.IsPointer() && exprType.IsPointer() &&
                type.Pointee() && exprType.Pointee() &&
                IsStructType(*type.Pointee()) && IsStructType(*exprType.Pointee()) &&
                StructsCompatible(*type.Pointee(), *exprType.Pointee()))
            {
                compatible = true;
            }

            // Ponteiro nulo: 0 e o unico inteiro que converte para ponteiro
            // sem cast explicito.
            if (!compatible && type.IsPointer() && exprType.IsInteger() &&
                IsNullPointerConstant(*init))
            {
                compatible = true;
            }

            // Constantes sem no literal direto (ex: '-1') passam pela mesma
            // verificacao de intervalo dos literais, para nao entrarem num
            // unsigned apenas por alargamento do tipo minimo.
            bool outOfRange = false;
            bool constantFits = false;
            if (type.IsNumeric())
            {
                if (const auto value = EvaluateConstExpr(*init); value.has_value())
                {
                    constantFits = FitsLiteral(type, *value);

                    if (!constantFits)
                    {
                        compatible = false;
                        outOfRange = true;
                    }
                }
            }

            if (!compatible)
            {
                if (outOfRange)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        init->GetLocation(),
                        "Constant value does not fit in type '" + type.DisplayName() +
                        "' in declaration of local '" + name + "'."
                    );
                }
                else
                {
                    const DiagnosticLevel level =
                        IsReinterpretationConversion(type, exprType)
                            ? DiagnosticLevel::Error
                            : DiagnosticLevel::Warning;

                    m_Diagnostics.Add(
                        level,
                        init->GetLocation(),
                        "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                        type.DisplayName() + "' in declaration of local '" + name + "'."
                    );
                }
            }
            else if (IsSignednessMismatch(type, exprType) && !constantFits)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    init->GetLocation(),
                    "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                    type.DisplayName() + "' reinterprets the value; use an explicit cast."
                );
            }
        }
        return;
    }

    if (!type.IsNumeric())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            variable.Name.Location,
            noun + name + "' of type '" + type.DisplayName() +
            "' cannot take an initializer; only " + scalarList + "s do."
        );
        return;
    }

    if (init->GetType() != NodeType::Literal ||
        (static_cast<const LiteralNode&>(*init).Value.Type != TokenType::Number &&
         static_cast<const LiteralNode&>(*init).Value.Type != TokenType::Char))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            noun + name + "' of type '" + type.DisplayName() +
            "' must be initialized with a numeric or character literal."
        );
        return;
    }

    LiteralNode& literal = static_cast<LiteralNode&>(*init);

    if (IsDecimalLiteralNode(*init))
    {
        auto decimal = NumericLiteral::ParseDecimal(literal.Value.Text);

        if (!decimal.has_value())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                init->GetLocation(),
                "Invalid decimal literal '" + literal.Value.Text + "'."
            );
            return;
        }

        const auto& [numerator, denominator] = *decimal;
        BigInt storage;

        if (type.IsFixed())
        {
            storage = NumericLiteral::FixedStorageValue(
                numerator, denominator, type
            );
        }
        else if (type.IsFloat())
        {
            storage = NumericLiteral::FloatStorageBits(
                numerator, denominator, type
            );
        }
        else
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                init->GetLocation(),
                "Decimal literal cannot initialize " + lowerNoun + name +
                "' of type '" + type.DisplayName() + "'."
            );
            return;
        }

        literal.EvaluatedType = type;
        literal.FoldedValue = storage;
        return;
    }

    const auto value = LiteralBigValueOf(*init);

    if (!value.has_value() || !FitsLiteral(type, *value))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            init->GetLocation(),
            "Initializer is not exactly representable in " + lowerNoun + name +
            "' of type '" + type.DisplayName() + "'."
        );
    }
}

void SemanticAnalyzer::RegisterExportSymbol(
    const std::string& symbol,
    const std::string& owner,
    const SourceLocation& location
)
{
    auto [it, inserted] = m_Semantic.ExportedSymbols.emplace(symbol, owner);
    if (!inserted)
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0403_DuplicateExport,
            DiagnosticLevel::Error,
            location,
            "Export symbol '" + symbol + "' is already defined by " + it->second + "."
        );
    }
}

Type SemanticAnalyzer::AnalyzeVariableCall(
    VariableCallNode& variable
)
{
    std::string name = variable.Name.Text;

    if (!m_Semantic.Variables.contains(name))
    {
        const auto element = ResolveEnumElement(name);

        if (!element.has_value())
        {
            DiagnosticCode code = DiagnosticCode::E0201_UndefinedSymbol;
            std::string message = "Variable '" + name + "' not defined.";

            if (m_Semantic.PrivateVariables.contains(name))
            {
                code = DiagnosticCode::E0221_PrivateSymbolAccess;
                message = "Variable '" + name + "' is local to module '" +
                    ModuleOfSymbol(name) + "' and is not accessible here.";
            }
            else if (m_Semantic.PublicVariables.contains(name))
            {
                code = DiagnosticCode::E0231_ModuleNotImported;
                message = "Variable '" + name + "' belongs to module '" +
                    ModuleOfSymbol(name) + "', which is not imported.";
            }

            m_Diagnostics.Add(code, variable.Name.Location, message);
            variable.EvaluatedType = Type::MakeInvalid();
            return variable.EvaluatedType;
        }

        // Reescreve para a chave completa, para que o IR use o mesmo simbolo
        // que a declaracao do elemento.
        name = *element;
        variable.Name.Text = name;
    }

    if (const auto element = m_Semantic.EnumElements.find(name);
        element != m_Semantic.EnumElements.end() && element->second.Value.has_value())
    {
        // Um elemento de enum e uma constante: dobra para que o IR emita um
        // literal em vez de ler memoria.
        variable.FoldedValue = element->second.Value;
    }

    auto it = m_Semantic.Variables.find(name);
    if (it != m_Semantic.Variables.end())
    {
        CheckVarReadable(name, variable.Name.Location);
        // O tipo do buffer mantem-se na expressao; qualquer conversao para
        // ponteiro e decidida no local de uso, onde o tamanho da regiao e o tipo
        // alvo sao conhecidos.
        variable.EvaluatedType = it->second;
        return variable.EvaluatedType;
    }

    if (const auto element = m_Semantic.EnumElements.find(name);
        element != m_Semantic.EnumElements.end() && element->second.Type.IsValid())
    {
        variable.EvaluatedType = element->second.Type;
        return variable.EvaluatedType;
    }

    m_Diagnostics.Add(
        DiagnosticCode::E0201_UndefinedSymbol,
        variable.Name.Location,
        "Variable '" + name + "' not defined."
    );
    variable.EvaluatedType = Type::MakeInvalid();
    return variable.EvaluatedType;
}

namespace
{

bool IsTypeExpressionPattern(const TypeExpression& expr)
{
    switch (expr.Kind)
    {
        case TypeExpressionKind::Any:
        case TypeExpressionKind::AnyWidth:
        case TypeExpressionKind::Alternate:
        case TypeExpressionKind::Conditional:
        case TypeExpressionKind::Where:
        case TypeExpressionKind::Constraint:
            return true;
        case TypeExpressionKind::Pointer:
        case TypeExpressionKind::Array:
            return expr.Left && IsTypeExpressionPattern(*expr.Left);
        default:
            return false;
    }
}

bool IsPatternVariadicParam(const FunctionParameter& param)
{
    const TypeExpression expr = TypeExpressionParser::Parse(param.Type.Text);
    return expr.Kind == TypeExpressionKind::Array &&
        expr.ArrayKind == ArraySizeKind::Variadic &&
        expr.Left && IsTypeExpressionPattern(*expr.Left);
}

bool SignatureHasPatternVariadic(const FunctionNode& fn)
{
    return !fn.Parameters.empty() && IsPatternVariadicParam(fn.Parameters.back());
}

bool IsPackVarName(const std::string& candidate, const std::string& packName)
{
    if (candidate == packName) return true;
    return candidate.size() > packName.size() + 2 &&
        candidate.compare(candidate.size() - packName.size(), packName.size(), packName) == 0 &&
        candidate.compare(candidate.size() - packName.size() - 2, 2, "::") == 0;
}

void RewritePackAccesses(NodePtr& slot, const std::string& packName, std::size_t packCount)
{
    if (!slot) return;

    if (slot->GetType() == NodeType::MemberAccess)
    {
        auto& member = static_cast<MemberAccessNode&>(*slot);
        if (!member.Children.empty() && member.Children[0] &&
            member.Children[0]->GetType() == NodeType::VariableCall &&
            IsPackVarName(static_cast<const VariableCallNode&>(*member.Children[0]).Name.Text, packName) &&
            member.FieldName.Text == "length")
        {
            Token tok;
            tok.Type = TokenType::Number;
            tok.Text = std::to_string(packCount);
            tok.Location = member.GetLocation();
            slot = std::make_unique<LiteralNode>(tok, member.GetLocation());
            return;
        }
    }
    else if (slot->GetType() == NodeType::Index)
    {
        auto& idx = static_cast<IndexNode&>(*slot);
        if (idx.Children.size() >= 2 && idx.Children[0] && idx.Children[1] &&
            idx.Children[0]->GetType() == NodeType::VariableCall &&
            IsPackVarName(static_cast<const VariableCallNode&>(*idx.Children[0]).Name.Text, packName) &&
            idx.Children[1]->GetType() == NodeType::Literal)
        {
            const auto& lit = static_cast<const LiteralNode&>(*idx.Children[1]);
            if (lit.Value.Type == TokenType::Number)
            {
                std::size_t k = 0;
                const auto res = std::from_chars(
                    lit.Value.Text.data(),
                    lit.Value.Text.data() + lit.Value.Text.size(),
                    k);
                if (res.ec == std::errc{} &&
                    res.ptr == lit.Value.Text.data() + lit.Value.Text.size() &&
                    k < packCount)
                {
                    const std::string& origName =
                        static_cast<const VariableCallNode&>(*idx.Children[0]).Name.Text;
                    const auto sep = origName.rfind("::");
                    const std::string prefix = sep != std::string::npos
                        ? origName.substr(0, sep + 2)
                        : std::string{};
                    Token tok;
                    tok.Type = TokenType::Identifier;
                    tok.Text = prefix + packName + "__" + std::to_string(k);
                    tok.Location = idx.GetLocation();
                    slot = std::make_unique<VariableCallNode>(tok, idx.GetLocation());
                    return;
                }
            }
        }
    }

    switch (slot->GetType())
    {
        case NodeType::Block:
        {
            auto& b = static_cast<BlockNode&>(*slot);
            for (auto& s : b.Statements) RewritePackAccesses(s, packName, packCount);
            break;
        }
        case NodeType::If:
        {
            auto& n = static_cast<IfNode&>(*slot);
            RewritePackAccesses(n.Condition, packName, packCount);

            // Fold de comparacao constante (ex.: args.length == 2) para
            // evitar analisar/emitir ramos mortos com args[k] fora do pack.
            if (n.Condition && n.Condition->GetType() == NodeType::Binary &&
                n.Condition->Children.size() >= 2 &&
                n.Condition->Children[0] && n.Condition->Children[1] &&
                n.Condition->Children[0]->GetType() == NodeType::Literal &&
                n.Condition->Children[1]->GetType() == NodeType::Literal)
            {
                const auto& lTok = static_cast<const LiteralNode&>(*n.Condition->Children[0]).Value;
                const auto& rTok = static_cast<const LiteralNode&>(*n.Condition->Children[1]).Value;
                if (lTok.Type == TokenType::Number && rTok.Type == TokenType::Number)
                {
                    std::uint64_t lv = 0, rv = 0;
                    const auto lr = std::from_chars(lTok.Text.data(), lTok.Text.data() + lTok.Text.size(), lv);
                    const auto rr = std::from_chars(rTok.Text.data(), rTok.Text.data() + rTok.Text.size(), rv);
                    if (lr.ec == std::errc{} && lr.ptr == lTok.Text.data() + lTok.Text.size() &&
                        rr.ec == std::errc{} && rr.ptr == rTok.Text.data() + rTok.Text.size())
                    {
                        const auto op = static_cast<const BinaryNode&>(*n.Condition).Operation;
                        std::optional<bool> taken;
                        switch (op)
                        {
                            case BinaryOperation::Eq: taken = (lv == rv); break;
                            case BinaryOperation::Ne: taken = (lv != rv); break;
                            case BinaryOperation::Lt: taken = (lv <  rv); break;
                            case BinaryOperation::Le: taken = (lv <= rv); break;
                            case BinaryOperation::Gt: taken = (lv >  rv); break;
                            case BinaryOperation::Ge: taken = (lv >= rv); break;
                            default: break;
                        }
                        if (taken.has_value())
                        {
                            n.ComptimeTaken = *taken;
                            if (*taken) RewritePackAccesses(n.Then, packName, packCount);
                            else        RewritePackAccesses(n.Else, packName, packCount);
                            break;
                        }
                    }
                }
            }

            RewritePackAccesses(n.Then, packName, packCount);
            RewritePackAccesses(n.Else, packName, packCount);
            break;
        }
        case NodeType::While:
        {
            auto& n = static_cast<WhileNode&>(*slot);
            RewritePackAccesses(n.Condition, packName, packCount);
            RewritePackAccesses(n.Body, packName, packCount);
            break;
        }
        case NodeType::For:
        {
            auto& n = static_cast<ForNode&>(*slot);
            RewritePackAccesses(n.Init, packName, packCount);
            RewritePackAccesses(n.Condition, packName, packCount);
            RewritePackAccesses(n.Step, packName, packCount);
            RewritePackAccesses(n.Body, packName, packCount);
            break;
        }
        case NodeType::FunctionCall:
        {
            auto& call = static_cast<FunctionCallNode&>(*slot);
            if (!call.ExpandedArgIndices.empty())
            {
                std::vector<NodePtr> newChildren;
                std::vector<std::size_t> newExpanded;
                newChildren.reserve(call.Children.size() + packCount);
                for (std::size_t i = 0; i < call.Children.size(); ++i)
                {
                    const bool isExpanded = std::find(
                        call.ExpandedArgIndices.begin(),
                        call.ExpandedArgIndices.end(),
                        i) != call.ExpandedArgIndices.end();
                    if (isExpanded && call.Children[i] &&
                        call.Children[i]->GetType() == NodeType::VariableCall &&
                        IsPackVarName(static_cast<const VariableCallNode&>(*call.Children[i]).Name.Text, packName))
                    {
                        const std::string& origName =
                            static_cast<const VariableCallNode&>(*call.Children[i]).Name.Text;
                        const auto sep = origName.rfind("::");
                        const std::string prefix = sep != std::string::npos
                            ? origName.substr(0, sep + 2)
                            : std::string{};
                        const SourceLocation loc = call.Children[i]->GetLocation();
                        for (std::size_t k = 0; k < packCount; ++k)
                        {
                            Token tok;
                            tok.Type = TokenType::Identifier;
                            tok.Text = prefix + packName + "__" + std::to_string(k);
                            tok.Location = loc;
                            newChildren.push_back(std::make_unique<VariableCallNode>(tok, loc));
                        }
                    }
                    else
                    {
                        if (isExpanded) newExpanded.push_back(newChildren.size());
                        newChildren.push_back(std::move(call.Children[i]));
                    }
                }
                call.Children = std::move(newChildren);
                call.ExpandedArgIndices = std::move(newExpanded);
            }
            break;
        }
        default:
            break;
    }

    for (auto& child : slot->Children)
    {
        RewritePackAccesses(child, packName, packCount);
    }
}

} // namespace

void SemanticAnalyzer::DeclareFunction(
    FunctionNode& function,
    const std::string& typeScope
)
{
    std::string name = function.Name.Text;
    if(m_Semantic.Functions.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            function.Name.Location,
            "Function '" + name + "' already defined."
        );
    }
    else if (m_Semantic.Variables.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            function.Name.Location,
            "'" + name + "' is already declared as a variable."
        );
    }

    // Um template nao tem assinatura unica: fica apenas no registo partilhado
    // e o corpo so e analisado quando uma chamada o instancia com tipos
    // concretos. Sem tipos nao ha funcao concreta para registar aqui.
    // O mesmo vale para uma assinatura com classes de largura livre
    // (i(auto), u(auto), ...): e um template implicito, inferido no call site.
    const bool implicitTemplate =
        !function.IsTemplate() &&
        !function.IsTemplateInstance &&
        (SignatureHasAnyWidth(function) || SignatureHasPatternVariadic(function));

    if (function.IsTemplate() || implicitTemplate)
    {
        function.IsImplicitTemplate = implicitTemplate;

        if (m_World)
        {
            TemplateFunctionInfo info;
            info.Node = &function;
            info.OwnerModule = m_Semantic.ModuleName;
            info.IsExported = function.IsExported;

            if (!m_World->Templates.emplace(name, info).second)
            {
                m_Diagnostics.Add(
                    DiagnosticCode::E0202_RedeclaredSymbol,
                    DiagnosticLevel::Error,
                    function.Name.Location,
                    "Template function '" + name + "' already defined."
                );
            }
        }

        return;
    }

    if (m_World && m_World->Templates.contains(name))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0202_RedeclaredSymbol,
            DiagnosticLevel::Error,
            function.Name.Location,
            "'" + name + "' is already declared as a template function."
        );
    }

    std::string rtypeScope = typeScope.empty()
        ? (ScopePrefixOf(name).empty() ? m_CurrentScopePrefix : ScopePrefixOf(name))
        : typeScope;
    auto rtype = m_TypeAnalyzer.ResolveType(function.ReturnType.Text,
        rtypeScope,
        {},
        [this, &name, rtypeScope](std::string_view exprText) -> std::optional<Type>
        {
            const std::string scope = rtypeScope;
            NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, scope);
            if (!expr) return std::nullopt;
            const Type t = AnalyzeExpression(*expr);
            if (!t.IsValid()) return std::nullopt;
            return t;
        });
    Type funcRetType = Type::MakeVoid();

    if(!rtype.has_value() || !rtype->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            function.ReturnType.Location,
            "Unknown return type '" + function.ReturnType.Text + "' in function '" + name + "'."
        );
    }
    else
    {
        // Structs e arrays por valor mantem o tipo do frontend (nao decaem).
        // Buffers (bN) tambem nao decaem mais para u8*: viajam como regioes
        // com o seu proprio tipo. Quem precisa do endereco usa '&' explicitamente.
        const bool aggregateRet = IsStructType(*rtype) ||
            rtype->Representation().IsArray();
        funcRetType = aggregateRet ? *rtype : DecayBufferOrArray(*rtype, m_PointerBits);

        if (aggregateRet)
        {
            // Tamanho arbitrario: structs acima da palavra nativa e arrays
            // viajam por ponteiro oculto (sret), fornecido pelo chamador. A
            // ABI nativa (dllimport) continua a nao suportar agregados por
            // valor.
            if (function.Attrs.Has(AttrId::DllImport))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.ReturnType.Location,
                    "Funcao '" + name + "' nao pode retornar '" +
                    funcRetType.DisplayName() +
                    "'; a ABI nativa nao suporta structs ou arrays por valor em retornos. Use um ponteiro."
                );
            }
        }
        else if (IsWideInteger(funcRetType))
        {
            // Internamente o valor viaja por ponteiro oculto (sret); so a ABI
            // nativa continua a nao o suportar.
            if (function.Attrs.Has(AttrId::DllImport))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.ReturnType.Location,
                    "Funcao '" + name + "' nao pode retornar '" +
                    funcRetType.DisplayName() +
                    "'; a ABI nativa nao suporta inteiros com mais de 64 bits em retornos. Use um ponteiro."
                );
            }
        }
        else if (funcRetType.IsFloat() || funcRetType.IsFixed())
        {
            // Valores ate 64 bits viajam em rax na ABI interna do Emux; acima
            // disso usa-se o ponteiro oculto. A ABI nativa (C) usa xmm e nao e
            // implementada.
            if (function.Attrs.Has(AttrId::DllImport))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.ReturnType.Location,
                    "Funcao '" + name + "' nao pode retornar '" +
                    funcRetType.DisplayName() +
                    "'; a ABI nativa nao suporta float e ponto fixo em retornos. Use um ponteiro."
                );
            }
        }
    }

    function.EvaluatedType = funcRetType;

    FunctionSignature signature{
        .ReturnType = funcRetType,
        .ParameterTypes = {},
        .ParameterRestricted = {},
        .VariadicElementType = std::nullopt,
        .IsVariadic = false,
        .CallingConvention = AttributeAbi(function.Attrs),
        .Location = function.Name.Location,
        .IsExported = function.IsExported
    };

    std::unordered_set<std::string_view> params;

    for (auto& param : function.Parameters)
    {
        const std::string& pname = param.Name.Text;

        if(params.contains(pname))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                param.Name.Location,
                "Parameter '" + pname + "' in function '" + name + "' already defined."
            );
            continue;
        }

        params.insert(pname);

        std::string ptypeScope = typeScope.empty()
            ? (ScopePrefixOf(name).empty() ? m_CurrentScopePrefix : ScopePrefixOf(name))
            : typeScope;
        std::optional<Type> ptype;
        if (auto ov = m_ParamTypeOverrides.find(pname);
            ov != m_ParamTypeOverrides.end())
        {
            // Parametro b(auto) instanciado: usa diretamente o tipo concreto
            // inferido para este parametro (cada um infere independentemente).
            ptype = ov->second;
        }
        else
        {
            ptype = m_TypeAnalyzer.ResolveType(param.Type.Text,
                ptypeScope,
                {},
                [this, &name, ptypeScope](std::string_view exprText) -> std::optional<Type>
                {
                    const std::string scope = ptypeScope;
                    NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, scope);
                    if (!expr) return std::nullopt;
                    const Type t = AnalyzeExpression(*expr);
                    if (!t.IsValid()) return std::nullopt;
                    return t;
                });
        }
        Type parameterType = Type::MakeInvalid();

        if(!ptype.has_value() || !ptype->IsValid())
        {
            const TypeExpression pExpr = TypeExpressionParser::Parse(param.Type.Text);
            if (pExpr.Kind == TypeExpressionKind::Array && pExpr.Left &&
                pExpr.ArrayKind == ArraySizeKind::Variadic)
            {
                const auto elemTy = TypeAnalyzer::ResolveTypeExpression(
                    *pExpr.Left, m_TypeAnalyzer.MakeTypeResolverContext(ptypeScope));
                if (elemTy && elemTy->IsValid())
                {
                    if (&param != &function.Parameters.back())
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            param.Type.Location,
                            "Variadic parameter '" + pname + "' must be the last parameter of '" + name + "'."
                        );
                    }
                    else
                    {
                        ptype = Type::MakePointer(*elemTy, m_PointerBits);
                        signature.VariadicElementType = *elemTy;
                    }
                }
            }
        }

        if(!ptype.has_value() || !ptype->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                param.Type.Location,
                "Unknown parameter type '" + param.Type.Text + "' in function '" + name + "'."
            );
        }
        else
        {
            // Structs e arrays por valor mantem o tipo do frontend (nao
            // decaem). Buffers crus (bN, incluindo b(auto) instanciado) nao
            // decaem mais para ponteiro, para que bytesof/bitsof sobre o
            // parametro devolvam o tamanho final.
            const bool aggregateParam = IsStructType(*ptype) ||
                ptype->Representation().IsArray();
            parameterType = aggregateParam ? *ptype :
                (ptype->IsBuffer() ? *ptype : DecayBufferOrArray(*ptype, m_PointerBits));

            if (aggregateParam)
            {
                // Structs acima da palavra nativa e arrays viajam por ponteiro
                // para uma copia do chamador (byval). A ABI nativa (dllimport)
                // continua a nao suportar agregados por valor.
                if (function.Attrs.Has(AttrId::DllImport))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        param.Type.Location,
                        "Parametro '" + pname + "' de '" + name + "' nao pode ser '" +
                        parameterType.DisplayName() +
                        "'; a ABI nativa nao suporta structs ou arrays por valor em parametros. Use um ponteiro."
                    );
                }
            }
            else if (IsWideInteger(parameterType))
            {
                // Internamente o parametro viaja por ponteiro para uma copia do
                // chamador (byval); a ABI nativa continua a nao o suportar.
                if (function.Attrs.Has(AttrId::DllImport))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        param.Type.Location,
                        "Parametro '" + pname + "' de '" + name + "' nao pode ser '" +
                        parameterType.DisplayName() +
                        "'; a ABI nativa nao suporta inteiros com mais de 64 bits em parametros. Use um ponteiro."
                    );
                }
            }
            else if (parameterType.IsFloat() || parameterType.IsFixed())
            {
                if (function.Attrs.Has(AttrId::DllImport))
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        param.Type.Location,
                        "Parametro '" + pname + "' de '" + name + "' nao pode ser '" +
                        parameterType.DisplayName() +
                        "'; a ABI nativa nao suporta float e ponto fixo em parametros. Use um ponteiro."
                    );
                }
            }
        }

        param.EvaluatedType = parameterType;
        signature.ParameterTypes.push_back(parameterType);

        // [[restrict]] exige o tipo nominal exato; [[restrict(off)]] aceita
        // semelhanca estrutural. Por omissao, usings restritos mantem a
        // restricao e os tipos anonimos usam semelhanca.
        bool restricted;
        if (const auto restrictVal = param.Attrs.BoolValue(AttrId::Restrict);
            restrictVal.has_value())
        {
            restricted = *restrictVal;
        }
        else
        {
            // Structs: por omissao a compatibilidade na chamada e estrutural
            // (como na copia), honrando [[restrict(off)]] de qualquer dos lados;
            // [[restrict]] no parametro aperta para identidade nominal exata.
            // Os usings nominais mantem a restricao por omissao.
            restricted = parameterType.IsValid() && parameterType.IsNominal() &&
                !IsStructType(parameterType);
        }

        signature.ParameterRestricted.push_back(restricted);
    }

    m_Semantic.Functions.insert_or_assign(name, signature);

    if (function.Attrs.Has(AttrId::DllImport))
    {
        if (function.Attrs.Has(AttrId::Export))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Function '" + name + "' cannot be both imported and exported."
            );
        }

        ImportInfo info;
        info.Symbol = RawFunctionName(name);
        info.Library = std::string(function.Attrs.Value(AttrId::DllImport));
        info.CallingConvention = signature.CallingConvention;

        if (!IsValidSymbolName(info.Symbol))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Invalid native symbol name '" + info.Symbol + "'."
            );
        }

        if (!IsValidLibraryName(info.Library))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Invalid library name '" + info.Library + "' in [[dllimport]]."
            );
        }

        std::vector<std::uint32_t> parameterBytes;
        for (const Type& parameter : signature.ParameterTypes)
        {
            parameterBytes.push_back(parameter.GetByteSize());
        }

        info.StackSize = AbiStackBytes(
            info.CallingConvention,
            parameterBytes,
            m_PointerBits == 32 ? Architecture::X86 : Architecture::X86_64
        );

        m_Semantic.Imports.insert_or_assign(name, std::move(info));
    }
    else if (function.Attrs.Has(AttrId::Export))
    {
        std::string symbol = function.Attrs.Value(AttrId::Export).empty()
            ? RawFunctionName(name)
            : std::string(function.Attrs.Value(AttrId::Export));

        if (!IsValidSymbolName(symbol))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.Name.Location,
                "Invalid export symbol '" + symbol + "' for function '" + name + "'."
            );
        }
        else
        {
            RegisterExportSymbol(symbol, "function '" + name + "'", function.Name.Location);
        }
    }
}

void SemanticAnalyzer::AnalyzeFunctionBody(
    FunctionNode& function
)
{
    std::string name = function.Name.Text;
    if (!m_Semantic.Functions.contains(name))
    {
        return;
    }

    if (function.Attrs.Has(AttrId::DllImport))
    {
        return;
    }

    m_CurrentReturnType = m_Semantic.Functions.at(name).ReturnType;
    m_CurrentFunctionName = name;
    // Usa apenas o escopo da secao/modulo (antes do primeiro '::') como prefixo
    // de nomes, para coincidir com a qualificacao feita pelo parser
    // (HelperScopedName usa m_CurrentScope.Name.Text, que e o nome da secao).
    auto scopeEnd = name.find("::");
    std::string scopePrefix = (scopeEnd == std::string::npos) ? name : name.substr(0, scopeEnd);
    m_CurrentScopePrefix = scopePrefix;
    m_BodyLocals.clear();
    m_CurrentFrameBytes = 0;
    m_LoopDepth = 0;
    m_CurrentFunctionUnsafe = function.Attrs.Has(AttrId::Unsafe);
    m_VarStates.clear();
    m_VarStateOwners.clear();
    m_PendingThreadBorrows.clear();

    // [[frame(off)]] recusa locais por completo (modo frameless).
    bool noFrame = false;
    if (function.Attrs.Has(AttrId::Frame))
    {
        const AttrValue& frameVal = function.Attrs.TypedValue(AttrId::Frame);
        noFrame = frameVal.ValKind == AttrValue::Kind::Bool && !frameVal.BoolVal;
    }
    m_CurrentFunctionNoFrame = noFrame;

    std::unordered_set<std::string_view> params;
    std::vector<std::pair<std::string, std::optional<Type>>> parameterVariables;

    for (const auto& param : function.Parameters)
    {
        const std::string& pname = param.Name.Text;

        if (!params.insert(pname).second)
        {
            continue;
        }

        if (!param.EvaluatedType.IsValid())
        {
            continue;
        }

        std::string key = scopePrefix + "::" + pname;
        auto existing = m_Semantic.Variables.find(key);
        parameterVariables.emplace_back(
            key,
            existing != m_Semantic.Variables.end()
                ? std::optional<Type>(existing->second)
                : std::nullopt
        );
        m_Semantic.Variables.insert_or_assign(key, param.EvaluatedType);

        // Parametro variadico homogeneo T[...]: permite .length no corpo.
        const TypeExpression pExpr = TypeExpressionParser::Parse(param.Type.Text);
        if (pExpr.Kind == TypeExpressionKind::Array &&
            pExpr.ArrayKind == ArraySizeKind::Variadic)
        {
            m_VlaVariables.insert(key);
        }
    }

    for (auto& child : function.Children)
    {
        if (child) AnalyzeExpression(*child);
    }

    // Os locais existem so dentro do corpo, tal como os parametros: sair do
    // ambito apaga-os das tabelas para que uma funcao seguinte nao os veja.
    for (const std::string& local : m_BodyLocals)
    {
        m_Semantic.Variables.erase(local);
        m_Semantic.ConstVariables.erase(local);
        m_Semantic.RestrictedBuffers.erase(local);
        m_VlaVariables.erase(local);
    }

    m_BodyLocals.clear();
    m_CurrentFunctionNoFrame = false;
    m_CurrentFunctionUnsafe = false;
    m_VarStates.clear();
    m_VarStateOwners.clear();
    m_PendingThreadBorrows.clear();

    for (auto it = parameterVariables.rbegin(); it != parameterVariables.rend(); ++it)
    {
        m_VlaVariables.erase(it->first);
        if (it->second.has_value())
        {
            m_Semantic.Variables.insert_or_assign(it->first, *it->second);
        }
        else
        {
            m_Semantic.Variables.erase(it->first);
        }
    }

    m_CurrentReturnType.reset();
    m_CurrentFunctionName.clear();
    m_CurrentScopePrefix.clear();
}

bool SemanticAnalyzer::IsThreadSafeType(const Type& type) const
{
    if (!type.IsValid()) return false;
    if (type.IsAtomic()) return true;
    const Type base = type.IsPointer() && type.Pointee() ? *type.Pointee() : type;
    if (base.IsAtomic()) return true;
    if (const StructInfo* st = FindStruct(base))
    {
        bool hasLock = false;
        bool hasUnlock = false;
        for (const auto& m : st->Methods)
        {
            if (m.Name == "lock") hasLock = true;
            if (m.Name == "unlock") hasUnlock = true;
        }
        if (hasLock && hasUnlock) return true;
    }
    return false;
}

std::string SemanticAnalyzer::ExtractAddressOfVar(const Node* node)
{
    if (!node) return {};
    if (node->GetType() == NodeType::Unary)
    {
        const auto& u = static_cast<const UnaryNode&>(*node);
        if (u.Operation == UnaryOperation::AddressOf &&
            !u.Children.empty() && u.Children[0] &&
            u.Children[0]->GetType() == NodeType::VariableCall)
        {
            return static_cast<const VariableCallNode&>(*u.Children[0]).Name.Text;
        }
    }
    return {};
}

void SemanticAnalyzer::CheckVarReadable(const std::string& name, const SourceLocation& location)
{
    if (m_CurrentFunctionUnsafe) return;
    auto it = m_VarStates.find(name);
    if (it == m_VarStates.end()) return;
    if (it->second == VarState::SharedThread)
    {
        auto ownerIt = m_VarStateOwners.find(name);
        const std::string owner = ownerIt != m_VarStateOwners.end() ? ownerIt->second : "<future>";
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Variable '" + name + "' is shared with thread '" + owner +
                "'; call '" + owner + ".join()' before accessing it."
        );
    }
    else if (it->second == VarState::Moved)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Variable '" + name + "' has been moved and cannot be used."
        );
    }
}

void SemanticAnalyzer::CheckVarWritable(const std::string& name, const SourceLocation& location)
{
    if (m_CurrentFunctionUnsafe) return;
    auto it = m_VarStates.find(name);
    if (it == m_VarStates.end()) return;
    if (it->second == VarState::SharedThread)
    {
        auto ownerIt = m_VarStateOwners.find(name);
        const std::string owner = ownerIt != m_VarStateOwners.end() ? ownerIt->second : "<future>";
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Variable '" + name + "' is shared with thread '" + owner +
                "'; call '" + owner + ".join()' before modifying it."
        );
    }
    else if (it->second == VarState::Locked)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Variable '" + name + "' is currently locked and cannot be reassigned."
        );
    }
    else if (it->second == VarState::Moved)
    {
        // Reatribuicao restaura uma variavel movida para Normal.
        it->second = VarState::Normal;
    }
}

void SemanticAnalyzer::CheckCallBorrows(
    const FunctionCallNode& call,
    const std::vector<AttrList>* paramAttrs
)
{
    if (m_CurrentFunctionUnsafe) return;
    std::unordered_set<std::string> mutBorrowed;
    std::unordered_set<std::string> readBorrowed;

    for (std::size_t i = 0; i < call.Children.size(); ++i)
    {
        const std::string varName = ExtractAddressOfVar(call.Children[i].get());
        if (varName.empty()) continue;

        const bool isConstParam = paramAttrs && i < paramAttrs->size() &&
                                  (*paramAttrs)[i].Has(AttrId::Const);
        if (isConstParam)
        {
            if (mutBorrowed.contains(varName))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    call.Children[i]->GetLocation(),
                    "Variable '" + varName + "' is already mutably borrowed in this call."
                );
            }
            readBorrowed.insert(varName);
        }
        else
        {
            if (mutBorrowed.contains(varName) || readBorrowed.contains(varName))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    call.Children[i]->GetLocation(),
                    "Variable '" + varName + "' is already mutably borrowed in this call."
                );
            }
            mutBorrowed.insert(varName);
        }
    }
}

void SemanticAnalyzer::ReleaseThreadBorrows(const std::string& futureName)
{
    for (auto it = m_VarStateOwners.begin(); it != m_VarStateOwners.end(); )
    {
        if (it->second == futureName)
        {
            m_VarStates.erase(it->first);
            it = m_VarStateOwners.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

std::string SemanticAnalyzer::RestrictedBufferName(
    const Node& node
) const
{
    if (node.GetType() != NodeType::VariableCall)
    {
        return {};
    }

    const auto& variable = static_cast<const VariableCallNode&>(node);
    if (!m_Semantic.RestrictedBuffers.contains(variable.Name.Text))
    {
        return {};
    }

    const auto type = m_Semantic.Variables.find(variable.Name.Text);
    if (type == m_Semantic.Variables.end() || !type->second.IsBuffer())
    {
        return {};
    }

    return variable.Name.Text;
}

// Monta o simbolo concreto de uma instancia: 'Main::Ident$i32'. O sufixo so
// existe em funcoes instanciadas, pelo que os simbolos normais nao mudam.
static std::string MangledTemplateName(
    const std::string& baseName,
    const std::vector<Type>& argumentTypes
)
{
    std::string mangled = baseName;

    for (const Type& type : argumentTypes)
    {
        mangled += "$";
        mangled += type.Mangle();
    }

    return mangled;
}

// Parametros cujo tipo e exatamente b(auto): cada um infere o tipo concreto do
// seu proprio argumento. Devolve um mapa nome-do-parametro -> tipo concreto.
static std::unordered_map<std::string, Type> InferBufferParamTypeOverrides(
    const FunctionNode& generic,
    const std::vector<Type>& concreteTypes
)
{
    std::unordered_map<std::string, Type> overrides;
    const std::size_t count =
        std::min(generic.Parameters.size(), concreteTypes.size());

    for (std::size_t i = 0; i < count; ++i)
    {
        const TypeExpression pattern = TypeExpressionParser::Parse(
            generic.Parameters[i].Type.Text);

        if (pattern.Kind != TypeExpressionKind::AnyWidth || pattern.Text.empty())
        {
            continue;
        }

        if (std::tolower(static_cast<unsigned char>(pattern.Text[0])) != 'b')
        {
            continue;
        }

        if (!concreteTypes[i].IsBuffer())
        {
            continue;
        }

        overrides.emplace(generic.Parameters[i].Name.Text, concreteTypes[i]);
    }

    return overrides;
}

// Ordem canonica dos tipos usados no simbolo da instancia: classes numericas
// por ordem fixa e, por fim, cada parametro b(auto) na ordem dos parametros.
static std::vector<Type> BuildImplicitMangleTypes(
    const FunctionNode& generic,
    const std::unordered_map<char, Type>& widths,
    const std::unordered_map<std::string, Type>& paramOverrides
)
{
    std::vector<Type> types;

    for (char classChar : { 'i', 'u', 'f', 'q' })
    {
        auto it = widths.find(classChar);
        if (it != widths.end())
        {
            types.push_back(it->second);
        }
    }

    bool addedBuffer = false;
    for (const FunctionParameter& parameter : generic.Parameters)
    {
        auto it = paramOverrides.find(parameter.Name.Text);
        if (it != paramOverrides.end())
        {
            types.push_back(it->second);
            addedBuffer = true;
        }
    }

    if (!addedBuffer)
    {
        auto it = widths.find('b');
        if (it != widths.end())
        {
            types.push_back(it->second);
        }
    }

    return types;
}

bool SemanticAnalyzer::InstantiateTemplate(
    FunctionCallNode& callNode
)
{
    if (!m_World || callNode.TemplateArgs.empty())
    {
        return false;
    }

    const std::string baseName = callNode.Name.Text;
    auto templateIt = m_World->Templates.find(baseName);

    if (templateIt == m_World->Templates.end())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            callNode.GetLocation(),
            "Generic function '" + baseName + "' is not defined."
        );
        return false;
    }

    const TemplateFunctionInfo& info = templateIt->second;
    FunctionNode* generic = info.Node;

    if (!generic)
    {
        return false;
    }

    if (!info.IsExported &&
        info.OwnerModule != m_Semantic.ModuleName &&
        !m_Semantic.FriendModules.contains(info.OwnerModule))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0221_PrivateSymbolAccess,
            DiagnosticLevel::Error,
            callNode.GetLocation(),
            "Generic function '" + baseName + "' is local to module '" +
            info.OwnerModule + "' and is not accessible here."
        );
        return false;
    }

    if (callNode.TemplateArgs.size() != generic->TemplateParams.size())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            callNode.GetLocation(),
            "Generic function '" + baseName + "' expects " +
            std::to_string(generic->TemplateParams.size()) +
            " type argument(s), got " +
            std::to_string(callNode.TemplateArgs.size()) + "."
        );
        return false;
    }

    std::unordered_map<std::string, Type> substitutions;
    std::vector<Type> argumentTypes;
    argumentTypes.reserve(callNode.TemplateArgs.size());

    for (std::size_t i = 0; i < callNode.TemplateArgs.size(); ++i)
    {
        const Token& argument = callNode.TemplateArgs[i];
        // Os argumentos de tipo sao escritos no local da chamada: resolvem-se
        // no escopo do chamador, nao no modulo dono do template.
        auto resolved = m_TypeAnalyzer.ResolveType(argument.Text, m_CurrentScopePrefix);

        if (!resolved.has_value() || !resolved->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                argument.Location,
                "Unknown or unresolved type '" + argument.Text +
                "' in instantiation of '" + baseName + "'."
            );
            return false;
        }

        substitutions[generic->TemplateParams[i].Text] = *resolved;
        argumentTypes.push_back(*resolved);
    }

    // O dono instancia no seu proprio AST e nas suas tabelas. Quando a
    // chamada vem de outro modulo, a assinatura concreta e copiada para o
    // chamador para validar a chamada e emitir o simbolo externo.
    SemanticAnalyzer* owner = this;

    if (info.OwnerModule != m_Semantic.ModuleName)
    {
        auto ownerIt = m_World->Analyzers.find(info.OwnerModule);

        if (ownerIt == m_World->Analyzers.end() || !ownerIt->second)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                callNode.GetLocation(),
                "Cannot instantiate generic function '" + baseName +
                "': module '" + info.OwnerModule + "' is not available."
            );
            return false;
        }

        owner = ownerIt->second;
    }

    const std::string mangledName = MangledTemplateName(baseName, argumentTypes);
    FunctionSignature signature;
    owner->InstantiateTemplateFunction(info, mangledName, substitutions, {}, signature);

    if (!signature.ReturnType.IsValid())
    {
        return false;
    }

    m_Semantic.Functions.insert_or_assign(mangledName, signature);
    callNode.Name.Text = mangledName;
    callNode.TemplateArgs.clear();
    return true;
}

bool SemanticAnalyzer::InstantiateImplicitTemplate(
    FunctionCallNode& function,
    const TemplateFunctionInfo& info,
    FunctionNode& generic,
    const std::vector<Type>& argumentTypes
)
{
    const std::string baseName = function.Name.Text;

    if (!info.IsExported &&
        info.OwnerModule != m_Semantic.ModuleName &&
        !m_Semantic.FriendModules.contains(info.OwnerModule))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0221_PrivateSymbolAccess,
            DiagnosticLevel::Error,
            function.GetLocation(),
            "Generic function '" + baseName + "' is local to module '" +
            info.OwnerModule + "' and is not accessible here."
        );
        return false;
    }

    if (SignatureHasPatternVariadic(generic))
    {
        const std::size_t fixedCount = generic.Parameters.size() - 1;
        if (argumentTypes.size() < fixedCount)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Variadic generic function '" + baseName + "' expects at least " +
                std::to_string(fixedCount) + " argument(s), got " +
                std::to_string(argumentTypes.size()) + "."
            );
            return false;
        }

        const FunctionParameter& varParam = generic.Parameters.back();
        const TypeExpression varExpr = TypeExpressionParser::Parse(varParam.Type.Text);
        const auto resolveCtx = m_TypeAnalyzer.MakeTypeResolverContext(ScopePrefixOf(baseName));

        std::vector<Type> packTypes;
        packTypes.reserve(argumentTypes.size() - fixedCount);
        for (std::size_t i = fixedCount; i < argumentTypes.size(); ++i)
        {
            if (!argumentTypes[i].IsValid()) return false;
            if (!TypeAnalyzer::MatchesTypePattern(argumentTypes[i], *varExpr.Left, resolveCtx))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "Argument " + std::to_string(i + 1) + " of variadic function '" + baseName +
                    "' with type '" + argumentTypes[i].DisplayName() +
                    "' does not match pattern '" + varExpr.Left->ToString() + "'."
                );
                return false;
            }
            packTypes.push_back(argumentTypes[i]);
        }

        std::unordered_map<char, Type> widths;
        std::vector<Type> mangleTypes;
        for (std::size_t i = 0; i < fixedCount; ++i)
        {
            if (!argumentTypes[i].IsValid()) return false;
            const TypeExpression pattern = TypeExpressionParser::Parse(generic.Parameters[i].Type.Text);
            if (ContainsAnyWidth(pattern) &&
                !InferAnyWidthPattern(pattern, argumentTypes[i], widths))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "Cannot infer width for parameter '" + generic.Parameters[i].Name.Text +
                    "' of variadic function '" + baseName + "'."
                );
                return false;
            }
            mangleTypes.push_back(argumentTypes[i]);
        }
        for (const Type& pt : packTypes) mangleTypes.push_back(pt);

        const std::string mangledName = MangledTemplateName(baseName, mangleTypes);
        SemanticAnalyzer* owner = this;
        if (info.OwnerModule != m_Semantic.ModuleName)
        {
            auto ownerIt = m_World->Analyzers.find(info.OwnerModule);
            if (ownerIt == m_World->Analyzers.end() || !ownerIt->second) return false;
            owner = ownerIt->second;
        }

        auto existing = owner->m_Semantic.Functions.find(mangledName);
        if (existing != owner->m_Semantic.Functions.end())
        {
            m_Semantic.Functions.insert_or_assign(mangledName, existing->second);
            function.Name.Text = mangledName;
            return true;
        }

        std::unique_ptr<FunctionNode> clone = CloneFunction(generic);
        clone->Name.Text = mangledName;
        clone->TemplateParams.clear();
        clone->IsTemplateInstance = true;
        clone->IsImplicitTemplate = false;
        clone->IsExported = true;

        const std::string packName = varParam.Name.Text;
        const SourceLocation packLoc = varParam.Name.Location;
        clone->Parameters.pop_back();
        for (std::size_t k = 0; k < packTypes.size(); ++k)
        {
            Token tTok;
            tTok.Type = TokenType::Identifier;
            tTok.Text = packTypes[k].DisplayName();
            tTok.Location = packLoc;
            Token nTok;
            nTok.Type = TokenType::Identifier;
            nTok.Text = packName + "__" + std::to_string(k);
            nTok.Location = packLoc;
            clone->Parameters.emplace_back(tTok, nTok);
        }

        for (auto& stmt : clone->Children)
        {
            RewritePackAccesses(stmt, packName, packTypes.size());
        }

        auto savedParamTypes = owner->m_TypeAnalyzer.TemplateTypeParams();
        auto savedWidths = owner->m_TypeAnalyzer.ImplicitWidthParams();
        auto savedOverrides = owner->m_ParamTypeOverrides;
        owner->m_TypeAnalyzer.TemplateTypeParams().clear();
        owner->m_TypeAnalyzer.ImplicitWidthParams() = widths;
        owner->m_ParamTypeOverrides.clear();
        for (std::size_t k = 0; k < packTypes.size(); ++k)
        {
            owner->m_ParamTypeOverrides[packName + "__" + std::to_string(k)] = packTypes[k];
        }
        owner->DeclareFunction(*clone);
        owner->m_ParamTypeOverrides = savedOverrides;
        owner->m_TypeAnalyzer.TemplateTypeParams() = savedParamTypes;
        owner->m_TypeAnalyzer.ImplicitWidthParams() = savedWidths;

        auto inserted = owner->m_Semantic.Functions.find(mangledName);
        if (inserted == owner->m_Semantic.Functions.end()) return false;

        FunctionNode* rawClone = clone.get();
        owner->AppendInstantiatedFunction(*info.Node, std::move(clone));
        if (owner->m_World)
        {
            TemplateInstantiationJob job;
            job.Owner = owner;
            job.Function = rawClone;
            job.Substitutions = {};
            job.WidthSubstitutions = widths;
            owner->m_World->Pending.push_back(std::move(job));
        }

        m_Semantic.Functions.insert_or_assign(mangledName, inserted->second);
        function.Name.Text = mangledName;
        return true;
    }

    if (argumentTypes.size() != generic.Parameters.size())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            function.GetLocation(),
            "Generic function '" + baseName + "' expects " +
            std::to_string(generic.Parameters.size()) +
            " argument(s), got " + std::to_string(argumentTypes.size()) + "."
        );
        return false;
    }

    std::unordered_map<char, Type> widths;

    for (std::size_t i = 0; i < generic.Parameters.size(); ++i)
    {
        if (!argumentTypes[i].IsValid())
        {
            // O argumento ja foi diagnosticado; sem tipo nao ha inferencia.
            return false;
        }

        const TypeExpression pattern = TypeExpressionParser::Parse(
            generic.Parameters[i].Type.Text);

        if (!ContainsAnyWidth(pattern))
        {
            continue;
        }

        if (!InferAnyWidthPattern(pattern, argumentTypes[i], widths))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Cannot infer the width of parameter '" +
                generic.Parameters[i].Name.Text + "' of generic function '" +
                baseName + "' from argument type '" +
                argumentTypes[i].DisplayName() + "'."
            );
            return false;
        }
    }

    if (!AllSignatureWidthsBound(generic, widths))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            function.GetLocation(),
            "Cannot infer all type widths of generic function '" + baseName +
            "'; the return type or a parameter uses a class that no argument fixes."
        );
        return false;
    }

    // Nome canonico: classes por ordem fixa, para que chamadas equivalentes em
    // modulos diferentes produzam o mesmo simbolo.
    const auto paramOverrides =
        InferBufferParamTypeOverrides(generic, argumentTypes);
    const std::vector<Type> mangleTypes =
        BuildImplicitMangleTypes(generic, widths, paramOverrides);

    const std::string mangledName = MangledTemplateName(baseName, mangleTypes);

    SemanticAnalyzer* owner = this;

    if (info.OwnerModule != m_Semantic.ModuleName)
    {
        auto ownerIt = m_World->Analyzers.find(info.OwnerModule);

        if (ownerIt == m_World->Analyzers.end() || !ownerIt->second)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Cannot instantiate generic function '" + baseName +
                "': module '" + info.OwnerModule + "' is not available."
            );
            return false;
        }

        owner = ownerIt->second;
    }

    FunctionSignature signature;
    owner->InstantiateTemplateFunction(
        info, mangledName, {}, widths, signature, paramOverrides);

    if (!signature.ReturnType.IsValid())
    {
        return false;
    }

    m_Semantic.Functions.insert_or_assign(mangledName, signature);
    function.Name.Text = mangledName;
    return true;
}

void SemanticAnalyzer::InstantiateTemplateFunction(
    const TemplateFunctionInfo& info,
    const std::string& mangledName,
    const std::unordered_map<std::string, Type>& substitutions,
    const std::unordered_map<char, Type>& widths,
    FunctionSignature& outSignature,
    const std::unordered_map<std::string, Type>& paramTypeOverrides
)
{
    auto existing = m_Semantic.Functions.find(mangledName);

    if (existing != m_Semantic.Functions.end())
    {
        outSignature = existing->second;
        return;
    }

    if (!info.Node)
    {
        return;
    }

    std::unique_ptr<FunctionNode> clone = CloneFunction(*info.Node);
    clone->Name.Text = mangledName;
    clone->TemplateParams.clear();
    clone->IsTemplateInstance = true;
    clone->IsImplicitTemplate = false;
    // A instancia concreta tem de estar visivel aos modulos que a referenciam,
    // mesmo quando o template generico e 'local' ao modulo dono.
    clone->IsExported = true;

    // DeclareFunction resolve 'T' e i(auto)/u(auto)/... atraves dos mapas de
    // substituicoes ativos.
    auto savedParamTypes = m_TypeAnalyzer.TemplateTypeParams();
    auto savedWidths = m_TypeAnalyzer.ImplicitWidthParams();
    auto savedOverrides = m_ParamTypeOverrides;
    m_TypeAnalyzer.TemplateTypeParams() = substitutions;
    m_TypeAnalyzer.ImplicitWidthParams() = widths;
    m_ParamTypeOverrides = paramTypeOverrides;
    DeclareFunction(*clone);
    m_ParamTypeOverrides = savedOverrides;
    m_TypeAnalyzer.TemplateTypeParams() = savedParamTypes;
    m_TypeAnalyzer.ImplicitWidthParams() = savedWidths;

    auto inserted = m_Semantic.Functions.find(mangledName);

    if (inserted == m_Semantic.Functions.end())
    {
        // DeclareFunction ja diagnosticou o problema; nao ha assinatura.
        return;
    }

    outSignature = inserted->second;

    FunctionNode* rawClone = clone.get();
    AppendInstantiatedFunction(*info.Node, std::move(clone));

    if (m_World)
    {
        TemplateInstantiationJob job;
        job.Owner = this;
        job.Function = rawClone;
        job.Substitutions = substitutions;
        job.WidthSubstitutions = widths;
        m_World->Pending.push_back(std::move(job));
    }
}

std::optional<std::string> SemanticAnalyzer::FindFunctionByName(
    const std::string& name
) const
{
    // Nome exato primeiro.
    if (m_Semantic.Functions.contains(name))
    {
        return name;
    }

    // Sufixo apos '::' (ex: 'Main::println' -> 'println' nao serve; procura
    // o nome simples em qualquer modulo).
    auto colonPos = name.find("::");
    if (colonPos != std::string::npos)
    {
        const std::string base = name.substr(colonPos + 2);
        if (m_Semantic.Functions.contains(base))
        {
            return base;
        }
    }

    return std::nullopt;
}

bool SemanticAnalyzer::InstantiateImplicitTemplateFromExpected(
    UnaryNode& node,
    const TemplateFunctionInfo& info,
    FunctionNode& generic,
    const Type* expected
)
{
    const std::string baseName = static_cast<VariableCallNode&>(*node.Children[0]).Name.Text;

    if (!info.IsExported &&
        info.OwnerModule != m_Semantic.ModuleName &&
        !m_Semantic.FriendModules.contains(info.OwnerModule))
    {
        m_Diagnostics.Add(
            DiagnosticCode::E0221_PrivateSymbolAccess,
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Generic function '" + baseName + "' is local to module '" +
            info.OwnerModule + "' and is not accessible here."
        );
        return false;
    }

    if (expected->ParamTypes.size() != generic.Parameters.size())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Generic function '" + baseName + "' expects " +
            std::to_string(generic.Parameters.size()) +
            " argument(s), expected type provides " +
            std::to_string(expected->ParamTypes.size()) + "."
        );
        return false;
    }

    std::unordered_map<char, Type> widths;

    for (std::size_t i = 0; i < generic.Parameters.size(); ++i)
    {
        if (!expected->ParamTypes[i].IsValid())
        {
            return false;
        }

        const TypeExpression pattern = TypeExpressionParser::Parse(
            generic.Parameters[i].Type.Text);

        if (!ContainsAnyWidth(pattern))
        {
            continue;
        }

        if (!InferAnyWidthPattern(pattern, expected->ParamTypes[i], widths))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Cannot infer the width of parameter '" +
                generic.Parameters[i].Name.Text + "' of generic function '" +
                baseName + "' from expected type '" +
                expected->ParamTypes[i].DisplayName() + "'."
            );
            return false;
        }
    }

    if (!AllSignatureWidthsBound(generic, widths))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Cannot infer all type widths of generic function '" + baseName +
            "'; the return type or a parameter uses a class that no argument fixes."
        );
        return false;
    }

    // Nome canonico: classes por ordem fixa.
    const auto paramOverrides =
        InferBufferParamTypeOverrides(generic, expected->ParamTypes);
    const std::vector<Type> mangleTypes =
        BuildImplicitMangleTypes(generic, widths, paramOverrides);

    const std::string mangledName = MangledTemplateName(baseName, mangleTypes);

    SemanticAnalyzer* owner = this;

    if (info.OwnerModule != m_Semantic.ModuleName)
    {
        auto ownerIt = m_World->Analyzers.find(info.OwnerModule);

        if (ownerIt == m_World->Analyzers.end() || !ownerIt->second)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Cannot instantiate generic function '" + baseName +
                "': module '" + info.OwnerModule + "' is not available."
            );
            return false;
        }

        owner = ownerIt->second;
    }

    FunctionSignature signature;
    owner->InstantiateTemplateFunction(
        info, mangledName, {}, widths, signature, paramOverrides);

    if (!signature.ReturnType.IsValid())
    {
        return false;
    }

    m_Semantic.Functions.insert_or_assign(mangledName, signature);

    // Reescreve o nome do operando do AddressOf para o nome mangled.
    auto& varCall = static_cast<VariableCallNode&>(*node.Children[0]);
    varCall.Name.Text = mangledName;
    return true;
}

std::optional<Type> SemanticAnalyzer::InstantiateStructTemplate(
    std::string_view baseName,
    std::string_view argsText,
    const std::string& scope,
    std::optional<SourceLocation> loc
)
{
    auto result = m_TypeAnalyzer.InstantiateStructTemplate(
        baseName, argsText, scope, loc);
    if (!result || !result->IsValid())
    {
        return result;
    }

    const std::string mangledName = result->Name;

    // Especializa e registra metodos Go-style do template de struct generico.
    StructNode* instNode = m_TypeAnalyzer.FindStructNode(mangledName);
    if (instNode && !instNode->Methods.empty())
    {
        // Garante que o StructInfo existe e o layout ja foi calculado.
        auto infoIt = m_Semantic.Structs.find(mangledName);
        if (infoIt != m_Semantic.Structs.end() && infoIt->second.LaidOut)
        {
            StructInfo& info = infoIt->second;

            const auto prevTemplateParams = m_TypeAnalyzer.TemplateTypeParams();
            m_TypeAnalyzer.TemplateTypeParams().clear();

            for (auto& methodDecl : instNode->Methods)
            {
                auto* fn = methodDecl.Function.get();
                if (!fn) continue;

                // Nome qualificado: 'mangledStruct::methodName'
                std::string qualifiedName = mangledName + "::" + fn->Name.Text;

                // Clona o FunctionNode com o nome qualificado.
                auto methodFn = std::make_unique<FunctionNode>(
                    Token{TokenType::Identifier, qualifiedName, fn->Name.Location},
                    fn->Name.Location
                );
                methodFn->ReturnType = fn->ReturnType;
                methodFn->IsExported = true;
                methodFn->Attrs = fn->Attrs;
                methodFn->IsTemplateInstance = true;
                methodFn->TemplateParams.clear();

                // Copia parametros (incluindo receiver).
                for (auto& param : fn->Parameters)
                {
                    methodFn->Parameters.push_back(param);
                }

                // Copia o corpo.
                for (auto& child : fn->Children)
                {
                    if (child)
                    {
                        methodFn->Children.push_back(CloneNode(*child));
                    }
                }

                // DeclareFunction resolve tipos (incluindo 'T' via TemplateTypeParams).
                auto savedOverrides = m_ParamTypeOverrides;
                m_ParamTypeOverrides.clear();
                DeclareFunction(*methodFn, m_Semantic.ModuleName);
                m_ParamTypeOverrides = savedOverrides;

                auto sigIt = m_Semantic.Functions.find(qualifiedName);
                if (sigIt != m_Semantic.Functions.end())
                {
                    // Adiciona StructMethod ao layout da struct.
                    StructMethod sm;
                    sm.Name = fn->Name.Text;
                    sm.ReceiverName = methodDecl.ReceiverName.Text;
                    sm.IsPointerReceiver = methodDecl.IsPointerReceiver;
                    sm.Signature = sigIt->second;
                    info.Methods.push_back(std::move(sm));

                    // Adiciona ao AST para codegen encontrar a funcao.
                    bool inserted = false;
                    for (auto& progChild : m_Program.Children)
                    {
                        if (progChild && progChild->GetType() == NodeType::Section)
                        {
                            auto* section = static_cast<SectionNode*>(progChild.get());
                            section->Children.push_back(std::move(methodFn));
                            inserted = true;
                            break;
                        }
                    }
                    if (!inserted)
                    {
                        m_Program.Children.push_back(std::move(methodFn));
                    }
                }
            }

            m_TypeAnalyzer.TemplateTypeParams() = prevTemplateParams;
        }
    }

    return result;
}

void SemanticAnalyzer::AnalyzeTemplateInstance(
    FunctionNode& instance,
    const std::unordered_map<std::string, Type>& substitutions,
    const std::unordered_map<char, Type>& widths
)
{
    auto savedParamTypes = m_TypeAnalyzer.TemplateTypeParams();
    auto savedWidths = m_TypeAnalyzer.ImplicitWidthParams();
    m_TypeAnalyzer.TemplateTypeParams() = substitutions;
    m_TypeAnalyzer.ImplicitWidthParams() = widths;
    AnalyzeFunctionBody(instance);
    m_TypeAnalyzer.TemplateTypeParams() = savedParamTypes;
    m_TypeAnalyzer.ImplicitWidthParams() = savedWidths;
}

void SemanticAnalyzer::AppendInstantiatedFunction(
    const FunctionNode& generic,
    std::unique_ptr<FunctionNode> clone
)
{
    for (std::size_t i = 0; i < m_Program.Children.size(); ++i)
    {
        Node* child = m_Program.Children[i].get();

        if (!child)
        {
            continue;
        }

        if (child == &generic)
        {
            m_Program.Children.push_back(std::move(clone));
            return;
        }

        if (child->GetType() != NodeType::Section)
        {
            continue;
        }

        for (std::size_t j = 0; j < child->Children.size(); ++j)
        {
            if (child->Children[j].get() == &generic)
            {
                child->Children.push_back(std::move(clone));
                return;
            }
        }
    }

    // Fallback defensivo: sem seccao localizada, a instancia vai para o topo.
    m_Program.Children.push_back(std::move(clone));
}

Type SemanticAnalyzer::AnalyzeFunctionCall(
    FunctionCallNode& function
)
{
    std::string name = function.Name.Text;
    const bool explicitTemplateArgs = !function.TemplateArgs.empty();

    // Chamada indireta: callee e uma expressao (ex.: table[0](args) ou
    // f(args) com ponteiro de funcao). Analisa o callee para obter o tipo
    // FunctionPointer; sem validacao de tipos de argumentos; retorno = SubType.
    if (function.IsIndirectCall && function.CalleeBase)
    {
        Type calleeType = AnalyzeExpression(*function.CalleeBase);
        if (!calleeType.IsValid() || !calleeType.IsFunctionPointer())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Indirect call requires a function pointer, but got '" +
                calleeType.DisplayName() + "'."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // Argumentos: apenas analisa, sem validar tipos contra assinatura.
        for (auto& child : function.Children)
        {
            if (child)
            {
                AnalyzeExpression(*child);
            }
        }

        auto subType = calleeType.SubType;
        function.EvaluatedType = subType && subType->IsValid()
            ? *subType
            : Type::MakeVoid();
        return function.EvaluatedType;
    }

    // Detectar chamadas de metodo builtin de atomic<T>: .exchange() ou .cas().
    // So se aplica a chamadas de metodo (receiver.metodo) com receiver do tipo atomic<T>.
    if (function.IsMethodCall && function.CalleeBase)
    {
        auto* member = static_cast<MemberAccessNode*>(function.CalleeBase.get());
        if (member && !member->Children.empty())
        {
            Type receiverType = AnalyzeExpression(*member->Children[0]);
            if (receiverType.IsValid() && receiverType.IsAtomic())
            {
                const std::string methodName = member->FieldName.Text;
                if (methodName == "exchange")
                {
                    function.IsAtomicMethod = true;
                    function.AtomicMethodKind = AtomicMethod::Exchange;
                }
                else if (methodName == "cas")
                {
                    function.IsAtomicMethod = true;
                    function.AtomicMethodKind = AtomicMethod::Cas;
                }
            }
        }
    }

    // Chamada de metodo builtin de atomic<T>: .exchange() ou .cas().
    // O receiver e um atomic<T>; nao ha funcao registrada, o lowering emite
    // AtomicExchange/AtomicCas opcodes diretamente.
    if (function.IsAtomicMethod && function.CalleeBase)
    {
        auto* member = static_cast<MemberAccessNode*>(function.CalleeBase.get());
        if (!member || member->Children.empty())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Invalid atomic method call: missing receiver."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        Type receiverType = AnalyzeExpression(*member->Children[0]);
        if (!receiverType.IsValid() || !receiverType.IsAtomic())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Atomic method '" + std::string(function.Name.Text) +
                "' requires an atomic<T> receiver, got '" +
                receiverType.DisplayName() + "'."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // O tipo interno do atomic<T>.
        const std::shared_ptr<Type> valueType = receiverType.SubType;
        if (!valueType || !valueType->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Atomic type '" + receiverType.DisplayName() +
                "' has no valid value type."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // Analisa os argumentos.
        std::vector<Type> argumentTypes;
        argumentTypes.reserve(function.Children.size());
        for (auto& child : function.Children)
        {
            argumentTypes.push_back(
                child ? AnalyzeExpression(*child) : Type::MakeInvalid());
        }

        if (function.AtomicMethodKind == AtomicMethod::Exchange)
        {
            // atomic<T>.exchange(novo) -> T
            if (argumentTypes.size() != 1)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "atomic<T>.exchange() expects exactly 1 argument, got " +
                    std::to_string(argumentTypes.size()) + "."
                );
                function.EvaluatedType = Type::MakeInvalid();
                return function.EvaluatedType;
            }
            const Type& argType = argumentTypes[0];
            if (!argType.IsValid() || !(
                    argType.CanAssignFrom(*valueType) ||
                    valueType->CanAssignFrom(argType)))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "atomic<T>.exchange() argument must be assignable to '" +
                    valueType->DisplayName() + "', got '" +
                    argType.DisplayName() + "'."
                );
                function.EvaluatedType = Type::MakeInvalid();
                return function.EvaluatedType;
            }
            function.EvaluatedType = *valueType;
        }
        else if (function.AtomicMethodKind == AtomicMethod::Cas)
        {
            // atomic<T>.cas(esperado, novo) -> u1
            if (argumentTypes.size() != 2)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "atomic<T>.cas() expects exactly 2 arguments, got " +
                    std::to_string(argumentTypes.size()) + "."
                );
                function.EvaluatedType = Type::MakeInvalid();
                return function.EvaluatedType;
            }
            const Type& expectedType = argumentTypes[0];
            const Type& newType = argumentTypes[1];
            bool ok = true;
            if (!expectedType.IsValid() ||
                !(
                    expectedType.CanAssignFrom(*valueType) ||
                    valueType->CanAssignFrom(expectedType)
                ))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "atomic<T>.cas() expected argument must be '" +
                    valueType->DisplayName() + "', got '" +
                    expectedType.DisplayName() + "'."
                );
                ok = false;
            }
            if (!newType.IsValid() ||
                !(
                    newType.CanAssignFrom(*valueType) ||
                    valueType->CanAssignFrom(newType)
                ))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "atomic<T>.cas() desired argument must be '" +
                    valueType->DisplayName() + "', got '" +
                    newType.DisplayName() + "'."
                );
                ok = false;
            }
            if (!ok)
            {
                function.EvaluatedType = Type::MakeInvalid();
                return function.EvaluatedType;
            }
            function.EvaluatedType = Type::MakeUnsigned(1); // u1
        }

        function.IsMethodCall = false; // Ja foi processado; nao e metodo Go-style
        return function.EvaluatedType;
    }

    // Chamada de metodo builtin de future<T>: .join() ou .try_join().
    // O receiver e um future<T>; o lowering emite Call para runtime helper.
    if (function.IsMethodCall && function.CalleeBase)
    {
        auto* member = static_cast<MemberAccessNode*>(function.CalleeBase.get());
        if (member && !member->Children.empty())
        {
            Type receiverType = AnalyzeExpression(*member->Children[0]);
            if (receiverType.IsValid() && receiverType.IsFuture())
            {
                const std::string methodName = member->FieldName.Text;
                if (methodName == "join")
                {
                    function.IsFutureMethod = true;
                    function.FutureMethodKind = FutureMethod::Join;
                    
                    // Analisa argumentos (nenhum para join)
                    std::vector<Type> argumentTypes;
                    argumentTypes.reserve(function.Children.size());
                    for (auto& child : function.Children)
                    {
                        argumentTypes.push_back(
                            child ? AnalyzeExpression(*child) : Type::MakeInvalid());
                    }
                    
                    if (argumentTypes.size() != 0)
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            function.GetLocation(),
                            "future<T>.join() expects 0 arguments, got " +
                            std::to_string(argumentTypes.size()) + "."
                        );
                        function.EvaluatedType = Type::MakeInvalid();
                        return function.EvaluatedType;
                    }
                    
                    // join() libera emprestimos shared_thread associados a este future (Q19).
                    if (member->Children.size() >= 1 &&
                        member->Children[0] &&
                        member->Children[0]->GetType() == NodeType::VariableCall)
                    {
                        const auto& futureVar = static_cast<const VariableCallNode&>(*member->Children[0]);
                        ReleaseThreadBorrows(futureVar.Name.Text);
                    }

                    // join() retorna T (o tipo interno do future)
                    if (receiverType.SubType && receiverType.SubType->IsValid())
                    {
                        function.EvaluatedType = *receiverType.SubType;
                    }
                    else
                    {
                        function.EvaluatedType = Type::MakeVoid();
                    }
                    function.IsMethodCall = false;
                    return function.EvaluatedType;
                }
                else if (methodName == "try_join")
                {
                    function.IsFutureMethod = true;
                    function.FutureMethodKind = FutureMethod::TryJoin;
                    
                    // Analisa argumentos (timeout: u32)
                    std::vector<Type> argumentTypes;
                    argumentTypes.reserve(function.Children.size());
                    for (auto& child : function.Children)
                    {
                        argumentTypes.push_back(
                            child ? AnalyzeExpression(*child) : Type::MakeInvalid());
                    }
                    
                    if (argumentTypes.size() != 1)
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            function.GetLocation(),
                            "future<T>.try_join() expects 1 argument (timeout: u32), got " +
                            std::to_string(argumentTypes.size()) + "."
                        );
                        function.EvaluatedType = Type::MakeInvalid();
                        return function.EvaluatedType;
                    }
                    
                    const Type& timeoutType = argumentTypes[0];
                    if (!timeoutType.IsUnsigned() || timeoutType.Bits != 32)
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            function.GetLocation(),
                            "future<T>.try_join() timeout must be u32, got '" +
                            timeoutType.DisplayName() + "'."
                        );
                        function.EvaluatedType = Type::MakeInvalid();
                        return function.EvaluatedType;
                    }
                    
                    // try_join() retorna u1 (bool)
                    function.EvaluatedType = Type::MakeUnsigned(1);
                    function.IsMethodCall = false;
                    return function.EvaluatedType;
                }
            }
        }
    }

    // Chamada de método Go-style: receiver.metodo(args).
    // Transforma em uma chamada normal com o receiver como primeiro argumento.
    if (function.IsMethodCall && function.CalleeBase)
    {
        // Analisa o receiver (base do MemberAccess).
        auto* member = static_cast<MemberAccessNode*>(function.CalleeBase.get());
        if (!member || member->Children.empty())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Invalid method call: missing receiver."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        Type receiverType = AnalyzeExpression(*member->Children[0]);
        if (!receiverType.IsValid())
        {
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // Desenrola ponteiro se necessário.
        Type structType = receiverType;
        if (structType.IsPointer() && structType.Pointee())
        {
            structType = *structType.Pointee();
        }

        const StructInfo* structInfo = FindStruct(structType);

        if (!structInfo)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Cannot find struct info for '" + structType.DisplayName() +
                "' (kind=" + std::to_string((int)structType.Kind) +
                ", name='" + structType.Name + "')."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // Procura o método na struct.
        const StructMethod* methodInfo = nullptr;
        for (const auto& m : structInfo->Methods)
        {
            if (m.Name == name)
            {
                methodInfo = &m;
                break;
            }
        }

        if (!methodInfo)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                member->FieldName.Location,
                "Struct '" + structInfo->Name + "' has methods: " +
                (structInfo->Methods.empty() ? "(none)" : "") +
                " for '" + name + "'."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // Nome qualificado da função: 'escopo::Struct::metodo'
        // structInfo->Name ja inclui o prefixo do modulo (ex: "Main::Point").
        std::string qualifiedName = structInfo->Name + "::" + name;

        // Analisa os argumentos originais (sem o receiver).
        std::vector<Type> argumentTypes;
        argumentTypes.reserve(function.Children.size());
        for (auto& child : function.Children)
        {
            argumentTypes.push_back(
                child ? AnalyzeExpression(*child) : Type::MakeInvalid());
        }

        // Procura a função registrada para este método.
        auto functionIt = m_Semantic.Functions.find(qualifiedName);
        if (functionIt == m_Semantic.Functions.end())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Method '" + name + "' of struct '" + structInfo->Name +
                "' is not registered."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        const FunctionSignature& sig = functionIt->second;

        // Valida contagem de argumentos (receiver + argumentos originais).
        std::size_t expectedParams = sig.ParameterTypes.size();
        if (argumentTypes.size() + 1 != expectedParams)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                function.GetLocation(),
                "Method '" + name + "' expects " +
                std::to_string(expectedParams - 1) +
                " argument(s), got " + std::to_string(argumentTypes.size()) + "."
            );
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // Valida tipos de argumentos (pula o primeiro parâmetro, que é o receiver).
        bool ok = true;
        for (std::size_t i = 0; i < argumentTypes.size(); ++i)
        {
            const Type& expected = sig.ParameterTypes[i + 1];
            const Type& actual = argumentTypes[i];
            if (!actual.IsValid() || !expected.IsValid()) continue;

            bool compatible = expected.CanAssignFrom(actual)
                || expected.Representation().CanAssignFrom(actual.Representation());

            if (!compatible)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    function.GetLocation(),
                    "Argument " + std::to_string(i + 1) + " to method '" + name +
                    "': expected '" + expected.DisplayName() +
                    "', got '" + actual.DisplayName() + "'."
                );
                ok = false;
            }
        }
        if (!ok)
        {
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        // Insere o receiver como primeiro argumento para o lowering,
        // aplicando auto-ref (T -> T*) ou auto-deref (T* -> T) quando
        // necessario (decisao Q13).
        function.Name.Text = qualifiedName;
        auto receiverNode = std::move(member->Children[0]);
        if (!sig.ParameterTypes.empty())
        {
            const Type& expectedReceiver = sig.ParameterTypes[0];
            if (expectedReceiver.IsPointer() && !receiverType.IsPointer())
            {
                auto addrNode = std::make_unique<UnaryNode>(
                    UnaryOperation::AddressOf,
                    std::move(receiverNode),
                    function.GetLocation()
                );
                addrNode->EvaluatedType = expectedReceiver;
                receiverNode = std::move(addrNode);
            }
            else if (!expectedReceiver.IsPointer() && receiverType.IsPointer() &&
                     !IsStructType(expectedReceiver) && !expectedReceiver.IsBuffer() &&
                     !expectedReceiver.IsArray())
            {
                auto derefNode = std::make_unique<UnaryNode>(
                    UnaryOperation::Deref,
                    std::move(receiverNode),
                    function.GetLocation()
                );
                derefNode->EvaluatedType = expectedReceiver;
                receiverNode = std::move(derefNode);
            }
        }
        function.Children.insert(function.Children.begin(), std::move(receiverNode));
        function.IsMethodCall = false; // Já foi processado

        function.EvaluatedType = sig.ReturnType;
        return function.EvaluatedType;
    }

    if (explicitTemplateArgs)
    {
        if (!InstantiateTemplate(function))
        {
            function.EvaluatedType = Type::MakeInvalid();
            return function.EvaluatedType;
        }

        name = function.Name.Text;
    }

    FunctionCallSignature signature;
    signature.Location = function.GetLocation();

    // Analisa todos os argumentos primeiro: a inferencia dos templates
    // implicitos (i(auto), u(auto), ...) depende dos tipos concretos.
    std::vector<Type> argumentTypes;
    argumentTypes.reserve(function.Children.size());

    for (auto& child : function.Children)
    {
        argumentTypes.push_back(
            child ? AnalyzeExpression(*child) : Type::MakeInvalid());
    }

    // Chamada indireta via variavel ponteiro para funcao: f(args).
    // A variavel fp tem prioridade sobre uma funcao de mesmo nome.
    // Sem validacao de tipos de argumentos; retorno = SubType do fp;
    // nao regista em FunctionCalls (o lowering emite CallPtr).
    {
        std::optional<Type> fpType;
        auto varIt = m_Semantic.Variables.find(name);
        if (varIt != m_Semantic.Variables.end() && varIt->second.IsFunctionPointer())
        {
            fpType = varIt->second;
        }
        else
        {
            // Tenta o sufixo apos '::' (ex: 'Main::f' -> 'f').
            auto colonPos = name.find("::");
            if (colonPos != std::string::npos)
            {
                auto baseIt = m_Semantic.Variables.find(name.substr(colonPos + 2));
                if (baseIt != m_Semantic.Variables.end() && baseIt->second.IsFunctionPointer())
                {
                    fpType = baseIt->second;
                }
            }
        }

        if (fpType.has_value())
        {
            const Type& fp = *fpType;
            auto subType = fp.SubType;
            function.EvaluatedType = subType && subType->IsValid()
                ? *subType
                : Type::MakeVoid();
            return function.EvaluatedType;
        }
    }

    const FunctionSignature* functionSignature = nullptr;

    // Procura na tabela local do modulo primeiro (funcoes definidas neste modulo).
    auto functionIt = m_Semantic.Functions.find(name);

    if (functionIt != m_Semantic.Functions.end())
    {
        functionSignature = &functionIt->second;
    }
    else
    {
        // Fallback para a tabela de simbolos unificada (funcoes importadas via
        // cimport de outros modulos ou headers C).
        // Tenta primeiro o nome completo (ex: Main::add), depois apenas o nome
        // simples (ex: add) para lidar com o prefixo de modulo automatico.
        auto tryLookup = [&](std::string_view lookupName) -> std::optional<SymbolEntry> {
            return m_Semantic.GetSymbolTable().lookup(m_Semantic.ModuleName, lookupName);
        };

        auto symEntry = tryLookup(name);
        if (!symEntry.has_value() || symEntry->kind != SymbolKind::Function)
        {
            // Se o nome tem '::', tenta apenas a parte apos o '::'.
            auto colonPos = name.find("::");
            if (colonPos != std::string::npos)
            {
                symEntry = tryLookup(name.substr(colonPos + 2));
            }
        }
        if (!symEntry.has_value() || symEntry->kind != SymbolKind::Function)
        {
            // Fallback: procurar em qualquer modulo (cimport pode ter usado
            // o nome do arquivo como modulo, nao o nome da secao).
            symEntry = m_Semantic.GetSymbolTable().lookup_any_module(name);
            if (!symEntry.has_value() || symEntry->kind != SymbolKind::Function)
            {
                // Tenta com a parte apos '::' no lookup_any_module tambem.
                auto colonPos = name.find("::");
                if (colonPos != std::string::npos)
                {
                    symEntry = m_Semantic.GetSymbolTable().lookup_any_module(name.substr(colonPos + 2));
                }
            }
        }
        if (symEntry.has_value() && symEntry->kind == SymbolKind::Function)
        {
            // Converte SymbolEntry para FunctionSignature.
            // Tenta deserializar a assinatura de entry.data primeiro.
            FunctionSignature sig;
            sig.CallingConvention = Abi::Cdecl;
            sig.Location = symEntry->location;
            sig.IsExported = symEntry->is_exported;

            if (symEntry->data.has_value())
            {
                auto deserialized = DeserializeSignature(*symEntry->data);
                if (deserialized.has_value())
                {
                    sig = *deserialized;
                }
                else
                {
                    // Fallback se a desserializacao falhar
                    sig.ReturnType = Type::MakeSigned(32);
                }
            }
            else
            {
                // Sem dados serializados: usa valores padrao
                sig.ReturnType = Type::MakeSigned(32);
            }

            // Atualiza o nome da funcao para usar o nome interno (ex: 'add'
            // em vez de 'Math::add'), para que o Exir gere a chamada correta
            // para o linker.
            name = symEntry->internal_name;
            function.Name.Text = name;

            // Armazena em m_Semantic.Functions com o nome interno como chave.
            functionIt = m_Semantic.Functions.emplace(name, sig).first;
            functionSignature = &functionIt->second;
        }
    }

    if (!functionSignature && !explicitTemplateArgs && m_World)
    {
        auto templateIt = m_World->Templates.find(name);

        if (templateIt != m_World->Templates.end())
        {
            TemplateFunctionInfo& info = templateIt->second;
            FunctionNode* generic = info.Node;

            if (generic && !generic->IsTemplate() &&
                (SignatureHasAnyWidth(*generic) || SignatureHasPatternVariadic(*generic)))
            {
                if (!InstantiateImplicitTemplate(function, info, *generic, argumentTypes))
                {
                    function.EvaluatedType = Type::MakeInvalid();
                    return function.EvaluatedType;
                }

                name = function.Name.Text;
                functionIt = m_Semantic.Functions.find(name);

                if (functionIt != m_Semantic.Functions.end())
                {
                    functionSignature = &functionIt->second;
                }
            }
        }
    }

    const bool functionKnown = functionSignature != nullptr;

    for (std::size_t childIndex = 0; childIndex < function.Children.size(); ++childIndex)
    {
        auto& child = function.Children[childIndex];
        Type type = argumentTypes[childIndex];

        if (functionKnown && child &&
            childIndex < functionSignature->ParameterTypes.size())
        {
            ResolveDecimalLiteral(*child, functionSignature->ParameterTypes[childIndex]);
            type = child->EvaluatedType;
        }

        std::optional<std::int64_t> literalValue;
        if (child)
        {
            literalValue = LiteralValueOf(*child);
        }

        if (!type.IsValid())
        {
            // Um literal agregado anonimo nao tem identidade nominal, pelo que
            // nao e aceite como argumento de struct: declare uma local do tipo
            // e passe-a. Sob [[restrict]] a exigencia nominal e explicita.
            const bool aggregateArg = child && child->GetType() == NodeType::Aggregate;
            const bool structParam = functionKnown && child &&
                childIndex < functionSignature->ParameterTypes.size() &&
                IsStructType(functionSignature->ParameterTypes[childIndex]);

            if (aggregateArg && structParam)
            {
                const Type& paramTy = functionSignature->ParameterTypes[childIndex];
                const bool strict =
                    childIndex < functionSignature->ParameterRestricted.size() &&
                    functionSignature->ParameterRestricted[childIndex];
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    child->GetLocation(),
                    "Um literal agregado anonimo nao e aceite como argumento da struct '" +
                    paramTy.DisplayName() + "' em '" + name +
                    (strict ? "' (parametro [[restrict]] exige identidade nominal)" : "") +
                    "; declare uma local desse tipo e passe-a."
                );
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    signature.Location,
                    "Invalid type in parameter of function call '"+
                    name +
                    "'."
                );
            }
            break;
        }

        if (type.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                signature.Location,
                "Never use void as parameter in function '"+
                name +
                "'."
            );
            continue;
        }

        const bool isCVariadicImport = functionSignature && functionSignature->IsVariadic;
        if ((type.IsFloat() || type.IsFixed()) && m_Semantic.Imports.contains(name) &&
            !(isCVariadicImport && type.IsFloat()))
        {
            // A ABI nativa passa float/ponto fixo em xmm; so a ABI interna do
            // Emux usa registadores inteiros (ou ponteiros para tipos largos).
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                child->GetLocation(),
                "Argumento de '" + name + "' e '" + type.DisplayName() +
                "'; a ABI nativa nao suporta float e ponto fixo como argumentos. Use um ponteiro."
            );
        }

        signature.ParameterTypes.push_back(type);
        signature.LiteralValues.push_back(literalValue);
        signature.RestrictedBuffers.push_back(
            !RestrictedBufferName(*child).empty()
        );
    }

    m_Semantic.FunctionCalls[name].emplace_back(std::move(signature));

    CheckCallBorrows(function);

    auto it = m_Semantic.Functions.find(name);
    if (it != m_Semantic.Functions.end())
    {
        function.EvaluatedType = it->second.ReturnType;
        return function.EvaluatedType;
    }

    function.EvaluatedType = Type::MakeSigned(32);
    return function.EvaluatedType;
}


// Texto do operador de atribuicao composta ('+=', '<<=', ...), para
// diagnosticos.

void SemanticAnalyzer::AnalyzeAssignment(
    AssignmentNode& node
)
{    std::string name = node.Name.Text;
    Type targetType = Type::MakeInvalid();

    // Nome de um bloco b const no caminho do endereco: escrito diretamente,
    // via &bloco, ou enterrado numa expressao como `*(b + K)` ou `b[i]`. A
    // constness de um bloco nao se transmite a um ponteiro independente, por
    // isso so o caminho do endereco e percorrido — chamadas e casts ficam de
    // fora.
    const auto constBufferName = [this](auto&& self, const Node* expr) -> std::string
    {
        if (!expr)
        {
            return {};
        }

        if (expr->GetType() == NodeType::VariableCall)
        {
            const auto& variable = static_cast<const VariableCallNode&>(*expr);

            if (!m_Semantic.ConstVariables.contains(variable.Name.Text))
            {
                return {};
            }

            const auto type = m_Semantic.Variables.find(variable.Name.Text);
            if (type == m_Semantic.Variables.end() || !type->second.IsBuffer())
            {
                return {};
            }

            return variable.Name.Text;
        }

        if (expr->GetType() == NodeType::Index)
        {
            return self(self, expr->Children.empty() ? nullptr : expr->Children[0].get());
        }

        if (expr->GetType() == NodeType::MemberAccess)
        {
            return self(self, expr->Children.empty() ? nullptr : expr->Children[0].get());
        }

        if (expr->GetType() == NodeType::Binary)
        {
            for (const auto& child : expr->Children)
            {
                if (auto found = self(self, child.get()); !found.empty())
                {
                    return found;
                }
            }
            return {};
        }

        if (expr->GetType() == NodeType::Unary)
        {
            const auto& unary = static_cast<const UnaryNode&>(*expr);

            if (unary.Operation != UnaryOperation::AddressOf &&
                unary.Operation != UnaryOperation::Deref)
            {
                return {};
            }

            return self(self, unary.Children.empty() ? nullptr : unary.Children[0].get());
        }

        if (expr->GetType() == NodeType::Cast)
        {
            // Um cast de um buffer para ponteiro/tipo numerico nao transmite
            // constness por si proprio, mas o endereco subjacente pode ser um
            // bloco [[const]]; percorre o operando para detecta-lo.
            return self(self, expr->Children.empty() ? nullptr : expr->Children[0].get());
        }

        return {};
    };

    // O alvo e sempre uma expressao lvalue. A forma do no decide o caminho:
    // VariableCall resolve o simbolo; Index/MemberAccess/Deref sao analisados
    // como expressao, o que ja valida ponteiros, indices e constness de blocos.
    if (!node.Target)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Assignment target is missing."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return;
    }

    const NodeType targetKind = node.Target->GetType();
    const bool isDereference =
        targetKind == NodeType::Unary &&
        static_cast<const UnaryNode&>(*node.Target).Operation == UnaryOperation::Deref;

    if (targetKind == NodeType::VariableCall)
    {
        name = static_cast<const VariableCallNode&>(*node.Target).Name.Text;

        auto it = m_Semantic.Variables.find(name);
        if (it == m_Semantic.Variables.end())
        {
            m_Diagnostics.Add(
                DiagnosticCode::E0201_UndefinedSymbol,
                node.Name.Location,
                "Variable '" + name + "' not defined."
            );
        }
        else
        {
            targetType = it->second;
            CheckVarWritable(name, node.Name.Location);
            if (m_Semantic.ConstVariables.contains(name))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Cannot assign to immutable variable '" + name +
                    "' declared [[const]]."
                );
            }
        }
    }
    else
    {
        const std::string constName = constBufferName(constBufferName, node.Target.get());

        if (!constName.empty())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Cannot write through '" + constName +
                "' because it is declared [[const]]."
            );
        }

        targetType = AnalyzeExpression(*node.Target);

        // Quando o alvo e um cast para ponteiro lvalue (ex:
        // static_cast<T*>(buf + K)), o valor escrito e do tipo do pointee, nao
        // do ponteiro. Um campo struct de tipo ponteiro (s.ptr = p) e um
        // lvalue do proprio ponteiro, por isso nao passa por esta regra.
        if (targetKind == NodeType::Cast && targetType.IsPointer() && !isDereference)
        {
            if (auto pointee = targetType.Pointee(); pointee && !pointee->IsVoid())
            {
                targetType = *pointee;
            }
        }

    }

    if (node.Children.empty() || !node.Children[0])
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Assignment expression is empty."
        );
        return;
    }

    Type exprType = AnalyzeExpression(*node.Children[0],
        targetType.IsFunctionPointer() ? &targetType : nullptr);

    // Um alvo ainda diferido (local x : i(auto); x = 42) infere a largura do
    // valor atribuido, no proprio ponto de uso.
    if (targetKind == NodeType::VariableCall && targetType.IsValid() &&
        PendingDeferredLocation(targetType).has_value() && exprType.IsValid())
    {
        const SourceLocation loc = *PendingDeferredLocation(targetType);
        bool unified = false;

        if (auto literal = LiteralValueOf(node.Children[0].get());
            literal.has_value())
        {
            unified = m_TypeAnalyzer.UnifyDeferredWithLiteral(
                loc, PendingDeferredType(targetType).Name, *literal);
        }

        if (!unified)
        {
            m_TypeAnalyzer.UnifyDeferredType(loc, exprType);
        }

        targetType = m_TypeAnalyzer.ResolveDeferredTypes(targetType);

        if (auto it = m_Semantic.Variables.find(name); it != m_Semantic.Variables.end())
        {
            it->second = targetType;
        }
    }

    // Literais decimais adotam o tipo do alvo em atribuicoes simples e
    // compostas, desde que o alvo seja fixed ou float.
    if (targetType.IsValid() && IsDecimalLiteralNode(*node.Children[0]))
    {
        if (!ResolveDecimalLiteral(*node.Children[0], targetType))
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Decimal literal cannot be assigned to '" +
                targetType.DisplayName() + "'; use a fixed or float variable, or static_cast."
            );
            node.EvaluatedType = targetType;
            return;
        }

        exprType = targetType;
    }

    // Em 'x op= y' o alvo tem de suportar a operacao e continuar a ser
    // atribuivel; o resultado da operacao nao muda o tipo do alvo.
    if (node.CompoundOp.has_value())
    {
        const BinaryOperation op = *node.CompoundOp;

        if (!targetType.IsValid())
        {
            node.EvaluatedType = targetType;
            return;
        }

        bool valid = false;

        if ((op == BinaryOperation::Add || op == BinaryOperation::Sub) &&
            targetType.IsPointer())
        {
            valid = exprType.IsInteger();

            if (valid && exprType.Bits > 64)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Pointer offset excede 64 bits; offsets largos nao sao suportados."
                );
            }
        }
        else if (op == BinaryOperation::Add || op == BinaryOperation::Sub ||
                 op == BinaryOperation::Mul || op == BinaryOperation::Div)
        {
            valid = targetType.IsNumeric() && exprType.IsNumeric();
        }
        else if (op == BinaryOperation::Mod)
        {
            valid = (targetType.IsInteger() && exprType.IsInteger()) ||
                (targetType.IsFixed() && exprType.IsFixed());
        }
        else
        {
            valid = targetType.IsInteger() && exprType.IsInteger();
        }

        if (!valid)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Compound assignment '" +
                std::string(CompoundOperatorText(op)) +
                "' cannot be applied to '" + targetType.DisplayName() +
                "' and '" + exprType.DisplayName() + "'."
            );
        }

        node.EvaluatedType = targetType;
        return;
    }

    // Blocos b sao donos: atribuir copia o conteudo, nao aponta o alvo para
    // outra memoria. Aceita um literal de string ou outro bloco que caiba.
    if (!isDereference && targetType.IsValid() && targetType.IsBuffer())
    {
        Node& valueNode = *node.Children[0];
        const std::uint32_t capacity = targetType.GetByteSize();
        bool compatible = false;
        bool diagnosed = false;

        if (valueNode.GetType() == NodeType::Literal)
        {
            auto& literal = static_cast<LiteralNode&>(valueNode);

            if (literal.Value.Type == TokenType::String)
            {
                const std::size_t required = literal.Value.Text.size();

                if (required > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        valueNode.GetLocation(),
                        "String literal of " + std::to_string(required) +
                        " bytes does not fit in buffer '" + name + "' of " +
                        std::to_string(capacity) + " bytes."
                    );
                    diagnosed = true;
                }
                else
                {
                    compatible = true;
                }
            }
        }
        else if (valueNode.GetType() == NodeType::VariableCall)
        {
            auto& var = static_cast<VariableCallNode&>(valueNode);
            const auto source = m_Semantic.Variables.find(var.Name.Text);

            if (source != m_Semantic.Variables.end() && source->second.IsBuffer())
            {
                const std::uint32_t size = source->second.GetByteSize();

                if (IsStructType(targetType))
                {
                    // Alvo struct: a origem tem de ser uma struct compativel
                    // (identidade nominal, ou estrutural com [[restrict(off)]]).
                    if (!StructsCompatible(targetType, source->second))
                    {
                        m_Diagnostics.Add(
                            DiagnosticLevel::Error,
                            valueNode.GetLocation(),
                            "Cannot assign '" + source->second.DisplayName() +
                            "' to struct '" + name + "' of type '" + targetType.DisplayName() +
                            "'; distinct struct types need [[restrict(off)]] for structural equivalence."
                        );
                        diagnosed = true;
                    }
                    else
                    {
                        compatible = true;
                    }
                }
                else if (size > capacity)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        valueNode.GetLocation(),
                        "Buffer '" + var.Name.Text + "' of " + std::to_string(size) +
                        " bytes does not fit in buffer '" + name + "' of " +
                        std::to_string(capacity) + " bytes."
                    );
                    diagnosed = true;
                }
                else
                {
                    compatible = true;
                }
            }
        }
        else if (valueNode.GetType() == NodeType::Aggregate)
        {
            if (IsStructType(targetType))
            {
                compatible = AnalyzeAggregate(
                    static_cast<AggregateNode&>(valueNode), targetType
                );
                diagnosed = !compatible;
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    valueNode.GetLocation(),
                    "Aggregate initializer requires a struct target; '" + name +
                    "' is a buffer of " + std::to_string(capacity) + " bytes."
                );
                diagnosed = true;
            }
        }
        else if (IsStructType(targetType) &&
                 (targetType == exprType || targetType.CanAssignFrom(exprType)))
        {
            compatible = true;
        }
        else if (!IsStructType(targetType) && exprType.IsBuffer())
        {
            // Alvo buffer: uma expressao cujo tipo e uma regiao (struct ou
            // bloco, ex.: um membro struct `o.inner`) copia os seus bytes, com
            // o mesmo gate de tamanho da conversao struct->buffer.
            if (exprType.GetByteSize() > capacity)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    valueNode.GetLocation(),
                    "Region of " + std::to_string(exprType.GetByteSize()) +
                    " bytes does not fit in buffer '" + name + "' of " +
                    std::to_string(capacity) + " bytes."
                );
                diagnosed = true;
            }
            else
            {
                compatible = true;
            }
        }

        if (!compatible && !diagnosed)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Cannot assign '" + exprType.DisplayName() +
                "' to buffer '" + name + "'; expected a string literal or another buffer."
            );
        }

        node.EvaluatedType = targetType;
        return;
    }

    if (targetType.IsValid() && exprType.IsVoid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.Name.Location,
            "Cannot assign a void expression to '" + (isDereference ? "*" + name : name) + "'."
        );
    }
    else if (targetType.IsValid() && exprType.IsValid())
    {
        // Buffer [[restrict]] so converte para ponteiro com cast explicito.
        if (targetType.IsPointer() && exprType.IsBuffer())
        {
            const std::string restricted =
                RestrictedBufferName(*node.Children[0]);

            if (!restricted.empty())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Buffer '" + restricted + "' is declared [[restrict]]; "
                    "conversion to '" + targetType.DisplayName() +
                    "' requires an explicit static_cast."
                );
                node.EvaluatedType = targetType;
                return;
            }
        }

        bool compatible = targetType.CanAssignFrom(exprType);

        // Replacement (ideia 2): ponteiro Base* aceita Derived*
        if (!compatible && targetType.IsPointer() && exprType.IsPointer() &&
            targetType.Pointee() && exprType.Pointee() &&
            IsStructType(*targetType.Pointee()) && IsStructType(*exprType.Pointee()) &&
            StructsCompatible(*targetType.Pointee(), *exprType.Pointee()))
        {
            compatible = true;
        }

        // Ponteiro nulo: apenas o inteiro constante 0 converte sem cast.
        if (!compatible && targetType.IsPointer() && exprType.IsInteger() &&
            IsNullPointerConstant(*node.Children[0]))
        {
            compatible = true;
        }

        // Uma constante que cabe no alvo nao reinterpreta nada: 5000000000
        // (inferido u64) entra num i64 sem cast. O mesmo vale para o caminho
        // 'compatible', onde a mudanca de sinal de mesma largura e aceite.
        const auto constant = EvaluateConstExpr(*node.Children[0]);
        const bool constantFits =
            constant.has_value() && FitsLiteral(targetType, *constant);

        if (!compatible)
        {
            // Converter um bloco b para T* exige bytesof(T) <= tamanho do
            // bloco; falhar aqui e erro, nao apenas um aviso.
            if (targetType.IsPointer() && exprType.IsBuffer())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.Name.Location,
                    "Buffer of " + std::to_string(exprType.GetByteSize()) +
                    " bytes is too small to convert to '" +
                    targetType.DisplayName() + "'."
                );
                node.EvaluatedType = targetType;
                return;
            }

            // Expressoes constantes podem estreitar se o valor couber no alvo
            // (ex: 1 em bool/u1), sem abrir conversoes implicitas para
            // variaveis.
            if (!constantFits)
            {
                const DiagnosticLevel level =
                    IsReinterpretationConversion(targetType, exprType)
                        ? DiagnosticLevel::Error
                        : DiagnosticLevel::Warning;

                m_Diagnostics.Add(
                    level,
                    node.Name.Location,
                    "Implicit conversion from '" + exprType.DisplayName() + "' to '" + targetType.DisplayName() + "' in assignment to '" + (isDereference ? "*" + name : name) + "'."
                );
            }
        }
        else if (IsSignednessMismatch(targetType, exprType) && !constantFits)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.Name.Location,
                "Implicit conversion from '" + exprType.DisplayName() + "' to '" +
                targetType.DisplayName() + "' reinterprets the value; use an explicit cast."
            );
        }
    }

    node.EvaluatedType = targetType;
}

Type SemanticAnalyzer::AnalyzeUnary(
    UnaryNode& node,
    const Type* expected
)
{
    if (node.Children.empty() || !node.Children[0])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // AddressOf de funcao: intercepta '&nome' antes de analisar o operando
    // como variavel, porque AnalyzeVariableCall falharia com
    // "Variable 'Main::println' not defined." para funcoes.
    if (node.Operation == UnaryOperation::AddressOf &&
        node.Children[0]->GetType() == NodeType::VariableCall)
    {
        auto& varCall = static_cast<VariableCallNode&>(*node.Children[0]);
        const std::string name = varCall.Name.Text;

        // 1. Procura como funcao registada (nome exato ou sufixo apos '::').
        auto funcKey = FindFunctionByName(name);
        if (funcKey.has_value())
        {
            const auto& sig = m_Semantic.Functions.at(*funcKey);
            if (sig.ReturnType.IsValid())
            {
                // Reescreve o nome do operando para o simbolo mangled, para
                // que o lowering/use posterior encontre a assinatura.
                varCall.Name.Text = *funcKey;
                varCall.EvaluatedType = Type::MakeFunctionPointer(
                    sig.ReturnType, sig.ParameterTypes, m_PointerBits);
                node.EvaluatedType = varCall.EvaluatedType;
                return node.EvaluatedType;
            }
        }

        // 2. Procura como template implicito (ex: println com b(auto)).
        //    Usa o tipo esperado '^(params) ret' para inferir larguras.
        if (expected && expected->IsFunctionPointer() && m_World)
        {
            auto templateIt = m_World->Templates.find(name);
            if (templateIt != m_World->Templates.end())
            {
                TemplateFunctionInfo& info = templateIt->second;
                FunctionNode* generic = info.Node;

                if (generic && !generic->IsTemplate() &&
                    SignatureHasAnyWidth(*generic))
                {
                    // Usa os tipos de parametro do tipo esperado como
                    // argumentTypes para inferir as larguras.
                    std::vector<Type> argumentTypes = expected->ParamTypes;

                    if (InstantiateImplicitTemplateFromExpected(
                            node, info, *generic, expected))
                    {
                        // varCall.Name.Text ja foi reescrito para mangled pelo helper.
                        auto it = m_Semantic.Functions.find(varCall.Name.Text);
                        if (it != m_Semantic.Functions.end())
                        {
                            const auto& sig = it->second;
                            varCall.EvaluatedType = Type::MakeFunctionPointer(
                                sig.ReturnType, sig.ParameterTypes, m_PointerBits);
                            node.EvaluatedType = varCall.EvaluatedType;
                            return node.EvaluatedType;
                        }
                    }
                }
            }
        }

        // 3. Nao e funcao nem template: cai no caminho normal de variavel/
        //    buffer (endereco de bloco, slot local, global).
    }

    Type operandType = AnalyzeExpression(*node.Children[0]);

    if (!operandType.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    switch (node.Operation)
    {
        case UnaryOperation::Neg:
            if (!operandType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Unary operator '-' requires numeric operand, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            // O literal mínimo de '11' e u8; negar na mesma largura daria 245.
            // Constantes ganham o tipo mínimo do valor negado; operandos sem
            // valor conhecido promovem como em C, para um tipo com sinal.
            node.EvaluatedType = operandType;
            if (operandType.IsInteger())
            {
                if (const auto value = EvaluateConstExpr(*node.Children[0]))
                {
                    node.EvaluatedType = MinimalTypeForValue(-*value);
                }
                else if (operandType.IsUnsigned())
                {
                    const std::uint32_t bits = operandType.Bits;
                    node.EvaluatedType = bits < 64
                        ? Type::MakeSigned(bits * 2)
                        : operandType;
                }
            }

            RefineConstantType(node);
            return node.EvaluatedType;

        case UnaryOperation::Not:
            if (!operandType.IsInteger())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Unary operator '~' requires integer operand, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
            node.EvaluatedType = operandType;
            RefineConstantType(node);
            return node.EvaluatedType;

        case UnaryOperation::LogicalNot:
            if (!operandType.IsInteger())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Unary operator '!' requires integer operand, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
            node.EvaluatedType = Type::MakeUnsigned(8);
            RefineConstantType(node);
            return node.EvaluatedType;

        case UnaryOperation::AddressOf:
        {
            Node& operand = *node.Children[0];

            const bool isAddressable =
                operand.GetType() == NodeType::VariableCall ||
                operand.GetType() == NodeType::MemberAccess ||
                operand.GetType() == NodeType::Index;
            if (!isAddressable)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "The '&' operator requires a variable."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = Type::MakePointer(operandType, m_PointerBits);

            // O endereco de um bloco b e um ponteiro de buffer (bN*), nao
            // um u8*. O bloco em si NAO decai aqui: apenas `&` produz o
            // ponteiro. Os limites passam a viver so na view (`b + n`), nao
            // no ponteiro cru devolvido por `&`.
            return node.EvaluatedType;
        }

        case UnaryOperation::Deref:
        {
            // Buffers sao donos da memoria e nao ponteiros: nao ha decay nem
            // desreferenciacao implicita. Le-se/escreve-se com b[i]; para
            // tratar a regiao como memoria crua usa-se um ponteiro explicito
            // obtido com &b ou static_cast.
            if (operandType.IsBuffer())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Cannot dereference buffer '" + operandType.DisplayName() +
                    "'; buffers own memory and are not pointers. Use buffer[0] or an explicit pointer."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            if (!operandType.IsPointer())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "The '*' operator requires a pointer, but got '" + operandType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            auto pointee = operandType.Pointee();

            if (!pointee || pointee->IsVoid())
            {
                node.EvaluatedType = Type::MakeUnsigned(8);
                return node.EvaluatedType;
            }

            node.EvaluatedType = *pointee;
            return node.EvaluatedType;
        }
    }

    node.EvaluatedType = operandType;
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeIndex(
    IndexNode& node
)
{
    if (node.Children.size() < 2 || !node.Children[0] || !node.Children[1])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    Type baseType = AnalyzeExpression(*node.Children[0]);
    Type indexType = AnalyzeExpression(*node.Children[1]);

    if (!indexType.IsInteger())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Index must be an integer, but got '" + indexType.DisplayName() + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // Indexacao por bit explicita: b[indice...tipo] le ou escreve a largura
    // do tipo a partir do bit 'indice * largura'. O tipo define os bits do
    // acesso; com sinal muda so a interpretacao (complemento para dois).
    if (node.BitType.has_value())
    {
        auto bitTypeOpt = m_TypeAnalyzer.ResolveType(
            node.BitType->Text,
            m_CurrentScopePrefix,
            node.BitType->Location,
            [this](std::string_view exprText) -> std::optional<Type>
            {
                NodePtr expr = Parser::ParseStandaloneExpression(
                    exprText, m_Diagnostics, m_CurrentScopePrefix);
                if (!expr) return std::nullopt;
                const Type type = AnalyzeExpression(*expr);
                if (!type.IsValid()) return std::nullopt;
                return type;
            });

        if (!bitTypeOpt.has_value() || !bitTypeOpt->IsValid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.BitType->Location,
                "Unknown or invalid type '" + node.BitType->Text +
                "' in bit index."
            );
            node.EvaluatedType = Type::MakeInvalid();
            return node.EvaluatedType;
        }

        const Type bitType = *bitTypeOpt;
        if (!bitType.IsInteger())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.BitType->Location,
                "Bit index type must be an integer, but got '" +
                bitType.DisplayName() + "'."
            );
            node.EvaluatedType = Type::MakeInvalid();
            return node.EvaluatedType;
        }

        if (!baseType.IsBuffer())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Bit indexing requires a buffer base, but got '" +
                baseType.DisplayName() + "'."
            );
            node.EvaluatedType = Type::MakeInvalid();
            return node.EvaluatedType;
        }

        const std::uint64_t width = bitType.Representation().Bits;
        const std::uint64_t capacityBits = baseType.Representation().Bits;

        if (width == 0 || width > capacityBits)
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Bit width " + std::to_string(width) +
                " does not fit in a buffer of " +
                std::to_string(capacityBits) + " bits."
            );
            node.EvaluatedType = bitType;
            return node.EvaluatedType;
        }

        // Verificacao estatica para indices conhecidos em comptime: o acesso
        // tem de caber inteiro no buffer. Indices variaveis nao pagam nenhuma
        // verificacao em runtime (Zero Runtime Bloat).
        if (const auto index = EvaluateConstExpr(*node.Children[1]))
        {
            bool outOfBounds = index->IsNegative() || index->BitLength() > 63;

            if (!outOfBounds)
            {
                const std::uint64_t value = index->ToUInt64();
                const std::uint64_t maxIndex = capacityBits / width - 1;
                outOfBounds = value > maxIndex;
            }

            if (outOfBounds)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Bit access at index " + index->ToString() +
                    " with width " + std::to_string(width) +
                    " is out of bounds for a buffer of " +
                    std::to_string(capacityBits) + " bits."
                );
            }
        }

        node.EvaluatedType = bitType;
        return node.EvaluatedType;
    }

    // Num bloco b o indice e um offset de byte (resultado u8), a menos que
    // seja um array tipado T[N]: ai o indice conta elementos e o resultado e
    // o tipo do elemento.
    if (baseType.IsBuffer())
    {
        const std::uint64_t capacity = baseType.GetByteSize();

        if (const auto index = EvaluateConstExpr(*node.Children[1]))
        {
            if (index->IsNegative() ||
                index->BitLength() > 63 ||
                index->ToUInt64() >= capacity)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Index " + index->ToString() +
                    " is out of bounds for a buffer of " +
                    std::to_string(capacity) + " bytes."
                );
            }
        }

        node.EvaluatedType = Type::MakeUnsigned(8);
        return node.EvaluatedType;
    }

    if (baseType.IsArray())
    {
        const std::uint64_t count = baseType.ElementCount;

        if (const auto index = EvaluateConstExpr(*node.Children[1]))
        {
            if (index->IsNegative() ||
                index->BitLength() > 63 ||
                index->ToUInt64() >= count)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Index " + index->ToString() +
                    " is out of bounds for an array of " +
                    std::to_string(count) + " elements."
                );
            }
        }

        node.EvaluatedType = *baseType.SubType;
        return node.EvaluatedType;
        
    }

    // Num ponteiro T* o indice escala por bytesof(T) e o resultado e T.
    if (baseType.IsPointer())
    {
        const auto pointee = baseType.Pointee();
        node.EvaluatedType = (pointee && !pointee->IsVoid())
            ? *pointee
            : Type::MakeUnsigned(8);
        return node.EvaluatedType;
    }

    m_Diagnostics.Add(
        DiagnosticLevel::Error,
        node.GetLocation(),
        "Cannot index '" + baseType.DisplayName() + "'; expected a buffer or a pointer."
    );
    node.EvaluatedType = Type::MakeInvalid();
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeIf(
    IfNode& node
)
{
    if (node.ComptimeTaken.has_value())
    {
        Node* branch = *node.ComptimeTaken ? node.Then.get() : node.Else.get();
        if (branch)
        {
            AnalyzeStatements(static_cast<BlockNode&>(*branch).Statements);
        }
        return Type::MakeVoid();
    }

    if (const auto comptimeTaken = ComptimeResolver::EvaluateConditionNode(
            node.Condition.get(), MakeComptimeContext(m_CurrentScopePrefix)))
    {
        node.ComptimeTaken = *comptimeTaken;
        Node* branch = *comptimeTaken ? node.Then.get() : node.Else.get();
        if (branch)
        {
            AnalyzeStatements(static_cast<BlockNode&>(*branch).Statements);
        }
        return Type::MakeVoid();
    }

    AnalyzeCondition(node.Condition.get(), node.GetLocation());
    if (node.Then)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Then).Statements);
    }
    if (node.Else)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Else).Statements);
    }
    return Type::MakeVoid();
}

Type SemanticAnalyzer::AnalyzeWhile(
    WhileNode& node
)
{
    AnalyzeCondition(node.Condition.get(), node.GetLocation());
    ++m_LoopDepth;
    if (node.Body)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Body).Statements);
    }
    --m_LoopDepth;
    return Type::MakeVoid();
}

Type SemanticAnalyzer::AnalyzeFor(
    ForNode& node
)
{
    if (node.Init)
    {
        AnalyzeExpression(*node.Init);
    }
    // A seccao do teste e opcional num 'for': vazia significa loop infinito,
    // que e precisamente o que o lowering emite (so sai por 'break'/'return').
    if (node.Condition)
    {
        AnalyzeCondition(node.Condition.get(), node.GetLocation());
    }
    if (node.Step)
    {
        AnalyzeExpression(*node.Step);
    }
    // O 'step' e analisado com a profundidade exterior: um 'break' la nao
    // teria alvo, porque o corpo e que e o loop.
    ++m_LoopDepth;
    if (node.Body)
    {
        AnalyzeStatements(static_cast<BlockNode&>(*node.Body).Statements);
    }
    --m_LoopDepth;
    return Type::MakeVoid();
}

// Um condicional e qualquer expressao inteira (inclui o u8 de uma comparacao,
// o bool u1 e um ponteiro); qualquer valor nao-zero e verdadeiro.
void SemanticAnalyzer::AnalyzeCondition(Node* condition, const SourceLocation& location)
{
    if (!condition)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Control-flow condition is missing."
        );
        return;
    }

    const Type type = AnalyzeExpression(*condition);

    if (!type.IsValid() || (!type.IsInteger() && !type.IsPointer()))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            location,
            "Condition must be an integer, pointer or comparison, but got '" +
            type.DisplayName() + "'."
        );
    }
}

void SemanticAnalyzer::AnalyzeStatements(std::vector<NodePtr>& statements)
{
    for (auto& child : statements)
    {
        if (child)
        {
            AnalyzeExpression(*child);
        }
    }
}



Type SemanticAnalyzer::AnalyzeBinary(
    BinaryNode& node
)
{
    if (node.Children.size() < 2 || !node.Children[0] || !node.Children[1])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    Type leftType = AnalyzeExpression(*node.Children[0]);
    Type rightType = AnalyzeExpression(*node.Children[1]);

    // Inferencia lazy: se um dos operandos e um Deferred (i(auto)/u(auto)/etc.)
    // e o outro tem tipo concreto, unifica a largura no ponto de uso.
    if (leftType.IsValid() && rightType.IsValid())
    {
        if (leftType.IsDeferred() || (leftType.IsNominal() && leftType.SubType &&
                leftType.SubType->IsDeferred()))
        {
            if (!rightType.IsDeferred() && !(rightType.IsNominal() && rightType.SubType &&
                    rightType.SubType->IsDeferred()))
            {
                leftType = m_TypeAnalyzer.ResolveDeferredWithHint(leftType, rightType, node.Children[0].get());
            }
        }
        else if (rightType.IsDeferred() || (rightType.IsNominal() && rightType.SubType &&
                 rightType.SubType->IsDeferred()))
        {
            if (!leftType.IsDeferred() && !(leftType.IsNominal() && leftType.SubType &&
                    leftType.SubType->IsDeferred()))
            {
                rightType = m_TypeAnalyzer.ResolveDeferredWithHint(rightType, leftType, node.Children[1].get());
            }
        }
    }

    if (!leftType.IsValid() || !rightType.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // Literais decimais adotam o tipo fixed/float do outro operando.
    if (leftType.IsFixed() || leftType.IsFloat())
    {
        ResolveDecimalLiteral(*node.Children[1], leftType);
        rightType = node.Children[1]->EvaluatedType;
    }

    if (rightType.IsFixed() || rightType.IsFloat())
    {
        ResolveDecimalLiteral(*node.Children[0], rightType);
        leftType = node.Children[0]->EvaluatedType;
    }

    switch (node.Operation)
    {
        case BinaryOperation::Add:
        case BinaryOperation::Sub:
            // Slice / Truncamento de buffer:
            //   `b + K` avanca K BYTES e reduz o tamanho restante (cabeca).
            //   `b - K` mantem o endereco e reduz K BYTES do tamanho (cauda).
            // Ambos preservam a categoria Buffer com o tamanho restante em
            // tempo de compilacao. K tem de ser uma constante nao negativa.
            if ((node.Operation == BinaryOperation::Add || node.Operation == BinaryOperation::Sub) && leftType.IsBuffer())
            {
                if (!rightType.IsInteger())
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Buffer slice offset must be an integer, but got '" +
                        rightType.DisplayName() + "'."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }

                const auto offset = EvaluateConstExpr(*node.Children[1]);
                if (!offset || offset->IsNegative() || offset->BitLength() > 63)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Buffer slice offset must be a non-negative compile-time constant."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }

                const std::uint64_t bytes = offset->ToUInt64();
                const std::uint64_t remainingBits = leftType.Bits;
                if (bytes * 8 > remainingBits)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Buffer slice is out of bounds: wanted " +
                        std::to_string(bytes) + " bytes, but only " +
                        std::to_string(remainingBits / 8) + " bytes remain."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }

                node.EvaluatedType = Type::MakeBuffer(
                    static_cast<std::uint32_t>(remainingBits - bytes * 8)
                );
                return node.EvaluatedType;
            }

            // Distancia entre ponteiros: p - q devolve um inteiro com sinal
            // na largura do ponteiro (em elementos, nao em bytes).
            if (node.Operation == BinaryOperation::Sub &&
                leftType.IsPointer() && rightType.IsPointer())
            {
                node.EvaluatedType = Type::MakeSigned(
                    leftType.Bits > 0 ? leftType.Bits : rightType.Bits
                );
                return node.EvaluatedType;
            }

            // Aritmética de ponteiro em bytes: p + n / p - n.
            if (leftType.IsPointer() && rightType.IsInteger())
            {
                if (rightType.Bits > 64)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Pointer offset excede 64 bits; offsets largos nao sao suportados."
                    );
                }
                node.EvaluatedType = leftType;
                return node.EvaluatedType;
            }

            if (leftType.IsInteger() && rightType.IsPointer() &&
                node.Operation == BinaryOperation::Add)
            {
                if (leftType.Bits > 64)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Pointer offset excede 64 bits; offsets largos nao sao suportados."
                    );
                }
                node.EvaluatedType = rightType;
                return node.EvaluatedType;
            }

            if (!leftType.IsNumeric() || !rightType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Arithmetic operator requires numeric operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = leftType.GetCommonType(rightType);

            if (!node.EvaluatedType.IsValid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Invalid arithmetic between '" + leftType.DisplayName() + "' and '" +
                    rightType.DisplayName() +
                    "'; fixed-point operands must share the same scale (rescale with static_cast)."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            RefineConstantType(node);
            return node.EvaluatedType;

        case BinaryOperation::Mul:
        case BinaryOperation::Div:
            if (!leftType.IsNumeric() || !rightType.IsNumeric())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Arithmetic operator requires numeric operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = leftType.GetCommonType(rightType);

            if (!node.EvaluatedType.IsValid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Invalid arithmetic between '" + leftType.DisplayName() + "' and '" +
                    rightType.DisplayName() +
                    "'; fixed-point operands must share the same scale (rescale with static_cast)."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            // Divisao inteira ou em ponto fixo por zero e sempre um erro; em
            // float a IEEE 754 define o resultado (+-Inf/NaN).
            if (node.Operation == BinaryOperation::Div &&
                !node.EvaluatedType.IsFloat())
            {
                const auto divisor = EvaluateConstExpr(*node.Children[1]);

                if (divisor.has_value() && divisor->IsZero())
                {
                    m_Diagnostics.Add(
                        DiagnosticCode::E0224_DivisionByZero,
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Division by zero in a constant expression."
                    );
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }
            }

            RefineConstantType(node);
            return node.EvaluatedType;

        case BinaryOperation::Mod:
            if ((!leftType.IsInteger() || !rightType.IsInteger()) &&
                !(leftType.IsFixed() && rightType.IsFixed()))
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Modulo operator requires integer or fixed-point operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = leftType.GetCommonType(rightType);

            if (!node.EvaluatedType.IsValid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Invalid modulo between '" + leftType.DisplayName() + "' and '" +
                    rightType.DisplayName() +
                    "'; fixed-point operands must share the same scale (rescale with static_cast)."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            if (const auto divisor = EvaluateConstExpr(*node.Children[1]);
                divisor.has_value() && divisor->IsZero())
            {
                m_Diagnostics.Add(
                    DiagnosticCode::E0224_DivisionByZero,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Modulo by zero in a constant expression."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            RefineConstantType(node);
            return node.EvaluatedType;

        case BinaryOperation::And:
        case BinaryOperation::Or:
        case BinaryOperation::Xor:
        case BinaryOperation::Lshift:
        case BinaryOperation::Rshift:
            if (!leftType.IsInteger() || !rightType.IsInteger())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Bitwise operator requires integer operands, but got '" + leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
            node.EvaluatedType = leftType.GetCommonType(rightType);
            RefineConstantType(node);
            return node.EvaluatedType;

        case BinaryOperation::LogicalAnd:
        case BinaryOperation::LogicalOr:
        {
            // Cada lado e um condicional isolado (qualquer valor nao-zero e
            // verdadeiro), por isso os dois tipos nao precisam de coincidir:
            // os ramos nunca se combinam aritmeticamente.
            const auto checkOperand = [&](const Type& type, const char* side)
            {
                if (type.IsValid() && (type.IsInteger() || type.IsPointer()))
                {
                    return true;
                }

                m_Diagnostics.Add(
                    DiagnosticCode::E0205_InvalidBinaryOperandTypes,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    std::string("The ") + side + " operand of a logical operator must be an integer or a pointer, but got '" +
                    type.DisplayName() + "'."
                );
                return false;
            };

            if (!checkOperand(leftType, "left") || !checkOperand(rightType, "right"))
            {
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            node.EvaluatedType = Type::MakeUnsigned(8);
            return node.EvaluatedType;
        }

        case BinaryOperation::Eq:
        case BinaryOperation::Ne:
        case BinaryOperation::Lt:
        case BinaryOperation::Gt:
        case BinaryOperation::Le:
        case BinaryOperation::Ge:
        {
            // Fase A: comparações entre inteiros, entre ponteiros, entre
            // blocos, ponteiro vs inteiro nulo (null pointer check) e
            // inteiros wide *unsigned* (o runtime compara bytes, logo so
            // unsigned e seguro; wide signed exigiria __emux_wcmp com sinal,
            // que ainda nao existe).
            const bool integerPair = leftType.IsInteger() && rightType.IsInteger();
            const bool pointerPair = leftType.IsPointer() && rightType.IsPointer();

            // Bloco com bloco: as capacidades decidem em tempo de compilacao,
            // os bytes comuns em runtime, e só num empate de bytes vale o
            // sinal da diferenca de capacidades. Ver Ideias.txt.
            const bool bufferPair = leftType.IsBuffer() && rightType.IsBuffer();

            // Float com float, ou ponto fixo com ponto fixo (mesma escala).
            const bool floatPair = leftType.IsFloat() && rightType.IsFloat();
            const bool fixedPair =
                leftType.IsFixed() && rightType.IsFixed() &&
                leftType.Scale == rightType.Scale;

            // Null pointer: ponteiro vs inteiro constante 0 (ou vice-versa).
            // O literal 0 e tipado como f64 por omissao, por isso aceitamos
            // qualquer tipo numerico e verificamos o valor zero.
            const bool nullPtrPair =
                (leftType.IsPointer() && rightType.IsNumeric() &&
                 IsNullPointerConstant(*node.Children[1])) ||
                (rightType.IsPointer() && leftType.IsNumeric() &&
                 IsNullPointerConstant(*node.Children[0]));

            if (!integerPair && !pointerPair && !bufferPair &&
                !floatPair && !fixedPair && !nullPtrPair)
            {
                m_Diagnostics.Add(
                    DiagnosticCode::E0205_InvalidBinaryOperandTypes,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Comparison requires two integers, two pointers or two blocks, but got '" +
                    leftType.DisplayName() + "' and '" + rightType.DisplayName() + "'."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            if (fixedPair && leftType.Scale != rightType.Scale)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Comparison of fixed-point values requires the same scale on both sides."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }

            // Wide integers (signed ou unsigned) sao comparados com
            // __emux_wcmp, que agora respeita o parâmetro de sinal.
            // Float e fixed sao comparados com __emux_f_cmp.

            node.EvaluatedType = Type::MakeUnsigned(8);
            return node.EvaluatedType;
        }
    }

    node.EvaluatedType = leftType.GetCommonType(rightType);
    RefineConstantType(node);
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeTernary(
    TernaryNode& node
)
{
    if (node.Children.size() < 3 || !node.Children[0] || !node.Children[1] ||
        !node.Children[2])
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Malformed ternary operator; expected 'condition ? trueValue : falseValue'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // A condicao obedece as mesmas regras de um 'if': inteiro ou ponteiro.
    AnalyzeCondition(node.Children[0].get(), node.GetLocation());

    Type trueType = AnalyzeExpression(*node.Children[1]);
    Type falseType = AnalyzeExpression(*node.Children[2]);

    if (!trueType.IsValid() || !falseType.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // Um literal decimal sem contexto adota o tipo fixed/float do outro ramo,
    // tal como num operador binario.
    if (trueType.IsFixed() || trueType.IsFloat())
    {
        ResolveDecimalLiteral(*node.Children[2], trueType);
        falseType = node.Children[2]->EvaluatedType;
    }

    if (falseType.IsFixed() || falseType.IsFloat())
    {
        ResolveDecimalLiteral(*node.Children[1], falseType);
        trueType = node.Children[1]->EvaluatedType;
    }

    if (trueType.IsVoid() || falseType.IsVoid())
    {
        if (!trueType.IsVoid() || !falseType.IsVoid())
        {
            m_Diagnostics.Add(
                DiagnosticLevel::Error,
                node.GetLocation(),
                "Ternary branches must both produce a value or both be void; got '" +
                trueType.DisplayName() + "' and '" + falseType.DisplayName() + "'."
            );
            node.EvaluatedType = Type::MakeInvalid();
            return node.EvaluatedType;
        }

        node.EvaluatedType = Type::MakeVoid();
        return node.EvaluatedType;
    }

    Type result;

    if (trueType.IsPointer() || falseType.IsPointer())
    {
        // Um literal nulo do outro lado herda o tipo do ponteiro.
        if (trueType.IsPointer() && falseType.IsInteger() &&
            IsNullPointerConstant(*node.Children[2]))
        {
            result = trueType;
        }
        else if (falseType.IsPointer() && trueType.IsInteger() &&
                 IsNullPointerConstant(*node.Children[1]))
        {
            result = falseType;
        }
        else if (trueType.IsPointer() && falseType.IsPointer() &&
                 trueType.GetByteSize() == falseType.GetByteSize())
        {
            result = trueType;
        }
        else
        {
            result = Type::MakeInvalid();
        }
    }
    else if (trueType.IsBuffer() || falseType.IsBuffer() ||
             trueType.IsArray() || falseType.IsArray())
    {
        // Blocos e arrays so combinam quando sao exatamente o mesmo tipo.
        result = (trueType == falseType) ? trueType : Type::MakeInvalid();
    }
    else
    {
        result = trueType.GetCommonType(falseType);
    }

    if (!result.IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Ternary branches have incompatible types '" +
            trueType.DisplayName() + "' and '" + falseType.DisplayName() + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    node.EvaluatedType = result;
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeCast(
    CastNode& node
)
{
    if (node.Children.empty() || !node.Children[0])
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    auto target = m_TypeAnalyzer.ResolveType(node.Type.Text, m_CurrentScopePrefix,
        {},
        [this](std::string_view exprText) -> std::optional<Type>
        {
            NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, m_CurrentScopePrefix);
            if (!expr) return std::nullopt;
            const Type t = AnalyzeExpression(*expr);
            if (!t.IsValid()) return std::nullopt;
            return t;
        });

    if (!target.has_value() || !target->IsValid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Unknown or invalid type '" + node.Type.Text + "' in cast."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    const Type source = AnalyzeExpression(*node.Children[0]);

    if (!source.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // Literais decimais adotam o tipo para o qual sao explicitamente
    // convertidos.
    if (IsDecimalLiteralNode(*node.Children[0]))
    {
        ResolveDecimalLiteral(*node.Children[0], *target);
    }

    const bool sameBits = target->Bits == source.Bits;
    bool valid = false;

    if (node.Kind == CastKind::Static)
    {
        if (target->IsVoid())
        {
            valid = true;
        }
        else if (target->IsNumeric() && source.IsNumeric())
        {
            valid = true;
        }
        else if (target->IsPointer() && source.IsPointer() && sameBits)
        {
            auto sourcePointee = source.Pointee();
            // static_cast<T*>(&buffer): o ponteiro aponta para um bloco bN;
            // verifica se o buffer e grande o suficiente para T.
            if (sourcePointee && sourcePointee->IsBuffer())
            {
                const std::shared_ptr<Type> targetPointee = target->Pointee();
                const std::uint32_t required =
                    (targetPointee && !targetPointee->IsVoid())
                        ? targetPointee->GetByteSize()
                        : 1;
                const std::uint32_t bufferBytes =
                    sourcePointee->GetByteSize();
                if (bufferBytes >= required)
                {
                    valid = true;
                }
                else
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        node.GetLocation(),
                        "Buffer of " + std::to_string(bufferBytes) +
                        " bytes is too small to convert to '" +
                        target->DisplayName() + "'.");
                    node.EvaluatedType = Type::MakeInvalid();
                    return node.EvaluatedType;
                }
            }
            else
            {
                auto targetPointee = target->Pointee();
                valid =
                    (targetPointee && targetPointee->IsVoid()) ||
                    (sourcePointee && sourcePointee->IsVoid()) ||
                    (*target == source);
            }
        }
        else if (target->IsPointer() && source.IsBuffer())
        {
            // O cast explicito de um bloco b para T* continua a exigir
            // bytesof(T) <= tamanho do bloco.
            const std::shared_ptr<Type> pointee = target->Pointee();
            const std::uint32_t required =
                (pointee && !pointee->IsVoid()) ? pointee->GetByteSize() : 1;
            valid = source.GetByteSize() >= required;
        }
        else if (target->IsNumeric() && source.IsBuffer())
        {
            // Leitura de bytes: static_cast<T>(bloco ou view `b + K`) carrega o
            // container fisico de T a partir do endereco. O limite vem do
            // tamanho RESTANTE da view, e a largura exigida e a com que o
            // backend carrega (Representacao().GetByteSize()), nao a dos Bits
            // logicos — um q32.16 ocupa 4 bytes, um i129 ocupa 17.
            const std::uint32_t required = target->Representation().GetByteSize();

            if (source.GetByteSize() >= required)
            {
                valid = true;
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Cast to '" + target->DisplayName() + "' reads " +
                    std::to_string(required) + " bytes, but the buffer has only " +
                    std::to_string(source.GetByteSize()) + " bytes remaining."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
        }
        else if (target->IsBuffer() && !source.IsVoid())
        {
            // Conversao explicita universal T -> bN / BN (decisao Q21):
            // copia os bytes da representacao de T para um buffer bN com
            // tamanho >= bytesof(T).
            const std::uint32_t required = source.Representation().GetByteSize();
            if (target->GetByteSize() >= required)
            {
                valid = true;
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Cast to '" + target->DisplayName() + "' requires at least " +
                    std::to_string(required) + " bytes, got " +
                    std::to_string(target->GetByteSize()) + "."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
        }
        else if (source.IsBuffer() && !target->IsVoid())
        {
            // Conversao explicita universal bN / BN -> T (structs, arrays, etc.):
            // exige bytes restantes suficientes no buffer/view.
            const std::uint32_t required = target->Representation().GetByteSize();
            if (source.GetByteSize() >= required)
            {
                valid = true;
            }
            else
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    "Cast to '" + target->DisplayName() + "' reads " +
                    std::to_string(required) + " bytes, but the buffer has only " +
                    std::to_string(source.GetByteSize()) + " bytes remaining."
                );
                node.EvaluatedType = Type::MakeInvalid();
                return node.EvaluatedType;
            }
        }
    }
    else
    {
        // reinterpret_cast: mesma representacao, sem conversão de valor. Vale
        // para numericos de igual largura, ponteiro <-> inteiro do tamanho do
        // ponteiro e conversoes explicitas T <-> bN/BN com tamanho compativel.
        const bool numericPair = target->IsNumeric() && source.IsNumeric();
        const bool pointerPair =
            (target->IsPointer() && (source.IsPointer() || source.IsInteger())) ||
            (source.IsPointer() && (target->IsPointer() || target->IsInteger()));
        const bool bufferPair =
            (target->IsBuffer() && !source.IsVoid() &&
             target->GetByteSize() >= source.Representation().GetByteSize()) ||
            (source.IsBuffer() && !target->IsVoid() &&
             source.GetByteSize() >= target->Representation().GetByteSize());
        valid = (sameBits && (numericPair || pointerPair)) || bufferPair;
    }

    if (!valid)
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            std::string("Invalid ") +
            (node.Kind == CastKind::Static ? "static_cast" : "reinterpret_cast") +
            " from '" + source.DisplayName() + "' to '" + target->ToString() + "'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    node.EvaluatedType = *target;

    if (m_PointerBits == 32 && (RequiresX64Runtime(*target) || RequiresX64Runtime(source)))
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            "Cast entre '" + source.DisplayName() + "' e '" + target->DisplayName() +
            "' exige x86_64; inteiros largos, float e ponto fixo nao tem runtime em x86."
        );
        return node.EvaluatedType;
    }

    // O valor de um cast constante nao e anotado aqui: EvaluateConstExpr
    // conhece o Cast e o lowering dobra-o ao materializar a constante.

    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeSize(
    SizeNode& node
)
{
    Type operandType = Type::MakeInvalid();

    if (!node.Children.empty() && node.Children[0])
    {
        // A expressao e analisada apenas pelo tipo: FoldedValue no proprio no
        // impede o lowering de a avaliar ou de gerar qualquer acesso em runtime.
        operandType = AnalyzeExpression(*node.Children[0]);
    }
    else
    {
        if (const auto resolved = m_TypeAnalyzer.ResolveType(node.Type.Text, m_CurrentScopePrefix,
            {},
            [this](std::string_view exprText) -> std::optional<Type>
            {
                NodePtr expr = Parser::ParseStandaloneExpression(exprText, m_Diagnostics, m_CurrentScopePrefix);
                if (!expr) return std::nullopt;
                const Type t = AnalyzeExpression(*expr);
                if (!t.IsValid()) return std::nullopt;
                return t;
            }))
        {
            operandType = *resolved;
        }

        if (!operandType.IsValid())
        {
            // Um identificador isolado e ambiguo no parser (bytesof(x)): quando
            // nao nomeia um tipo, pode nomear uma variavel local/global, um
            // parametro ou um using built-in (ex: usize). Busca por sufixo para
            // nao depender do prefixo de secao/funcao.
            std::string simple = node.Type.Text;
            std::string suffix = "::" + simple;

            bool found = false;
            for (const auto& [name, type] : m_Semantic.Variables)
            {
                // Nome simples (ex. global 'g8') ou sufixo '::nome' (ex.
                // local 'Start::x' ou global 'Main::g8').
                if (name == simple ||
                    (name.size() >= suffix.size() &&
                     name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0))
                {
                    operandType = type;
                    found = true;
                    break;
                }
            }

            if (!found)
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    std::string("Unknown type or variable '") + node.Type.Text +
                    "' in " + (node.IsBitsof ? "bitsof" : "bytesof") + "."
                );
            }
        }
    }

    if (!operandType.IsValid())
    {
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    operandType = m_TypeAnalyzer.ResolveDeferredTypes(operandType);

    if (PendingDeferredLocation(operandType).has_value())
    {
        const Type& deferred = PendingDeferredType(operandType);
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            std::string("Cannot infer width of '") + deferred.Name + "' in " +
            (node.IsBitsof ? "bitsof" : "bytesof") + "."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    if (operandType.IsVoid())
    {
        m_Diagnostics.Add(
            DiagnosticLevel::Error,
            node.GetLocation(),
            std::string(node.IsBitsof ? "bitsof" : "bytesof") + " cannot be applied to 'void'."
        );
        node.EvaluatedType = Type::MakeInvalid();
        return node.EvaluatedType;
    }

    // bytesof/bitsof tem semantica de usize: inteiro sem sinal com a largura de
    // ponteiro do alvo. O valor e sempre uma constante de compilacao.
    node.EvaluatedType = Type::MakeUnsigned(m_PointerBits);
    node.FoldedValue = BigInt::FromUInt64(
        node.IsBitsof ? operandType.Bits : operandType.GetByteSize());
    return node.EvaluatedType;
}

Type SemanticAnalyzer::AnalyzeExpression(
    Node& node,
    const Type* expected
)
{
    const NodeType type = node.GetType();

    switch (type)
    {
        case NodeType::Literal:
        {
            LiteralNode& lit = static_cast<LiteralNode&>(node);

            if (lit.Value.Type == TokenType::Char)
            {
                // Literais de caractere (ex: 'A') sao u8.
                lit.EvaluatedType = Type::MakeUnsigned(8);
                lit.FoldedValue = BigInt(static_cast<std::int64_t>(static_cast<unsigned char>(lit.Value.Text[0])));
                return lit.EvaluatedType;
            }

            if (lit.Value.Type == TokenType::String)
            {
                // Literais de string sao buffers bN (sem NUL terminator).
                lit.EvaluatedType = Type::MakeBuffer(
                    static_cast<std::uint32_t>(lit.Value.Text.size() * 8));
                return lit.EvaluatedType;
            }

            // Literais decimais sem contexto explicito sao f64 por omissao.
            if (IsDecimalLiteralNode(lit))
            {
                lit.EvaluatedType = Type::MakeFloat(64);
                return lit.EvaluatedType;
            }

            const auto value = ParseNumberLiteral(lit.Value);

            if (!value.has_value())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    lit.GetLocation(),
                    "Invalid number '" + lit.Value.Text + "'."
                );
                lit.EvaluatedType = Type::MakeInvalid();
                return lit.EvaluatedType;
            }

            lit.FoldedValue = *value;
            lit.EvaluatedType = MinimalTypeForValue(*value);
            return lit.EvaluatedType;
        }

        case NodeType::Declaration:
            // Declaracao no corpo da funcao (ou dentro de um bloco de controlo).
            AnalyzeDeclaration(static_cast<DeclarationNode&>(node));
            return node.EvaluatedType;

        case NodeType::VariableCall:
        {
            VariableCallNode& varCall = static_cast<VariableCallNode&>(node);
            return AnalyzeVariableCall(varCall);
        }

        case NodeType::FunctionCall:
        {
            FunctionCallNode& funcCall = static_cast<FunctionCallNode&>(node);
            return AnalyzeFunctionCall(funcCall);
        }

        case NodeType::Assign:
        {
            AssignmentNode& assign = static_cast<AssignmentNode&>(node);
            AnalyzeAssignment(assign);
            return assign.EvaluatedType;
        }

        case NodeType::Unary:
        {
            UnaryNode& unary = static_cast<UnaryNode&>(node);
            return AnalyzeUnary(unary, expected);
        }

        case NodeType::Index:
        {
            IndexNode& index = static_cast<IndexNode&>(node);
            return AnalyzeIndex(index);
        }

        case NodeType::MemberAccess:
        {
            MemberAccessNode& member = static_cast<MemberAccessNode&>(node);
            return AnalyzeMember(member);
        }

        case NodeType::Aggregate:
            // Um agregado anonimo so ganha tipo no contexto de uma struct alvo;
            // a validacao real acontece em AnalyzeAggregate (init/atribuicao).
            node.EvaluatedType = Type::MakeInvalid();
            return node.EvaluatedType;

        case NodeType::Binary:
        {
            BinaryNode& binary = static_cast<BinaryNode&>(node);
            return AnalyzeBinary(binary);
        }

        case NodeType::Ternary:
        {
            TernaryNode& ternary = static_cast<TernaryNode&>(node);
            return AnalyzeTernary(ternary);
        }

        case NodeType::Cast:
        {
            CastNode& cast = static_cast<CastNode&>(node);
            return AnalyzeCast(cast);
        }

        case NodeType::Size:
        {
            SizeNode& size = static_cast<SizeNode&>(node);
            return AnalyzeSize(size);
        }

        case NodeType::Return:
        {
            ReturnNode& ret = static_cast<ReturnNode&>(node);
            const bool hasValue = !ret.Children.empty() && ret.Children[0] != nullptr;
            Type valueType = hasValue
                ? AnalyzeExpression(*ret.Children[0])
                : Type::MakeVoid();

            if (hasValue && ret.Children[0] && m_CurrentReturnType.has_value())
            {
                if (IsDecimalLiteralNode(*ret.Children[0]))
                {
                    if (!ResolveDecimalLiteral(*ret.Children[0], *m_CurrentReturnType))
                    {
                        const Type repr = m_CurrentReturnType->Representation();

                        if (!repr.IsFixed() && !repr.IsFloat())
                        {
                            m_Diagnostics.Add(
                                DiagnosticLevel::Error,
                                ret.GetLocation(),
                                "Decimal literal cannot be returned as '" +
                                m_CurrentReturnType->DisplayName() +
                                "'; use a fixed or float return type, or static_cast."
                            );
                            return Type::MakeVoid();
                        }
                    }

                    valueType = ret.Children[0]->EvaluatedType;
                }
            }

            if (!m_CurrentReturnType.has_value())
            {
                return Type::MakeVoid();
            }

            const Type& returnType = *m_CurrentReturnType;
            const std::string& functionName = m_CurrentFunctionName;

            if (returnType.IsVoid())
            {
                if (hasValue)
                {
                    m_Diagnostics.Add(
                        DiagnosticLevel::Error,
                        ret.GetLocation(),
                        "Void function '" + functionName + "' cannot return a value."
                    );
                }
            }
            else if (!hasValue || valueType.IsVoid())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    ret.GetLocation(),
                    "Function '" + functionName + "' must return a value of type '" + returnType.DisplayName() + "'."
                );
            }
            else if (returnType.IsPointer() && valueType.IsBuffer() &&
                     ret.Children[0] &&
                     !RestrictedBufferName(*ret.Children[0]).empty())
            {
                m_Diagnostics.Add(
                    DiagnosticLevel::Error,
                    ret.GetLocation(),
                    "Buffer '" + RestrictedBufferName(*ret.Children[0]) +
                    "' is declared [[restrict]]; returning it as '" +
                    returnType.DisplayName() + "' requires an explicit static_cast."
                );
            }
            else if (valueType.IsValid() && !returnType.CanAssignFrom(valueType) &&
                     !(returnType.IsPointer() && valueType.IsPointer() &&
                       returnType.Pointee() && valueType.Pointee() &&
                       IsStructType(*returnType.Pointee()) && IsStructType(*valueType.Pointee()) &&
                       StructsCompatible(*returnType.Pointee(), *valueType.Pointee())) &&
                     !(returnType.IsPointer() && valueType.IsInteger() &&
                       ret.Children[0] && IsNullPointerConstant(*ret.Children[0])))
            {
                const DiagnosticLevel level =
                    IsReinterpretationConversion(returnType, valueType)
                        ? DiagnosticLevel::Error
                        : DiagnosticLevel::Warning;

                m_Diagnostics.Add(
                    level,
                    ret.GetLocation(),
                    "Implicit conversion from '" + valueType.DisplayName() + "' to '" + returnType.DisplayName() + "' in return of '" + functionName + "'."
                );
            }

            return Type::MakeVoid();
        }

        case NodeType::If:
            return AnalyzeIf(static_cast<IfNode&>(node));

        case NodeType::Block:
            AnalyzeStatements(static_cast<BlockNode&>(node).Statements);
            return Type::MakeVoid();

        case NodeType::While:
            return AnalyzeWhile(static_cast<WhileNode&>(node));

        case NodeType::For:
            return AnalyzeFor(static_cast<ForNode&>(node));

        case NodeType::Break:
        case NodeType::Continue:
        {
            // Os alvos vivem na pilha de loops do lowering; aqui so se
            // garante que o statement esta de facto dentro de um loop.
            if (m_LoopDepth == 0)
            {
                DiagnosticCode code = (node.GetType() == NodeType::Break)
                    ? DiagnosticCode::E0212_BreakOutsideLoop
                    : DiagnosticCode::E0213_ContinueOutsideLoop;
                m_Diagnostics.Add(
                    code,
                    DiagnosticLevel::Error,
                    node.GetLocation(),
                    std::string("'") + (node.GetType() == NodeType::Break ? "break" : "continue") +
                    "' is only allowed inside a 'while' or a 'for' loop."
                );
            }
            return Type::MakeVoid();
        }

        case NodeType::Trap:
            // Aborta a execucao; nao produz valor.
            return Type::MakeVoid();

        case NodeType::Concurrency:
        {
            auto kind = static_cast<const ConcurrencyNode&>(node).GetKind();
            switch (kind)
            {
                case ConcurrencyKind::Lock:
                {
                    auto& concNode = static_cast<ConcurrencyNode&>(node);
                    Type targetType = Type::MakeInvalid();
                    std::string lockedVarName;
                    if (concNode.Children.size() >= 1 && concNode.Children[0])
                    {
                        if (concNode.Children[0]->GetType() == NodeType::VariableCall)
                        {
                            lockedVarName = static_cast<const VariableCallNode&>(*concNode.Children[0]).Name.Text;
                        }
                        targetType = AnalyzeExpression(*concNode.Children[0]);
                    }

                    // Verificador de estados (Q19): impede re-lock imediato da mesma variavel.
                    bool hadPrevState = false;
                    VarState prevState = VarState::Normal;
                    if (!lockedVarName.empty())
                    {
                        auto stIt = m_VarStates.find(lockedVarName);
                        if (stIt != m_VarStates.end())
                        {
                            hadPrevState = true;
                            prevState = stIt->second;
                            if (!m_CurrentFunctionUnsafe && stIt->second == VarState::Locked)
                            {
                                m_Diagnostics.Add(
                                    DiagnosticLevel::Error,
                                    concNode.GetLocation(),
                                    "Variable '" + lockedVarName + "' is already locked in an enclosing scope."
                                );
                            }
                        }
                        m_VarStates[lockedVarName] = VarState::Locked;
                    }
                    auto restoreLockState = [&]()
                    {
                        if (lockedVarName.empty()) return;
                        if (hadPrevState) m_VarStates[lockedVarName] = prevState;
                        else m_VarStates.erase(lockedVarName);
                    };

                    // Lock estrutural (Q20): se o alvo for uma struct (ou ponteiro
                    // para struct) com metodos lock() e unlock(), guarda o retorno
                    // em '__emux_lock_target' para acesso implicito via '.'.
                    Type baseType = targetType.IsPointer() && targetType.Pointee()
                        ? *targetType.Pointee()
                        : targetType;
                    const StructInfo* targetStruct = baseType.IsValid() ? FindStruct(baseType) : nullptr;
                    bool hasLockMethod = false;
                    if (targetStruct)
                    {
                        for (const auto& m : targetStruct->Methods)
                        {
                            if (m.Name == "lock")
                            {
                                hasLockMethod = true;
                                break;
                            }
                        }
                    }

                    if (hasLockMethod && targetStruct)
                    {
                        const std::string lockFnName = targetStruct->Name + "::lock";
                        auto lockIt = m_Semantic.Functions.find(lockFnName);
                        if (lockIt != m_Semantic.Functions.end() && !lockIt->second.ParameterTypes.empty())
                        {
                            const FunctionSignature& lockSig = lockIt->second;
                            const Type& retTy = lockSig.ReturnType;
                            const bool hasGuard = retTy.IsValid() && !retTy.IsVoid();

                            std::string unlockFnName;
                            bool unlockOnGuard = false;
                            bool unlockTakesPtr = false;

                            if (hasGuard)
                            {
                                const Type guardBase = retTy.IsPointer() && retTy.Pointee()
                                    ? *retTy.Pointee() : retTy;
                                if (const StructInfo* guardStruct = FindStruct(guardBase))
                                {
                                    for (const auto& m : guardStruct->Methods)
                                    {
                                        if (m.Name == "unlock")
                                        {
                                            unlockFnName = guardStruct->Name + "::unlock";
                                            unlockOnGuard = true;
                                            break;
                                        }
                                    }
                                }
                            }
                            if (unlockFnName.empty())
                            {
                                for (const auto& m : targetStruct->Methods)
                                {
                                    if (m.Name == "unlock")
                                    {
                                        unlockFnName = targetStruct->Name + "::unlock";
                                        unlockOnGuard = false;
                                        break;
                                    }
                                }
                            }

                            if (!unlockFnName.empty())
                            {
                                if (auto unlockIt = m_Semantic.Functions.find(unlockFnName);
                                    unlockIt != m_Semantic.Functions.end() &&
                                    !unlockIt->second.ParameterTypes.empty())
                                {
                                    unlockTakesPtr = unlockIt->second.ParameterTypes[0].IsPointer();
                                }

                                concNode.IsStructLock = true;
                                concNode.LockFuncName = lockFnName;
                                concNode.LockTakesPointer = lockSig.ParameterTypes[0].IsPointer();
                                concNode.UnlockFuncName = unlockFnName;
                                concNode.UnlockOnGuard = unlockOnGuard;
                                concNode.UnlockTakesPointer = unlockTakesPtr;
                                concNode.GuardLocalName = "__emux_lock_target";
                                concNode.GuardType = hasGuard ? retTy : targetType;

                                const auto prevIt = m_Semantic.Variables.find("__emux_lock_target");
                                const bool hadPrev = prevIt != m_Semantic.Variables.end();
                                const Type prevType = hadPrev ? prevIt->second : Type::MakeInvalid();
                                m_Semantic.Variables["__emux_lock_target"] = concNode.GuardType;

                                if (concNode.Children.size() >= 2 && concNode.Children[1])
                                {
                                    AnalyzeStatements(static_cast<BlockNode*>(concNode.Children[1].get())->Statements);
                                }

                                if (hadPrev) m_Semantic.Variables["__emux_lock_target"] = prevType;
                                else m_Semantic.Variables.erase("__emux_lock_target");
                                restoreLockState();
                                break;
                            }
                        }
                    }

                    if (concNode.Children.size() >= 2 && concNode.Children[1])
                    {
                        AnalyzeStatements(static_cast<BlockNode*>(concNode.Children[1].get())->Statements);
                    }
                    restoreLockState();
                    break;
                }

                case ConcurrencyKind::Unlock:
                {
                    // unlock mtx: analisa o mutex.
                    if (node.Children.size() >= 1 && node.Children[0])
                    {
                        AnalyzeExpression(*node.Children[0]);
                    }
                    break;
                }

                case ConcurrencyKind::ThreadSpawn:
                {
                    // thread f(args): analisa a chamada de funcao; retorno e future<T>.
                    // Suporta tanto chamada direta (thread func(args)) quanto indireta
                    // via ponteiro de funcao (thread fp(args)).
                    if (node.Children.size() >= 1 && node.Children[0])
                    {
                        Type calleeType = AnalyzeExpression(*node.Children[0]);

                        // Detecta chamada indireta via ponteiro de funcao.
                        auto* callNode = static_cast<FunctionCallNode*>(node.Children[0].get());
                        bool isIndirect = false;
                        Type fpTy;
                        if (callNode && node.Children[0]->GetType() == NodeType::FunctionCall)
                        {
                            if (callNode->IsIndirectCall && callNode->CalleeBase)
                            {
                                // Callee e uma expressao (ex.: table[0](args)).
                                fpTy = callNode->CalleeBase->EvaluatedType;
                                isIndirect = fpTy.IsValid() && fpTy.IsFunctionPointer();
                            }
                            else if (!callNode->Name.Text.empty())
                            {
                                // Variavel pelo nome: procura na tabela de variaveis.
                                auto varIt = m_Semantic.Variables.find(callNode->Name.Text);
                                if (varIt != m_Semantic.Variables.end() && varIt->second.IsFunctionPointer())
                                {
                                    fpTy = varIt->second;
                                    isIndirect = true;
                                }
                            }
                        }

                        Type returnType;
                        if (isIndirect)
                        {
                            // thread fp(args): extrai retorno e parametros do tipo FunctionPointer.
                            returnType = fpTy.SubType && fpTy.SubType->IsValid()
                                ? *fpTy.SubType
                                : Type::MakeVoid();

                            if (returnType.IsVoid())
                            {
                                m_Diagnostics.Add(
                                    DiagnosticLevel::Error,
                                    node.GetLocation(),
                                    "Thread function cannot return void; use a function that returns a value for future<T>."
                                );
                                return Type::MakeVoid();
                            }

                            // Validar contagem e tipos de argumentos contra o ponteiro de funcao.
                            const auto& fpParamTypes = fpTy.ParamTypes;
                            std::uint32_t argCount = static_cast<std::uint32_t>(callNode->Children.size());
                            if (argCount != static_cast<std::uint32_t>(fpParamTypes.size()))
                            {
                                m_Diagnostics.Add(
                                    DiagnosticLevel::Error,
                                    node.GetLocation(),
                                    "Thread function pointer expects " +
                                    std::to_string(fpParamTypes.size()) +
                                    " arguments, got " + std::to_string(argCount) + "."
                                );
                                return Type::MakeVoid();
                            }

                            for (std::uint32_t i = 0; i < argCount; ++i)
                            {
                                if (!callNode->Children[i])
                                {
                                    continue;
                                }
                                Type argType = AnalyzeExpression(*callNode->Children[i]);
                                const Type& paramTy = fpParamTypes[i];
                                if (!argType.IsValid() ||
                                    !(argType.CanAssignFrom(paramTy) || paramTy.CanAssignFrom(argType)))
                                {
                                    m_Diagnostics.Add(
                                        DiagnosticLevel::Error,
                                        node.GetLocation(),
                                        "Thread function pointer argument " +
                                        std::to_string(i) +
                                        " must be assignable to '" + paramTy.DisplayName() +
                                        "', got '" + argType.DisplayName() + "'."
                                    );
                                    return Type::MakeVoid();
                                }
                            }
                        }
                        else
                        {
                            // Chamada direta por nome: comportamento existente.
                            returnType = calleeType;

                            if (returnType.IsVoid())
                            {
                                m_Diagnostics.Add(
                                    DiagnosticLevel::Error,
                                    node.GetLocation(),
                                    "Thread function cannot return void; use a function that returns a value for future<T>."
                                );
                                return Type::MakeVoid();
                            }
                        }

                        // Coleta variaveis passadas por endereco (&x) nao thread-safe para
                        // rastrear estado shared_thread ate f.join() (Q19).
                        m_PendingThreadBorrows.clear();
                        if (!m_CurrentFunctionUnsafe &&
                            node.Children[0]->GetType() == NodeType::FunctionCall &&
                            callNode)
                        {
                            for (const auto& arg : callNode->Children)
                            {
                                const std::string varName = ExtractAddressOfVar(arg.get());
                                if (varName.empty()) continue;
                                auto vIt = m_Semantic.Variables.find(varName);
                                if (vIt != m_Semantic.Variables.end() && IsThreadSafeType(vIt->second))
                                {
                                    continue;
                                }
                                m_PendingThreadBorrows.push_back(varName);
                            }
                        }

                        // O tipo da expressao thread f(args) ou thread fp(args) e future<T>.
                        Type futureType = Type::MakeFuture(returnType, m_PointerBits);
                        node.EvaluatedType = futureType;
                        return futureType;
                    }
                    break;
                }

                case ConcurrencyKind::Yield:
                    // yield: cede controle ao scheduler; nao produz valor.
                    break;
            }
            return Type::MakeVoid();
        }

        default:
            return Type::MakeVoid();
    }
}


namespace
{


// SemanticAnalyzer(1): percorre a AST de um modulo e valida apenas regras
// estruturais, sem precisar de tipos resolvidos nem de outras tabelas.
void ValidateStructureNode(Node& node, Diagnostics& diagnostics)
{
    switch (node.GetType())
    {
        case NodeType::Struct:
        {
            auto& structNode = static_cast<StructNode&>(node);
            std::unordered_set<std::string> fieldNames;

            for (const StructFieldDecl& field : structNode.Fields)
            {
                if (!fieldNames.insert(field.Name.Text).second)
                {
                    diagnostics.Add(
                        DiagnosticCode::E0217_DuplicateField,
                        DiagnosticLevel::Error,
                        field.Name.Location,
                        "Field '" + field.Name.Text + "' is already defined in struct '" +
                        structNode.Name.Text + "'."
                    );
                }
            }
            break;
        }

        case NodeType::Function:
        {
            auto& function = static_cast<FunctionNode&>(node);
            std::unordered_set<std::string> templateParams;

            for (const Token& parameter : function.TemplateParams)
            {
                if (!templateParams.insert(parameter.Text).second)
                {
                    diagnostics.Add(
                        DiagnosticCode::E0202_RedeclaredSymbol,
                        DiagnosticLevel::Error,
                        parameter.Location,
                        "Template parameter '" + parameter.Text +
                        "' is already defined in function '" + function.Name.Text + "'."
                    );
                }
            }
            break;
        }

        case NodeType::Block:
        {
            auto& block = static_cast<BlockNode&>(node);
            for (auto& statement : block.Statements)
            {
                if (statement) ValidateStructureNode(*statement, diagnostics);
            }
            return;
        }

        case NodeType::If:
        {
            auto& ifNode = static_cast<IfNode&>(node);
            if (ifNode.Condition) ValidateStructureNode(*ifNode.Condition, diagnostics);
            if (ifNode.Then) ValidateStructureNode(*ifNode.Then, diagnostics);
            if (ifNode.Else) ValidateStructureNode(*ifNode.Else, diagnostics);
            return;
        }

        case NodeType::While:
        {
            auto& whileNode = static_cast<WhileNode&>(node);
            if (whileNode.Condition) ValidateStructureNode(*whileNode.Condition, diagnostics);
            if (whileNode.Body) ValidateStructureNode(*whileNode.Body, diagnostics);
            return;
        }

        case NodeType::For:
        {
            auto& forNode = static_cast<ForNode&>(node);
            if (forNode.Init) ValidateStructureNode(*forNode.Init, diagnostics);
            if (forNode.Condition) ValidateStructureNode(*forNode.Condition, diagnostics);
            if (forNode.Step) ValidateStructureNode(*forNode.Step, diagnostics);
            if (forNode.Body) ValidateStructureNode(*forNode.Body, diagnostics);
            return;
        }

        default:
            break;
    }

    for (auto& child : node.Children)
    {
        if (child) ValidateStructureNode(*child, diagnostics);
    }
}

} // namespace

void SemanticAnalyzer::AnalyzeStructure(
    const std::vector<Module>& modules,
    Diagnostics& diagnostics
)
{
    for (const Module& module : modules)
    {
        if (module.Frontend.AST)
        {
            ValidateStructureNode(*module.Frontend.AST, diagnostics);
        }
    }
}

}




