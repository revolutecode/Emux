#pragma once

#include "Emux/Compiler/AttrList.hpp"
#include "Emux/Compiler/Parser/AttrParser.hpp"
#include "Emux/Compiler/Scope.hpp"
#include <memory>
#include <string>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <functional>
#include <optional>

#include <Emux/Compiler/FrontendContext.hpp>
#include <Emux/Compiler/Parser/OptionalToken.hpp>
#include <Emux/Compiler/AST/Program.hpp>
#include <Emux/Compiler/AST/SectionNode.hpp>
#include <Emux/Compiler/AST/FunctionParameter.hpp>
#include <Emux/Compiler/AST/BinaryNode.hpp>
#include <Emux/Compiler/AST/DeclarationNode.hpp>
#include <Emux/Compiler/AST/StructNode.hpp>
#include <Emux/Compiler/AST/NodePtr.hpp>

namespace Emux
{

class BlockNode;

class Parser
{

public:

    explicit Parser(
        FrontendContext& context
    );

    void Parse();

    // Faz o parse de uma expressao isolada (ex.: o argumento de typeof(expr)).
    static NodePtr ParseStandaloneExpression(
        std::string_view text,
        Diagnostics& diagnostics,
        std::string_view scopePrefix = {}
    );

private:

    bool IsAtEnd() const;

    const Token& Current() const;

    const Token& Previous() const;

    const Token& Peek(size_t offset = 0) const;

    void Advance();

    bool Check(TokenType type) const;

    OptionalToken Match(TokenType type);

    OptionalToken Consume(
        TokenType type,
        std::string_view message
    );

    // Fecho de lista de argumentos de tipo: aceita '>' ou o primeiro '>' de
    // um token '>>' (aninhamento de genericos). Neste ultimo caso o token
    // atual e reduzido a um unico '>' para o nivel exterior.
    bool CheckTypeArgumentEnd() const;
    std::optional<Token> ConsumeTypeArgumentEnd(std::string_view message);

    // Lê um tipo terminado opcionalmente por '*', ex: u8, i64*, void**.
    std::optional<Token> ParseTypeToken(std::string_view message);

    void SkipNewLines();
    void AdvanceAndSNL();

    void Synchronize();
    
    bool IsGroupAttrStart() const;
    bool IsCallStart() const;
    // 'Nome<...>(...)' com tipos bem formados entre '<' e '>' e '(' a seguir.
    // O lookahead evita confundir 'a < b' com uma chamada generica.
    bool IsTemplateCallStart() const;
    bool IsAssignmentStart() const;
    bool IsLiteral() const;
    bool IsLiteral(const Token& token) const;
    bool IsBinary() const;
    bool IsBinary(const Token& token) const;

private:
    void ParseGroupAttr();

    void ParseDependencies(Node& section);

    void ParseFunction(Node& node, bool exported);

    void ParseVariable(Node& node, bool exported);

    void ParseLocal(Node& node);

    // Gramatica comum de '<nome> : <tipo> [= literal]', partilhada por
    // 'global', 'local' de seccao e 'local' de corpo. Devolve false quando o
    // cabeca esta incompleto.
    bool ParseDeclaration(DeclarationNode& declaration);

    void ParseUsing(Node& node);
    void ParseImport();
    void ParseFriend();
    void ParseEnum(Node& node);
    void ParseStruct(Node& node, bool exported = true);
    
    std::optional<BinaryOperation> TokenToBinaryOperation(TokenType type) const;
    std::unique_ptr<Node> ParseExpression(int precedence = 0);
    std::unique_ptr<Node> ParsePrimary();
    // Aplica sufixos de expressão (indexação) ao nó base já construído.
    std::unique_ptr<Node> ParsePostfix(std::unique_ptr<Node> base);
    // Chamada de template: Nome<Tipo>(args). Guarda os tipos em TemplateArgs;
    // a analise semantica resolve-os e substitui o nome pelo mangled concreto.
    std::unique_ptr<Node> ParseTemplateCall(std::unique_ptr<Node> base);
    void ParseExpression(Node& node);
    void ParseFunctionCall(Node& node);
    void ParseVariableCall(Node& node);
    void ParseAssignment(Node& node);
    void ParseDerefAssignment(Node& node);
    bool IsDerefAssignment() const;
    // base[índice] = valor (escrita por índice).
    bool IsIndexAssignment() const;
    void ParseIndexAssignment(Node& node);
    // Atribuicao cujo alvo e uma expressao de endereco ja desenrolada:
    // *(b + K) = v, First(p)[0] = v.
    void ParseExpressionAssignment(Node& node, std::unique_ptr<Node> expr);
    // Primeiro nome no caminho do endereco; serve de etiqueta nas mensagens.
    static std::string LeftmostVariableName(const Node& expr);
    // nome++ / nome-- (postfix): desugerado para nome += 1 / nome -= 1.
    bool IsIncrementStart() const;
    void ParseIncrement(Node& node);
    void ParseLiteral(Node& node);
    std::unique_ptr<Node> ParseCast();
    std::unique_ptr<Node> ParseSize();
    void ParseIR(Node& node);
    void ParseAsm(Node& node);
    void ParseReturn(Node& node);

    // Lê uma diretiva de importacao de header C: cimport Nome from "arquivo.h" [operadores].
    void ParseCImport();

    // Lê um metodo Go-style dentro de uma struct:
    // 'func (receiver: Tipo) nome(params) retType { body }'.
    // Deve ser chamado quando o token atual e 'func' seguido de '('.
    // Devolve nullopt em caso de erro de sintaxe.
    std::optional<MethodDecl> ParseMethod();

    // Diretiva de renomeacao com escopo: from <origem> [to <destino>] [<op> <valor>].
    // Diretivas sem secao ativa valem para o ficheiro inteiro; dentro de uma
    // secao valem ate ao fim dessa seccao; dentro de um bloco valem ate ao '}'.
    bool IsFromDirectiveStart() const;
    enum class RenameScope { File, Module, Block };
    void ParseFromDirective(RenameScope scope);
    std::vector<std::string> ParseRenameNameParts();
    static std::string JoinNameParts(const std::vector<std::string>& parts, std::size_t start = 0);
    static bool IsRenameOperatorName(const std::string& name);
    static bool ApplyRenameOperator(
        std::string& symbolName,
        const std::string& op,
        const std::string& value,
        const SourceLocation& location,
        Diagnostics& diagnostics
    );
    // Traduz um nome ja resolvido no escopo aparente para o nome interno
    // quando existe uma renomeacao ativa. Emite erro quando o nome original
    // renomeado e referenciado dentro do escopo ativo.
    std::string ResolveRenamedReference(
        const std::string& apparentName,
        std::string_view writtenName,
        const SourceLocation& location
    );
    // Recolhe um nome de tipo simples/qualificado e aplica renomeacoes.
    std::string ResolveTypeReferenceName(
        const std::vector<std::string>& parts,
        const SourceLocation& location
    );
    // Traduz nomes de tipo dentro de um texto de tipo (ex.: casts/sizeof),
    // preservando ponteiros, arrays e expressoes comptime.
    std::string TranslateTypeText(
        const std::string& text,
        const SourceLocation& location
    );
    // Nome canonico interno de uma origem simples/qualificada de 'from'.
    std::string ResolveOriginCanonical(
        const std::vector<std::string>& parts
    ) const;
    void CheckDeclarationNameConflict(
        const std::string& shortName,
        const SourceLocation& location
    );
    bool HasActiveRenames() const;

    // Controlo de fluxo. Each parses a full statement and pushes the resulting
    // If/While/For node into `node.Children`.
    void ParseIf(Node& node);
    void ParseWhile(Node& node);
    void ParseFor(Node& node);
    // Lê '( <expr> )' como condição; devolve o nó da expressão.
    NodePtr ParseCondition(std::string_view keyword);
    // Recolhe os statements entre '{' e '}' no vetor; consome as chavetas.
    bool ParseBlock(BlockNode& block);

    void ParseStatement(Node& node);

    // Consome terminadores ';' e, no modo required, exige pelo menos um.
    void EndStatement();
    
    std::optional<std::string> HelperScopedName();
    
    void OpenGlobalScope(const Token& nameTok, const AttrList& attrs);      // Chamar sempre que o Parser cria um node de declaração.
    void StampAttrs(Node& n) {
        AttrListBuilder stamped;
        stamped.Merge(n.Attrs);
        stamped.Merge(m_Pending.Build());
        stamped.Merge(m_CurrentScope.Attrs);
        n.Attrs = stamped.Build();
        m_Pending.Clear();
    }  
        
private:

    FrontendContext& m_Context;
    std::unordered_map<std::string, Scope> m_Scopes;

    // AST do ficheiro em construcao e a seccao ativa. Um SectionNode por
    // grafia de seccao neste ficheiro; reabrir [Nome] reutiliza o mesmo no.
    Program* m_Program = nullptr;
    SectionNode* m_CurrentSection = nullptr;
    std::unordered_map<std::string, SectionNode*> m_SectionNodes;

    size_t m_Position = 0;
    Scope m_CurrentScope;
    AttrListBuilder m_Pending;
    int m_ParenDepth = 0;

    // Pilha de escopos lexicais de nomes locais. Cada nivel mapeia um nome
    // simples (ex: "x") para o seu nome mangled completo (ex: "Main::foo::x#3"),
    // permitindo shadowing de blocos aninhados. O vetor esta vazio fora de um
    // corpo de funcao/bloco.
    std::vector<std::unordered_map<std::string, std::string>> m_LocalScopeStack;

    // Contador monotonico para gerar nomes mangled unicos de locais.
    std::uint32_t m_LocalCounter = 0;

    // Nomes simples de todos os locais ja declarados na funcao atual, mesmo
    // em blocos que ja fecharam. Dois blocos irmaos (if/else, dois while)
    // podem declarar o mesmo nome; cada um precisa de uma chave unica para a
    // semantica, senao a segunda declaracao colide com a primeira.
    std::unordered_set<std::string> m_FunctionLocalNames;

    // Entrada de renomeacao ativa num escopo (ficheiro, modulo ou bloco).
    // 'Target' e o nome canonico interno usado no AST/semantica/linker;
    // 'VisibleNames' sao nomes aparentes que traduzem para Target;
    // 'HiddenNames' sao nomes aparentes do original proibidos no escopo.
    struct RenameEntry
    {
        std::string Target;
        std::string AliasDisplay;
        std::string OriginalDisplay;
        std::vector<std::string> VisibleNames;
        std::vector<std::string> HiddenNames;
        SourceLocation Location;
    };

    std::vector<RenameEntry> m_FileRenames;
    std::vector<RenameEntry> m_ModuleRenames;
    std::vector<std::vector<RenameEntry>> m_BlockRenames;
    int m_LockDepth = 0;

    void PushRenameScope();
    void PopRenameScope();
    bool IsRenameAliasVisible(const std::string& apparentName) const;
    bool IsRenameHidden(const std::string& apparentName) const;
    const RenameEntry* FindRenameByVisible(const std::string& apparentName) const;
    const RenameEntry* FindRenameByHidden(const std::string& apparentName) const;
    void AddRenameEntry(RenameScope scope, RenameEntry entry);

    // Empilha um novo escopo lexical (inicio de corpo de funcao ou bloco {}).
    void PushLocalScope();
    // Desempilha o escopo lexical mais interno.
    void PopLocalScope();
    // Gera um nome para uma declaracao local: simples quando nao ha shadowing,
    // mangled com #N quando o nome ja existe num escopo visível.
    std::string MangleLocalName(const std::string& simpleName);
    // Devolve true se o nome simples ja existe num escopo visivel (sombra ou
    // colide com um local anterior).
    bool LocalNameExists(const std::string& simpleName) const;
    // Resolve um nome simples para o seu nome completo, buscando do escopo mais
    // interno para o mais externo. Devolve nullopt quando nao ha local visivel.
    std::optional<std::string> ResolveLocalName(const std::string& simpleName) const;
};

}
