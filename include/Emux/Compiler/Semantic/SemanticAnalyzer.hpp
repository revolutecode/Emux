#pragma once

#include <Emux/Compiler/AST/AssignmentNode.hpp>
#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/CastNode.hpp>
#include <Emux/Compiler/AST/ControlFlowNodes.hpp>
#include <Emux/Compiler/AST/DeclarationNode.hpp>
#include <Emux/Compiler/AST/EnumNode.hpp>
#include <Emux/Compiler/AST/FunctionCallNode.hpp>
#include <Emux/Compiler/AST/FunctionNode.hpp>
#include <Emux/Compiler/AST/IndexNode.hpp>
#include <Emux/Compiler/AST/MemberAccessNode.hpp>
#include <Emux/Compiler/AST/AggregateNode.hpp>
#include <Emux/Compiler/AST/Program.hpp>
#include <Emux/Compiler/AST/SizeNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/TernaryNode.hpp>
#include <Emux/Compiler/AST/UnaryNode.hpp>
#include <Emux/Compiler/AST/VariableCallNode.hpp>
#include <Emux/Compiler/Module.hpp>
#include <Emux/Compiler/Diagnostics.hpp>
#include <Emux/Compiler/SourceLocation.hpp>
#include <Emux/Compiler/Semantic/ComptimeResolver.hpp>
#include <Emux/Compiler/Semantic/SemanticContext.hpp>
#include <Emux/Compiler/Semantic/Type.hpp>
#include <Emux/Compiler/Semantic/TypeAnalyzer.hpp>
#include <Emux/Compiler/Semantic/TypeContext.hpp>
#include <Emux/Compiler/Semantic/TypeExpression.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

class BigInt;

// Regista bool, usize, isize, uptr e iptr como usings restritos embutidos,
// dependentes da largura de ponteiro da plataforma.
void RegisterBuiltinTypes(
    SemanticContext& semantic,
    std::uint32_t pointerBits
);

class SemanticAnalyzer;

// Funcao generica declarada, tal como escrita. O no vive no AST do modulo dono;
// a instanciacao concreta e criada por esse modulo, mesmo quando a chamada vem
// de outro.
struct TemplateFunctionInfo
{
    FunctionNode* Node = nullptr;
    std::string OwnerModule;
    bool IsExported = true;
};

// Trabalho de instanciacao adiado para depois da analise dos corpos normais.
// O corpo de uma instancia pode chamar outras funcoes genericas, pelo que a
// fila e consumida em rondas ate estabilizar.
struct TemplateInstantiationJob
{
    SemanticAnalyzer* Owner = nullptr;
    FunctionNode* Function = nullptr;
    std::unordered_map<std::string, Type> Substitutions;
    // Larguras inferidas por classe ('i', 'u', 'f', 'q', 'b') para os
    // templates implicitos criados a partir de i(auto)/u(auto)/...
    std::unordered_map<char, Type> WidthSubstitutions;
};

// Informacao de um template de struct generico, tal como declarado no modulo dono.
struct StructTemplateInfo
{
    StructNode* Node = nullptr;
    std::string OwnerModule;
    bool IsExported = true;
};

// Instancia concreta (monomorfizada) de um template de struct generico.
struct StructInstanceInfo
{
    std::string MangledName;
    std::string OwnerModule;
    StructInfo Info;
    std::vector<Type> ResolvedArgs;
    Type Type;
};

// Estado partilhado por todos os analisadores do projeto. Existe para que uma
// chamada num modulo consiga instanciar uma funcao ou struct declarada noutro
// modulo no analisador dono (com as tabelas privadas desse modulo).
struct TemplateAnalysisWorld
{
    // Funcoes genericas por nome base completo ('Main::Ident').
    std::unordered_map<std::string, TemplateFunctionInfo> Templates;
    // Templates de struct genericos por chave qualificada ('Modulo::Nome').
    std::unordered_map<std::string, StructTemplateInfo> StructTemplates;
    // Instancias concretas de structs genericos por nome mangled.
    std::unordered_map<std::string, StructInstanceInfo> StructInstances;
    // Analisadores por nome de modulo, para localizar o dono de um template.
    std::unordered_map<std::string, SemanticAnalyzer*> Analyzers;
    // Instancias cujo corpo ainda falta analisar.
    std::vector<TemplateInstantiationJob> Pending;
};

class SemanticAnalyzer
{
public:
    SemanticAnalyzer(
        Program& program,
        SemanticContext& semantic,
        Diagnostics& diagnostics,
        std::uint32_t pointerBits = 64,
        TypeContext* types = nullptr
    );

    // Estado partilhado de instanciacao. O Analyze preenche-o antes de
    // registar as declaracoes. Encaminha para o TypeAnalyzer para que a
    // resolucao de tipos de structs genericos tambem aceda ao mundo partilhado.
    void SetTemplateWorld(TemplateAnalysisWorld* world)
    {
        m_World = world;
        m_TypeAnalyzer.SetTemplateWorld(world);
    }

    // Instancia um template de struct generico, delegando para o modulo dono
    // quando necessario, e importa o StructInfo/ResolvedTypes neste modulo.
    std::optional<Type> InstantiateStructTemplate(
        std::string_view baseName,
        std::string_view argsText,
        const std::string& scope,
        std::optional<SourceLocation> loc = std::nullopt
    );

    // Acesso ao contexto semantico deste modulo (para importacao cross-module).
    SemanticContext& GetSemantic()
    {
        return m_Semantic;
    }

    // Regista os using do módulo antes de qualquer variável/função, para que
    // todos os módulos possam usá-los independentemente da ordem.
    void RegisterTypeAliases();

    // Regista os enums do módulo: o tipo nomeado e cada elemento, que passa a
    // ser uma constante de compilação. Corre depois dos using, porque o tipo
    // dos elementos pode ser um alias de outro módulo.
    void RegisterEnums();

    // Regista as structs do módulo: o tipo nominal e o layout dos campos.
    // Corre depois dos using/enums (os campos podem usar esses tipos) e antes
    // das declarações (as variáveis podem ser de um tipo struct).
    void RegisterStructs();

    // Primeira fase: registra declarações de todos os módulos antes de
    // analisar qualquer corpo, para que a ordem dos arquivos não importe.
    void RegisterDeclarations();

    // Segunda fase: analisa corpos e chamadas usando as tabelas globais.
    void AnalyzeBodies();

    // Passagem final: resolve declaracoes cujo tipo (i(auto)/u(auto)/etc.)
    // ficou pendente e emite erro nas que nunca puderam ser inferidas.
    void ResolveDeferredDeclarations();

    // Analisa o corpo de uma instancia ja declarada com as substituicoes
    // ativas.
    void AnalyzeTemplateInstance(
        FunctionNode& instance,
        const std::unordered_map<std::string, Type>& substitutions,
        const std::unordered_map<char, Type>& widths = {}
    );

    // SemanticAnalyzer(1): validacao estrutural por modulo, antes de qualquer
    // resolucao de tipos. So olha para regras que dependem apenas da forma da
    // AST (campos duplicados em structs, parametros de template duplicados).
    // Nao emite diagnosticos de tipo; esses pertencem ao SemanticAnalyzer(2).
    static void AnalyzeStructure(
        const std::vector<Module>& modules,
        Diagnostics& diagnostics
    );

private:
    // Analisa uma declaracao. StorageClass decide se a variavel vive numa
    // regiao estatica ou num slot da frame e que regras adicionais aplicar.
    void AnalyzeDeclaration(
        DeclarationNode& variable
    );

    // Resolve o tipo dos elementos, aplica o auto-incremento de [[step]] e
    // regista cada elemento como constante imutável.
    void AnalyzeEnum(
        EnumNode& node
    );

    // Calcula o layout (offsets, tamanho, alinhamento) de uma struct e regista
    // o tipo nominal. Recursivo para campos de struct aninhada; deteta ciclos.
    void ComputeStructLayout(
        StructNode& node
    );

    // Verdadeiro quando o tipo e uma struct registada (nominal sobre buffer).
    bool IsStructType(
        const Type& type
    ) const;

    // Layout da struct por tras do tipo, ou nullptr quando nao e uma struct.
    const StructInfo* FindStruct(
        const Type& type
    ) const;

    // Compatibilidade entre structs: identidade nominal por omissao;
    // equivalencia estrutural quando alguma delas e [[unrestrict]].
    bool StructsCompatible(
        const Type& dst,
        const Type& src
    ) const;

    // 'Enum::Elemento' chega do parser como 'enum::Elemento', sem o escopo.
    // Devolve a chave completa quando o sufixo identifica um único elemento.
    std::optional<std::string> ResolveEnumElement(
        const std::string& name
    ) const;

    // Valida o inicializador de uma declaracao: literal de string
    // para blocos b, literal numerico para escalares. [[const]] vai para
    // .rdata; sem [[const]] o valor e mutavel e vive em .data. Nos locais o
    // inicializador materializa-se como um store no slot, em runtime.
    void ValidateInitializer(
        DeclarationNode& variable,
        const Type& type,
        bool isLocal
    );

    Type AnalyzeVariableCall(
        VariableCallNode& variable
    );

    void DeclareFunction(
        FunctionNode& function,
        const std::string& typeScope = {}
    );

    void RegisterExportSymbol(
        const std::string& symbol,
        const std::string& owner,
        const SourceLocation& location
    );

    void AnalyzeFunctionBody(
        FunctionNode& function
    );

    // Nome do bloco b [[restrict]] referido pela expressao, ou vazio quando
    // nao se trata de um bloco restrito.
    std::string RestrictedBufferName(
        const Node& node
    ) const;

    Type AnalyzeFunctionCall(
        FunctionCallNode& function
    );

    // Resolve os TemplateArgs da chamada, instancia a funcao generica (se
    // necessario) e substitui o nome da chamada pelo nome mangled concreto.
    bool InstantiateTemplate(
        FunctionCallNode& function
    );

    // Instancia um template implicito (assinatura com i(auto)/u(auto)/...)
    // inferindo as larguras a partir dos tipos dos argumentos.
    bool InstantiateImplicitTemplate(
        FunctionCallNode& function,
        const TemplateFunctionInfo& info,
        FunctionNode& generic,
        const std::vector<Type>& argumentTypes
    );

    // Instancia um template implícito a partir dos tipos de parâmetro do tipo
    // alvo esperado (ex.: ^(B74, u32) i32 para &println). Reutiliza o núcleo
    // de InstantiateImplicitTemplate mas usa expected->ParamTypes como
    // argumentTypes e escreve o nome mangled no operando do AddressOf.
    bool InstantiateImplicitTemplateFromExpected(
        UnaryNode& node,
        const TemplateFunctionInfo& info,
        FunctionNode& generic,
        const Type* expected
    );

    // Procura uma função registada pelo nome exato ou pelo sufixo após '::'.
    // Devolve o nome da chave encontrada (ou vazio).
    std::optional<std::string> FindFunctionByName(
        const std::string& name
    ) const;

    // Cria (uma unica vez) o clone concreto no modulo dono, regista a
    // assinatura e agenda a analise do corpo. Devolve a assinatura concreta
    // em outSignature.
    void InstantiateTemplateFunction(
        const TemplateFunctionInfo& info,
        const std::string& mangledName,
        const std::unordered_map<std::string, Type>& substitutions,
        const std::unordered_map<char, Type>& widths,
        FunctionSignature& outSignature,
        const std::unordered_map<std::string, Type>& paramTypeOverrides = {}
    );

    // Poe o clone no AST do modulo, na mesma seccao da funcao generica.
    void AppendInstantiatedFunction(
        const FunctionNode& generic,
        std::unique_ptr<FunctionNode> clone
    );

    void AnalyzeAssignment(
        AssignmentNode& node
    );

    Type AnalyzeUnary(
        UnaryNode& node,
        const Type* expected = nullptr
    );

    Type AnalyzeIndex(
        IndexNode& node
    );

    // base.campo: resolve o campo no layout da struct base e anota o offset e
    // o tipo do campo, para o lowering nao precisar do registo de layouts.
    Type AnalyzeMember(
        MemberAccessNode& node
    );

    // Literal agregado '{ .. }' contra o layout de uma struct: valida o numero
    // de elementos e o encaixe de cada um, recursando em campos struct, e anota
    // offsets/tipos para o lowering. Devolve false quando ha erro.
    bool AnalyzeAggregate(
        AggregateNode& node,
        const Type& structType
    );

    Type AnalyzeBinary(
        BinaryNode& node
    );

    Type AnalyzeTernary(
        TernaryNode& node
    );

    Type AnalyzeCast(
        CastNode& node
    );

    Type AnalyzeSize(
        SizeNode& node
    );

    Type AnalyzeExpression(
        Node& node,
        const Type* expected = nullptr
    );

    // Resolucao de tipos (delegado para TypeAnalyzer).
    std::optional<Type> ResolveType(
        std::string_view text,
        const std::string& scope,
        std::optional<SourceLocation> loc = std::nullopt
    );
    std::optional<Type> ResolveAlias(
        const std::string& key,
        int depth,
        std::optional<SourceLocation> useLoc = std::nullopt
    );
    std::optional<Type> ResolveNamedType(
        std::string_view name,
        const std::string& scope,
        std::optional<SourceLocation> useLoc = std::nullopt
    );
    std::optional<Type> ResolveTypeExpressionWithWidths(
        const TypeExpression& expr,
        const std::string& scope
    );
    Type ResolveDeferredTypes(const Type& type) const;
    Type ResolveDeferredWithHint(
        const Type& type,
        const Type& hint,
        Node* node = nullptr
    );
    void UnifyDeferredType(SourceLocation loc, const Type& concrete);
    bool UnifyDeferredWithLiteral(
        SourceLocation loc,
        const std::string& pattern,
        const BigInt& value
    );

    // Controlo de fluxo: analisam a condicao e recursam nos blocos.
    Type AnalyzeIf(IfNode& node);
    Type AnalyzeWhile(WhileNode& node);
    Type AnalyzeFor(ForNode& node);
    // Analisa uma sequencia de statements (corpo de bloco) e valida a condicao.
    void AnalyzeStatements(std::vector<NodePtr>& statements);
    void AnalyzeCondition(Node* condition, const SourceLocation& location);

private:
    Program& m_Program;
    SemanticContext& m_Semantic;
    Diagnostics& m_Diagnostics;
    std::uint32_t m_PointerBits = 64;
    // Contexto de tipos do modulo (TypeAnalyzer(1)); opcional para chamadas
    // antigas que ainda nao o fornecem.
    TypeContext* m_Types = nullptr;

    // TypeAnalyzer possui toda a logica de resolucao de tipos e inferencia
    // de larguras. O SemanticAnalyzer delega para ele.
    TypeAnalyzer m_TypeAnalyzer;

    std::optional<Type> m_CurrentReturnType;
    std::string m_CurrentFunctionName;
    std::string m_CurrentScopePrefix;
    // Chave do enum a ser analisado: dentro dos inicializadores dos seus
    // elementos um nome simples refere-se a outro elemento do mesmo enum.
    std::string m_CurrentEnumKey;

    // Estado partilhado de instanciacao (preenchido por Analyze).
    TemplateAnalysisWorld* m_World = nullptr;

    // Nomes escopados dos 'local' declarados no corpo em analise; saem do
    // ambito quando AnalyzeFunctionBody termina, como os parametros.
    std::vector<std::string> m_BodyLocals;
    std::unordered_set<std::string> m_VlaVariables;

    // Tipos concretos por nome de parametro durante a declaracao de uma
    // instancia: permite que cada parametro b(auto) infira o seu proprio
    // tamanho de buffer, independentemente dos restantes.
    std::unordered_map<std::string, Type> m_ParamTypeOverrides;

    // Soma dos bytes dos 'local' declarados no corpo em analise; comparada com
    // kMaxFrameBytes para diagnosticar frames grandes demais em comptime.
    std::uint64_t m_CurrentFrameBytes = 0;

    // Verdadeiro enquanto se analisa o corpo de uma funcao [[noframe]]: os
    // seus 'local' sao rejeitados na declaracao.
    bool m_CurrentFunctionNoFrame = false;

    // Profundidade de loops no corpo em analise. 'break' e 'continue' so tem
    // alvo quando e maior que zero; os 'if' no caminho nao a alteram.
    int m_LoopDepth = 0;

    // Estados de variaveis em tempo de compilacao (Q19 - versao minima).
    enum class VarState : std::uint8_t
    {
        Normal,
        BorrowedRead,
        BorrowedMut,
        Locked,
        SharedThread,
        Moved
    };
    bool m_CurrentFunctionUnsafe = false;
    std::unordered_map<std::string, VarState> m_VarStates;
    std::unordered_map<std::string, std::string> m_VarStateOwners;
    std::vector<std::string> m_PendingThreadBorrows;

    bool IsThreadSafeType(const Type& type) const;
    void CheckVarReadable(const std::string& name, const SourceLocation& location);
    void CheckVarWritable(const std::string& name, const SourceLocation& location);
    void CheckCallBorrows(
        const FunctionCallNode& call,
        const std::vector<AttrList>* paramAttrs = nullptr
    );
    void ReleaseThreadBorrows(const std::string& futureName);
    static std::string ExtractAddressOfVar(const Node* node);

    // Contexto para TypeAnalyzer e ComptimeResolver (delegado para TypeAnalyzer).
    TypeAnalyzer::ResolveContext MakeTypeResolverContext(std::string_view scopePrefix);
    ComptimeResolver::Context MakeComptimeContext(std::string_view scopePrefix);
};

}
