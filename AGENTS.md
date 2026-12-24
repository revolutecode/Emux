# Regras de Orquestração e Fluxo de Agentes

Este repositório utiliza uma arquitetura multi-agente via `opencode-orchestrator` (`Commander`, `Planner`, `Worker`, `Reviewer`) aliada ao subagente nativo `explore`. Siga estritamente a divisão de responsabilidades abaixo:

## 1. Papéis e Delegação Obrigatória

- **Commander (Orquestrador Principal - Nemotron 3 Ultra):**
  - **NUNCA** edite, crie ou apague arquivos diretamente. Toda alteração de código ou documentação deve ser delegada ao `Worker`.
  - **NUNCA** use ferramentas de leitura (`read`, `grep`, `glob`, `list`) ou `bash` diretamente. Para inspecionar arquivos, logs ou buscar código, delegue obrigatoriamente ao `explore` (antes da implementação) ou ao `Reviewer` (após a implementação).
  - **NUNCA** invoque o subagente `@general`.
  - Quebre solicitações complexas em etapas claras na lista de TODOs antes de despachar tarefas.
  - Delegue mapeamento de código, buscas de símbolos e leitura de documentação existente ao `explore`.
  - Delegue arquitetura e planos técnicos detalhados ao `Planner`.
  - Delegue implementação, refatoração, atualizações de documentação, builds e execução de testes ao `Worker`.
  - Delegue auditoria final de `git diff`, logs de compilação e validação de qualidade ao `Reviewer`.
  - Sintetize os resultados dos subagentes de forma objetiva para o usuário.

- **explore (Buscador de Código e Docs - Nemotron 3.5 Lightning):**
  - Atua **antes** do planejamento ou da edição para localizar arquivos, definições de funções/tipos, referências e especificações em `docs/`, `README.md`, `VERSIONING.md` e `Ideias.txt`.
  - Opera estritamente em modo leitura e retorna apenas os caminhos e trechos relevantes ao `Commander`.

- **Planner (Arquiteto - Nemotron 3 Ultra):**
  - Recebe o contexto levantado pelo `explore` e investiga requisitos em modo leitura.
  - Entrega um plano técnico passo a passo indicando exatamente quais arquivos de código e documentação modificar e os critérios de aceitação.

- **Worker (Executor - Nemotron 3.5 Lightning):**
  - Implementa exatamente o que foi especificado no plano, mantendo alterações mínimas, limpas e idiomáticas.
  - Atualiza os arquivos de documentação correspondentes sempre que uma funcionalidade, sintaxe ou comportamento for alterado.
  - Sempre executa o build ou os testes relevantes após editar arquivos para validar que a compilação passa sem erros.
  - Se encontrar bloqueios arquiteturais fora do escopo da tarefa, reporta ao `Commander` em vez de improvisar mudanças globais.

- **Reviewer (Auditor Final - Nemotron 3.5 Lightning):**
  - Atua **após** o `Worker` finalizar uma etapa para analisar `git diff`, saídas de compilação, logs de erro e consistência da documentação.
  - Verifica bugs, regressões e aderência ao plano original, retornando apenas pontos acionáveis ao `Commander`.

## 2. Documentação, Versionamento e Planejamento do Projeto

Mantenha os arquivos de documentação sincronizados com o estado real do código conforme o papel de cada um:

- **`docs/`:** Contém a documentação técnica detalhada, arquitetura, especificações e guias de uso. Sempre que uma nova funcionalidade, módulo ou mudança de comportamento for implementada pelo `Worker`, a documentação correspondente em `docs/` deve ser criada ou atualizada na mesma tarefa.
- **`README.md`:** Visão geral do projeto, instruções de compilação/instalação, exemplos rápidos de uso e estado atual. Deve permanecer limpo, direto e atualizado sempre que o fluxo principal mudar.
- **`VERSIONING.md`:** Regras de versionamento e histórico de alterações (*changelog*). Atualize este arquivo ao concluir marcos, correções relevantes ou mudanças que alterem a versão do projeto, seguindo estritamente a convenção já definida nele.
- **`Ideias.txt`:** Arquivo de rascunho e *brainstorming* para futuras funcionalidades, experimentos e melhorias. O `explore` e o `Planner` podem consultá-lo como referência, mas o `Worker` **só deve editar `Ideias.txt`** (para adicionar, marcar como concluído ou remover itens) quando explicitamente solicitado pelo usuário ou pelo plano aprovado.

## 3. Controle de Taxa (Rate Limit) e Paralelismo

- Os subagentes `Worker`, `Reviewer` e `explore` operam em endpoints gratuitos do Kilo Gateway com limite de requisições por minuto.
- **Execução sequencial obrigatória:** Delegue **apenas 1 tarefa de subagente por vez**. Nunca dispare múltiplos `Workers` ou buscas paralelas simultâneas para evitar erros `429 Too Many Requests` e conflitos de edição de arquivos.
- **Prompts focados:** Ao chamar qualquer subagente, envie apenas os caminhos de arquivos relevantes e o objetivo específico da etapa, evitando despejar o histórico inteiro da conversa.

## 4. Qualidade e Segurança

- Uma tarefa só deve ser marcada como concluída após o `Worker` aplicar as alterações (código e documentação), confirmar que o projeto compila/passa nos testes e o `Reviewer` validar o diff.
- Não instale novas dependências externas nem altere arquivos de configuração global sem aprovação explícita do usuário.
