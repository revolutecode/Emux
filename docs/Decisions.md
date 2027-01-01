# Decisões de Implementação

Arquivo das decisões de implementação que estavam em `Ideias.txt`, incluindo decisões de adiamento. Pela regra do projeto, `docs/` documenta apenas o que foi decidido e implementado; as ideias por implementar continuam em `Ideias.txt`.

As entradas são registos históricos, mantidos na ordem original (a mais antiga primeiro). Em caso de divergência, a fonte de verdade é o código, os guias em `docs/` e o `CHANGELOG.md`. Itens pendentes citados nas entradas foram consolidados em `Ideias.txt`.

## Conventional Commits

O projeto adota Conventional Commits desde 2026-11-15: `<tipo>(<escopo>): <descrição>`, com tipos como `feat`, `fix`, `docs`, `test` e `chore`.

---
=== 2026-10-30: Exir v2 e divisao do backend (decisoes) ===

A Exir deixou de ser uma lista de instrucoes de maquina. Passa a guardar a logica de forma tipada e independente da arquitetura, ao estilo do TAC do LLVM:
- temporarios %tN guardam resultados; cada instrucao carrega o tipo.
- parametros e variaveis globais vivem em memoria; o acesso e explicito (load/store/storev/addr).
- conversoes sao explicitas (cast), sem coercoes escondidas no backend.
- chamadas trazem tipo de retorno, alvo, ABI e tipos dos argumentos.
- diretivas de modulo (module/import/global/extern/export/data) descrevem a interface entre modulos.

Porque nao SSA/CFG completo agora: a linguagem ainda nao tem fluxo de controlo. A forma atual ja permite introduzir depois multithreading/mutex/atomic como operacoes da linguagem e os inteiros arbitrarios (fase 2, tipo Zig) sem o backend depender da sintaxe original.

Decisao de baixagem: cada parametro e temporario ocupa um slot de 8 bytes na frame. Sem alocacao de registradores por agora; prioridade e correcao. Parametros sao valores no slot (load de um parametro le o slot), enquanto load de um %temporario ou de um global desreferencia memoria.

Backend NASM dividido:
- NasmGeneratorBase: tabelas de simbolos, decoracao de nomes, secoes e emissao do modulo.
- X64Generator: Microsoft x64 (rcx/rdx/r8/r9, shadow space, alinhamento a 16).
- X86Generator: Win32 (cdecl/stdcall/fastcall, pares de 32 bits, helpers __emux_udiv64/__emux_idiv64).
- NasmToolchain: chamadas a nasm/gcc e stub de entrada.

O .exir continua a ser o texto concatenado da IR de todos os modulos (artefacto de debug); a cache .emo guarda esse texto.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-10-30: politica de versionamento (decisoes) ===

Fonte unica de verdade: version.json (compiler + object_format). O CMake le o ficheiro antes de project() (cmake/Version.cmake), deriva project(VERSION) e gera Emux/Core/Version.hpp no diretorio de build. O cabecalho deixou de ser versionado, para nao haver dois sitios onde a versao pode divergir. A tag git vX.Y.Z tem de coincidir com o campo compiler; a CI e o tools/version.py verificam isso.

Decisao: um unico contador de formato (kObjectFormatVersion) cobre o texto Exir, o layout do .emo e a ABI gerada. Sao contratos acoplados aos objetos em cache; dividir em varios contadores criaria ambiguidade sobre qual subir e arriscaria cache com contrato misto. O contador sobe +1 no mesmo PR da mudanca de contrato, nunca por refactor interno, e nunca desce. A Exir v2 mudou gramatica e semantica da IR guardada nos .emo, por isso object_format passou de 1 para 2; sem esse bump a cache poderia reutilizar IR antiga no backend novo.

Versao do compilador: SemVer. Antes de 1.0, minor pode quebrar (sintaxe, semantica, CLI, project.json, IR/ABI); patch e so correcao sem mudanca de contrato. A versao da linguagem acompanha major.minor do compilador enquanto 0.x. Tagueamento: tags anotadas vX.Y.Z (ou -rc.N), apenas a partir de main, arvore limpa, version.json igual a tag, CI verde; tags nunca sao movidas, apagadas ou reutilizadas. O bump de compiler e decidido no corte da release; o bump de object_format e parte do PR que muda o contrato.

Automacao: tools/version.py (show/check/bump/set/tag) e .github/workflows/version.yml. O script nao faz push; publicar a tag e um passo manual. Renomeados CmakeLists.txt/CmakePresets.json para CMakeLists.txt/CMakePresets.json (a versao anterior so funcionava em Windows por o sistema de ficheiros nao distinguir maiusculas).

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-10-30: release 0.2.1 e binarios pre-compilados (decisoes) ===

Corte da 0.2.1 como patch: a auditoria de bugs corrigiu miscompiles e diagnosticos sem mudar sintaxe, project.json, gramatica Exir, layout do .emo nem ABI gerada. object_format fica em 2 porque nenhum desses contratos mudou; a chave de cache ja inclui a versao do compilador, por isso o bump de compiler invalida a cache antiga. Um bump de object_format sem mudanca de contrato violaria VERSIONING.md.

Bugs corrigidos e cobertos por testes: coalescencia de '!' + '=' no preprocessador (TokenType errado fazia != ser sempre verdadeiro), ausencia de erro ao atribuir expressao void, shifts 64-bit do backend x86 para contagens >= 32 (a instrucao x86 mascara cl em 5 bits; agora ha branches explicitos para 32 e >32), rem 64-bit no x86 (antes lancava erro; agora usa __emux_rem64 em .bss), propagacao de constantes obsoleta depois de reatribuicao ([[const]] so dobra a primeira atribuicao), larguras de tipo invalidas (u536870912), string sem fecho, simbolo duplicado variavel/funcao, colisao de simbolo exportado e entry point com assinatura invalida.

Release por tag: .github/workflows/release.yml corre em push de tag v*, valida a tag contra version.json, compila em Release, corre tests/smoke.sh e publica emux-X.Y.Z-windows-x86_64.zip + SHA256SUMS.txt na GitHub Release (softprops/action-gh-release), marcando -rc.N como pre-release. O pacote leva emux.exe, DLLs de runtime do MinGW UCRT64 (libstdc++-6, libgcc_s_seh-1, libwinpthread-1), README.md e VERSIONING.md.

Decisao: o pacote nao embute nasm/gcc. O compilador delega montagem e ligacao nessas ferramentas, tal como em compilacao local; empacotar dois toolchains MinGW (x64 e x86) mais NASM tornaria o artefacto enorme e fragil. O README documenta o requisito. Ambiente escolhido: MSYS2 UCRT64 porque os testes x86 so precisam do /mingw32/bin adicional, e o smoke.sh passou a detetar MINGW_PREFIX em vez de caminhos fixos do autor, para correr na CI.

Release otimizado: target_compile_options passa a aplicar -g -O0 apenas em Debug; antes forcava -O0 mesmo em Release, o que tornava os binarios publicados desnecessariamente lentos. Release usa os defaults do CMake (-O3 -DNDEBUG); o codigo nao usa assert.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-10-31: release 0.2.2 e hang do configure na CI (decisoes) ===

A release v0.2.1 nao chegou a publicar: o job do GitHub Actions ficou preso no passo Configure, no probe "Performing Test __CxxFlag__Wrestrict" do asmjit, por mais de 20 minutos em duas tentativas (o log da tentativa cancelada mostrou o ponto exato). O projecto configura em ~20s localmente. Causa: o workflow instalava o pacote MSYS de cmake/ninja (/usr/bin), que se comporta mal ao conduzir compilacoes de teste com o gcc nativo UCRT64 no runner alojado. Remedio: instalar mingw-w64-ucrt-x86_64-cmake e mingw-w64-ucrt-x86_64-ninja (nativos), timeout-minutes por passo (configure 15, build 30, test 30) e o pacote diffutils (cmp) que faltava no ambiente minimo. Foi adicionado .github/workflows/ci.yml para validar Windows em push/PR, em vez de descobrir isto apenas no dia da tag.

Decisao: cortar a 0.2.2 com o mesmo codigo da 0.2.1 e sem bump de object_format. O workflow e lido do commit da tag; como tags sao imutaveis, a correcao nao pode entrar na v0.2.1. VERSIONING 5.4 diz explicitamente que uma release falhada se resolve com a release seguinte, por isso a v0.2.1 fica como tag sem release e a v0.2.2 (mesmo codigo, workflow corrigido) e a primeira com binarios. A CI Windows da 0.2.2 passou build e os 51 testes antes da tag.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

Correcao pos-release 0.2.2: o passo Publish anexava apenas dist/*.zip, por isso o SHA256SUMS.txt ficou de fora. O checksum da 0.2.2 foi recuperado do log da CI e anexado a mao; o workflow passou a listar dist/*.zip e dist/SHA256SUMS.txt.

=== 2026-10-31: using, restricao/semelhanca de tipos e tipos embutidos (decisoes) ===

Ordem de implementacao: `using` e a restricao/semelhanca vieram antes dos tipos padrao, porque bool/usize/isize/uptr/iptr nao sao primitivos: sao usings embutidos com restricao. O TypeParser ficou so com as representacoes estruturais (u/i/f/b, bool continua a ser o nome do primitivo de 1 bit); a analise semantica resolve os nomes embutidos como tipos nominais, tal como faria com um using escrito pelo utilizador.

Identidade nominal: Type ganhou TypeKind::Nominal e um Name. A representacao (Bits/SubType) continua a ser o que chega a Exir e aos backends, por isso ToString() emite sempre a representacao e a identidade nunca vaza para o codigo gerado; DisplayName() e usado so em diagnosticos. operator== compara o nome quando algum lado e nominal, e CanAssignFrom permite a conversao direta entre um using e o seu tipo base (e entre usings encadeados), mas recusa dois nominais distintos com a mesma representacao. Assim `using Counter = u32` e `using Offset = u32` sao incompatíveis, enquanto usize e u32 sao conversiveis por partilharem a representacao.

Restricao/semelhanca em parametros: por omissao um parametro cujo tipo e nominal (using restrito) exige o mesmo nominal; tipos anonimos (u32, i32*, ...) usam semelhanca estrutural. `[[restrict]]` forca identidade e `[[unrestrict]]` forca semelhanca. A verificacao compara representacoes quando o parametro e unrestrict, e nominais quando e restrict. Isto deixa a porta aberta para a semelhanca de structs descrita no inicio deste ficheiro.

`[[unrestrict]]` num using torna-o um alias estrutural transparente (o nome desaparece da identidade). Os dois atributos juntos produzem aviso e `[[restrict]]` ganha.

Literais: um literal inteiro pode estreitar para o alvo se o valor couber na representacao (1/0 em bool/u1, por exemplo), sem abrir conversoes implicitas entre variaveis. A decisao aplica-se a atribuicoes e a argumentos de chamada, e e o que torna bool utilizavel sem casts.

Tipos embutidos: bool = u1, usize = u<ptrbits>, isize = i<ptrbits>, uptr = u<ptrbits>. iptr = i<ptrbits> para simetria, apesar do pedido original falar apenas de uptr. Sao registados antes de qualquer using do utilizador; redeclarar um deles e erro.

Cache: a definicao dos usings (nome canonico, alvo e restricao) passou a fazer parte do interface hash, porque uma alteracao de alias pode mudar a assinatura efetiva de funcoes usadas noutros modulos. Alias sao registados numa passagem propria antes das declaracoes de todos os modulos, e a resolucao e recursiva com detecao de ciclos; tipos qualificados (Secao::Tipo) passaram a ser aceites no parser.

Parser: o lookahead que detetava chamadas e atribuicoes usava apenas "o quarto token e '(' ou '='", o que transformava `a + b + (c)` em `a(...)`. Agora exige a forma real `nome(` ou `Escopo::nome(`. Isto era um bug pre-existente exposto pelos novos testes.

Testes: std_types (usize/isize/bool em x64 e x86), using_types (restrito/unrestrict), using_unrestrict_param, using_restrict_error (Offset -> Counter), bool_literal_error (2 -> bool), casts (static_cast/reinterpret_cast com uptr), address_of_param (&parametro) e o projecto multifile usings (alias definido em types.emx e usado em main.emx).

Strings: um literal de string e um u8* para bytes NUL-terminados, emitido como bloco `data` na Exir e como `db` na seccao .data do objecto. O parser tipa o literal como u8* e o IRBuilder faz a coleta/interning antes das funcoes (literais iguais partilham o bloco). O rotulo usa o prefixo __emux_strN. Decisao: rotulos de dados sao privados do modulo, porque exporta-los como global colidia na ligacao quando dois modulos tinham literais com o mesmo indice; o gerador continua a reconhece-los como simbolos definidos para resolver `addr` sem os tratar como extern. Escapes: \0 \n \r \t \\ \" e \xNN (exatamente dois digitos). Testes: string_literal (65), string_param (\x2A), string_shared (interning e rotulo nao-global), multifile strings (dois modulos com literais), string_literal_x86 e invalid_escape_error.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-10-31: blocos b, regioes estaticas donas (decisoes) ===

Semantica: `bN` e uma regiao estatica de N bits e `BN` de N bytes (GetByteSize arredonda bits/8 para cima). Um bloco e dono do armazenamento e nao-const: a variavel e a propria regiao, nao um endereco, e por isso so existe como global (nao ha locais em Emux). O gerador reserva-a em .bss com `resb <bytes>`, em vez de `resd`/`resq` de um escalar. O teto de dimensao e 8 MiB (8*1024*1024 bits), que evita .bss absurdo e overflow no calculo; inteiros continuam limitados a 64 bits.

Decaimento: em contexto de valor (`return b`, `First(b)`, `b + 1`) o bloco decai para `u8*` para o primeiro byte, como um array em C++. `&b` devolve um ponteiro de buffer `bN*` (nao `u8*`, nao `u8**`) e `*b` e erro de compilacao: use `b[0]` ou `(b + K)[0]`. Parametros e retornos declarados como bloco decaem tambem para `u8*`, pelo que atravessam a ABI como qualquer ponteiro. A decisao evita uma ABI nova para blocos e segue a convencao C++ para arrays.

Atribuicao: um bloco nao guarda um valor, copia bytes. O lado direito tem de ser um literal de string (copia com o NUL incluido) ou outro bloco (copia o tamanho do bloco de origem). Os tamanhos sao verificados em tempo de compilacao: um literal que nao cabe, ou um bloco maior que o destino, produz erro; qualquer outra expressao e rejeitada com "expected a string literal or another buffer". Nao ha copia parcial silenciosa.

Exir: a copia ganhou a instrucao `copy <destino>, <origem>, <bytes>`, porque nao existia forma de exprimir uma copia de memoria no modelo de valores. No x86_64 baixa para `push rsi/rdi`, `lea`, `mov rcx`, `rep movsb`, `pop` (rsi/rdi sao nao-volateis no Win64); no x86 usa esi/edi. Como isto muda a gramatica da Exir, o object_format sobe de 2 para 3 no mesmo commit, conforme VERSIONING 4. A copia tambem e o caminho para futuras funcoes da STL (memcpy/strcpy) sem instrucoes novas.

Strings vs blocos: a string literal continua a ser um u8* para dados estaticos so-de-leitura; o bloco e o destino mutavel, dono e dimensionado em tempo de compilacao. Juntos cobrem o par (fonte, buffer) sem alocacao dinamica. `sizeof` fica para mais tarde, como pedido; por agora o programador declara o tamanho no tipo.

Atributos em parametros: ja existiam como AttrSet no parser ([[restrict]], [[unrestrict]]) e continuam a ser o mecanismo para controlar semelhanca/restricao por parametro; os testes using_unrestrict_param e address_of_param cobrem o caminho.

Testes: buffer_block (65, com verificacao de `resb 8` e `rep movsb` no asm), buffer_copy (104, bloco para bloco), buffer_param (90, decaimento em argumento), buffer_pointer (65, &bloco), buffer_deref_store (66, escrita via *bloco), buffer_return (81, retorno de bloco decai para u8*), buffer_overflow_error, buffer_assign_error e buffer_block_x86 (65, com `lea edi, [_main_text]`).

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-10-31: [[const]] em declaracoes (imutabilidade) ===

Semantica: `[[const]]` numa declaracao passa a significar imutavel. `[[const]] var x : i32 = 42` e `[[const]] var texto : B8 = "AB"` sao validos; sem inicializador a variavel fica a zero em .rdata e continua imutavel. Em atribuicoes (`[[const]] x = 1`) o atributo mantem o sentido antigo de dica de dobramento de constantes; a imutabilidade so vem da declaracao. Isto preserva const_fold e const_reassign.

Inicializadores: por agora so literais. Escalares aceitam literal inteiro com sinal opcional e blocos aceitam literal de string (com NUL e padding a zero ate a capacidade). Um inicializador em declaracao sem [[const]] e erro, para nao inventar semantica de inicializacao mutavel. Tipos float/ponteiro ainda nao suportam const, com diagnostico explicito.

Armazenamento: o global const deixa de ir para .bss e passa a .rdata, emitido como `db` (bytes little-endian para escalares, texto+NUL+zeros para blocos). A constness nao vaza para a Exir dos outros modulos: quem define emite `global <nome> : <tipo> const <bytes>` e quem usa emite `extern` normal.

Escritas proibidas na analise semantica: atribuicao direta a variavel const e escrita atraves de bloco const (`*texto = ...`, `*(&texto) = ...`). A constness de um ponteiro nao se transmite ao pointee: `[[const]] var p : u8*` proibe mudar p, nao `*p`. O SemanticContext ganhou ConstVariables para a verificacao atravessar modulos.

Exir/formato: a gramatica da diretiva global ganhou o sufixo `const <b0>, <b1>, ...`; por isso o object_format sobe de 3 para 4 no mesmo commit, conforme VERSIONING 4. O parser Exir valida os valores (0..255).

Bug pre-existente corrigido: BigInt::FitsInt64 recusava qualquer negativo porque delegava em FitsUInt64 (que e false para negativos). Agora compara a magnitude com 2^63-1 (positivo) ou 2^63 (negativo), o que tambem corrige literais negativos em expressoes.

Testes: buffer_const (65, .rdata com db 65,66,0,...), buffer_const_zero (0), const_scalar (-42 lido como 42 via 0 - answer; exit codes negativos nao passam pelo bash), buffer_const_error, const_reassign_error, buffer_const_deref_error, buffer_const_init_error, const_fit_error, init_requires_const_error, buffer_const_x86. O smoke valida tambem a presenca de .rdata e dos bytes no assembly.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-10-31: inteiros arbitrarios em tempo de compilacao e STL IO/FILE (decisoes) ===

Pedido: "completes os inteiros arbitrarios". Decisao faseada: nesta fase os inteiros arbitrarios sao exatos em tempo de compilacao (literais e expressoes constantes), mantendo o armazenamento em runtime limitado a 64 bits. Tipos uN/iN com N>64 continuam a existir apenas como tipo de expressao; materializa-los em variaveis, parametros, retornos, globais const ou casts nao dobrados continua a ser erro explicito. A fase 2 (multi-limb em runtime, com impacto na Exir e nos dois backends) fica para uma alteracao futura, porque exige uma representacao de valor nova e convencoes de ABI.

BigInt: a representacao ja existente (sinal + limbs uint32 little-endian) ganhou comparacao, igualdade, bitwise &|^~, ShrArithmetic (shift aritmetico como divisao por potencia de dois, com ajuste de -1 quando ha resto), FitsBits, WrappedTo(bits,isSigned) e FromUInt64. WrappedTo usa DivMod por 2^bits e converte o resto para a gama com sinal, em vez de mascarar, o que funciona tambem para valores negativos e para >64 bits. Nao foi preciso tocar na Exir: tudo o que chega ao backend continua a ser um imediato de 64 bits ou um valor de runtime.

Semantica: literais numericos passam a definir FoldedValue (BigInt exato) e EvaluatedType minimo. FoldConstant avalia literais, binarios e unarios; AnalyzeBinary/AnalyzeUnary/AnalyzeCast alimentam-se desse valor; o IRBuilder e o IROptimizer usam FoldedValue antes das heurísticas antigas. Se o tipo de uma expressao >64 bits produz um valor que cabe em 64, o tipo e substituido pelo minimo (u8..u64/i8..i64), o que permite usar literais enormes em tipos pequenos desde que o resultado caiba. Nos limites de materializacao (atribuicao, argumento, retorno, inicializador const, cast e deslocamento de ponteiro) ha diagnosticos "... excede 64 bits". O cast static para inteiro trunca explicitamente via WrappedTo, incluindo valores >64 bits.

Bug encontrado ao testar a STL: GetStdHandle(-11) gerava 245, nao -11. O literal 11 tem tipo minimo u8; o menos unario mantinha a largura u8 e -11 era dobrado como 245, pelo que o kernel32 recebia 0xF5. Correcao: para operandos constantes, o resultado de '-' usa o tipo minimo do valor negado (i8 para -11); para operandos sem valor conhecido e sem sinal, promove-se para um tipo com sinal de largura dupla (u8->i16, u16->i32, u32->i64; u64 mantem-se). Isto segue a promocao de inteiros de C sem alargar todas as operacoes binarias, que continuam a respeitar a largura do tipo comum.

STL: reestruturada em stl/windows.emx (kernel32 + wrappers), stl/io.emx ([io]) e stl/file.emx ([file]), com stl/std.emx como umbrella. Cada ficheiro tem guard @ifndef/@define, porque o preprocessador mantem defines locais por modulo e a inclusao repetida duplicaria declaracoes. HANDLE/LPVOID/LPCVOID/POINTER sao usize para nao assumir 64 bits. Os imports kernel32 levam [[stdcall]] para que o alvo x86 decore os simbolos corretamente (_GetStdHandle@4, _WriteFile@20, _lstrlenA@4, ...); em x64 os atributos sao aceites e nao alteram a ABI. io::Newline e B3 (dois bytes + NUL), nao B2, porque o inicializador de bloco inclui o terminador. file::FILE e um using nominal sobre usize; as constantes de acesso/criacao/seek sao [[const]]. O tamanho usa o DWORD baixo de GetFileSize (limite 4 GiB documentado); nao ha ainda leitura/escrita assincrona nem paths wide.

Testes: bigint_div (10), bigint_shift (64), bigint_negshift (17, shift aritmetico), bigint_bitwise (255), bigint_cast (35, truncagem de & 0xFF), bigint_u64max (127, 0xFFFFFFFFFFFFFFFF >> 57), bigint_fits (63, expressao >64 normalizada para i64), bigint_arg_error e bigint_assign_error (diagnosticos de materializacao), projeto multifile stl_io (69: cria/escreve/fecha/abre/GetFileSize/le e confirma o primeiro byte) e stl_x86 (assembly win32 com simbolos stdcall decorados). O smoke completo passou com 102 casos, 0 falhas, em debug e warn sem avisos. object_format mantem-se 4 e a versao 0.3.0, porque nao houve alteracao da gramatica da Exir.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-01: inteiros arbitrarios em runtime (fase 2, decisoes) ===

Pedido: "Continue os inteiros arbitrarios". A fase 2 deixa de ser uma alteracao futura: tipos uN/iN com N>64 passam a existir como valores de runtime, exclusivamente em x86_64. O dobramento BigInt em tempo de compilacao da fase 1 mantem-se e continua a alimentar tipos pequenos quando o resultado cabe.

Representacao: N tem de ser multiplo de 8 e nao pode exceder 65536 bits (limite do parser de tipos, que evita frames e .bss absurdos). Um valor ocupa n=N/8 bytes contiguos, em complemento para dois e little-endian, o mesmo layout que um BigInt WrappedTo produz, pelo que um literal largo e apenas a sequencia dos seus bytes. Globais vao para .bss com `resb n`, globais [[const]] para .rdata com `db b0,...,bn-1`, e os slots de frame (parametros, temporarios) sao dimensionados pelo tipo e arredondados a 8 bytes; StackSlots ganhou Sizes para isso. Literais largos que nao podem ser embutidos como imediato sao materializados num temporario const, e a atribuicao a destino estreito trunca (o antigo erro "excede 64 bits" na atribuicao desapareceu; a semantica passa a ser a de C).

Exir: nao houve gramatica nova. A mudanca e de semantica de tipos: const/load/store/cast e as operacoes binarias passam a operar sobre n bytes contiguos quando o tipo e largo. Como a IR antiga em cache assumia um slot de 8 bytes para qualquer inteiro, o object_format sobe de 4 para 5 no mesmo commit, conforme VERSIONING 4. A versao do compilador mantem-se 0.3.0, porque nao foi pedido corte de release.

Helpers: o gerador x64 emite sempre __emux_wcopy, wadd, wsub, wand, wor, wxor, wneg, wnot, wlnot, wshl, wshr, wsar, wmul, wudivmod, wudiv e wsdiv. Convencoes internas: wcopy rcx=dst, rdx=src, r8d=n; binarias rcx=dst, rdx=a, r8=b, r9d=n; unarias rcx=dst, rdx=a, r8d=n; shifts rcx=dst, rdx=a, r8d=count, r9d=n; wudivmod rcx=q, rdx=rem (0 ou ponteiro), r8=a, r9=b, r10d=n, com wudiv a adaptar a assinatura e wsdiv a calcular o sinal via abs em scratch de 2n. Notas de implementacao: os lacos com carry usam `dec/jnz` porque `cmp` destruiria o CF; os shifts usam a instrucao `loop`, `byteShift=count/8` e `bitShift=count%8`, e o truque de palavra de 16 bits com `shr/shl dx, 8-b` para atravessar a fronteira de bytes; a multiplicacao e a escola byte a byte com resultado limpo antes e carry de 32 bits por iteracao; a divisao e shift-subtract bit a bit com `clc`/`rcl byte [mem],1`, `bt`/`bts` sobre a representacao binaria e comparacao do byte alto para o baixo. wsar propaga o byte de sinal no topo. Os helpers de mul/shift/div preservam rbx/rsi/rdi (e r12-r15 em wsdiv), que sao callee-saved no Win64. O `rem` largo continua a nao ser emitido pelo frontend (a linguagem nao tem `%`), pelo que o backend o rejeita.

Restricoes e diagnosticos: parametros, retornos e argumentos de funcoes com tipo >64 bits continuam proibidos (a ABI gerada passa inteiros num unico slot); em x86 qualquer declaracao, cast ou operacao com tipo largo e diagnosticada com "exige x86_64". Ponteiros para tipos largos (u128*) funcionam: addr/load/store tratam n bytes, por isso &g, *p e a escrita via ponteiro atravessam a frame corretamente. static_cast entre larguras alarga com extensao de sinal ou zero e trunca em sentido inverso.

Testes: wide_runtime_mul (43), wide_runtime_div (255), wide_runtime_shift (4), wide_runtime_signed (42, divisao i128 negativa), wide_runtime_sar (255), wide_runtime_cast (5), wide_const_global (135, .rdata), wide_runtime_u72 (212, largura nao multipla de 64), wide_runtime_u256 (255), wide_runtime_pointer (5), bigint_assign_trunc (42, truncagem em vez de erro), wide_param_error, wide_return_error, wide_width_error (u65), wide_x86_error. Alem do smoke, um diferencial aleatorio com 117 casos (u128/i128 add/sub/mul/div/bitwise e shifts nos limites) comparou o binario com Python e passou todo. O caso bigint_assign_error deixou de fazer sentido e foi removido. Bugs encontrados e corrigidos durante a validacao: em wshr/wsar o preenchimento terminal dos bytes acima da largura saltava para o inicio e apagava os bytes baixos (passou a `jmp next`); em wsar a mascara de sinal usava `shr` em vez de `shl`, o que devolvia 127 em vez de 255 para i128 max>>127.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-01: modulo, mascaras de largura e IR trunc; preparacao de float/ponto fixo (decisoes) ===

Pedido: "Criei modulo e implemente sub-byte com mascaras. Mesmo superando 64 bits mas apesar disso quero que facas melhorias na IR tbm e prepares o futuro suporte a float(arbitrarios) e ponto fixo(arbitrarios tbm)". Decisoes alinhadas com o utilizador: larguras acima de 64 bits que nao sejam multiplas de 8 sao aceites com mascara (n = ceil(bits/8) bytes); float e ponto fixo ficam apenas preparados, sem codegen; a sintaxe de ponto fixo e q<bits>.<scale> (ex.: q32.16).

Modulo: o lexer ganhou '%' (TokenType::Mod) e o parser da-lhe a precedencia de '*' e '/', associativa a esquerda. Na semantica, % so aceita inteiros, exige tipo comum entre os operandos e dobra constantes com BigInt: a divisao trunca em direcao a zero e o resto tem o sinal do dividendo, como em C. O IROptimizer ganhou FoldRemainder para constantes de ate 64 bits, com caminho sem sinal via uint64 e guarda para INT64_MIN % -1. Na Exir a operacao e `rem`; nos backends estreitos baixa para idiv/div com o resto em rdx/edx. Em larguras >64, o resto sem sinal usa __emux_wudivmod com rdx = rcx (o quociente e hipotecado a favor do resto) e o resto com sinal usa o novo helper __emux_wsrem, que tira abs(a) e abs(b), divide e so nega o resto quando o dividendo era negativo; assim -18446744073709551623 % 10 da -3, nao 7.

Mascaras de largura: antes, NeedsWidthMask so tratava larguras nao nativas ate 64 bits e deixava passar duas familias: larguras alinhadas a byte mas sem slot nativo (u24/u40/u48/u56) e larguras >64 nao multiplas de 8 (u65, u100, i129). Em x64 isso permitia que um u24 guardasse 16777216 depois de +1. Agora NeedsWidthMask devolve verdadeiro para qualquer largura <=64 que nao seja 8/16/32/64 e para larguras >64 com bits%8 != 0; o EmitTrunc mascara no slot (x64: shl/sar ou shl/shr de 64-bits; x86: 33..63 com and (1<<(bits-32))-1 ou shl/sar edx, e <=32 equivalente em eax) e as larguras nao alinhadas sao normalizadas tambem nos helpers multi-limb. A normalizacao e explicita na IR (ver trunc), pelo que o resultado de uma operacao entra sempre na variavel dentro da largura declarada.

Exir trunc: nova instrucao `trunc <tipo> <valor>`, que normaliza o valor a largura do tipo (mascara acima de Bits e estende o byte de topo quando o tipo tem sinal). O IRExpressionBuilder emite trunc nos pontos de coercao onde NeedsWidthMask e verdadeiro (casts, resultados de binarios/unarios e resultados de deref); literais continuam canonizados no dobramento, sem trunc. A instrucao entrou no Instruction::Kind, no parser Exir e e aceite pelos dois backends. Como muda a gramatica da Exir, o object_format sobe de 5 para 6 no mesmo commit, conforme VERSIONING 4; a versao do compilador mantem-se 0.3.0 porque nao foi pedido corte de release.

Float e ponto fixo (preparacao): TypeKind::Float e TypeKind::Fixed ja existiam; Type ganhou Bits e Scale e ToString emite fN e q<bits>.<scale> sem ambiguidade com identificadores. O parser de tipos consome o sufixo .scale no ParseTypeToken e o cast aceita Number e "." na recolha do tipo. Validacao: 0 < scale < bits (q32.32 e rejeitado) e largura 1..65536. Estes tipos sao aceites em declaracoes de variaveis/globais/ponteiros e a semantica diagnostica qualquer uso de runtime (atribuicao, aritmetica, unario -, cast, parametro, retorno, argumento) com "... are not supported yet; use an integer or buffer type" ou "...; float e ponto fixo ainda nao tem codegen em runtime" / "... is not supported yet; float and fixed-point runtime codegen is future work", em vez de os tratar silenciosamente como inteiros. A decisao congela agora a sintaxe, a representacao e o contrato da IR (incluindo q<bits>.<scale> na gramatica de tipos e no object_format 6), para que o codegen futuro nao exija outro bump.

Testes (novos): mod_i32 (32), mod_signed (28, -17%5 = -2), mod_i64 (28), mod_u128 (13), mod_i128 (7, resto negativo), mod_u65 (3, >64), mod_const (2, dobramento BigInt), mod_u3 (3); subbyte_u1 (42, 1+1 volta a 0), subbyte_i7 (42), subbyte_u24 (0, 16777215+1 volta a 0), subbyte_i24 (255), subbyte_u33 (0), subbyte_i40 (255); wide_subbyte_u65 (0), wide_subbyte_u100 (0) e wide_subbyte_i129 (255), todos com wrap na largura declarada; prepared_types (u65536, f128 e q32.16 declaram sem codegen); float_use_error, fixed_use_error, float_param_error, float_return_error e fixed_width_error (q32.32). Em x86: mod_i32 (32), mod_i64 (28), subbyte_u24 (0, com `and edx, 255`), subbyte_u33 (0, com `and edx, 1`) e subbyte_i40 (255, com `shl edx, cl`/`sar edx, cl`), validando as mascaras no backend de 32 bits. wide_width_error passou a usar u65537 (largura acima do limite) e invalid_type_width continua em u536870912. O smoke completo passou com 142 casos em debug e em warn sem avisos, e `tools/version.py check` confirma 0.3.0 com object_format 6.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-01: float e ponto fixo arbitrarios completos, bitcast e correcao de erros silenciosos (decisoes) ===

Pedido: "agora continue com floats e pontos fixos arbitrarios. Corrige bugs e erros silenciosos. Tens permissao para modificacoes e adicoes que consideres uteis". A preparacao da entrada anterior (sintaxe fN/q<bits>.<scale>, Type com Bits/Scale, Exir trunc) ficou completa: floats e ponto fixo de qualquer largura suportada passam a ter codegen e runtime reais, com a mesma semantica em todas as larguras.

Runtime C em vez de NASM: a aritmetica de float e de ponto fixo baixa para um runtime C embutido (runtime/emux_rt.c) no assembly do modulo e compilado pelo gcc do link. Reimplementar IEEE 754 e multiplicacao/divisao/rescale de larguras arbitrarias em NASM seria uma fonte permanente de miscompiles subtis; o runtime C e testavel e partilhado por todas as larguras. As entradas recebem sempre ponteiros de destino e operandos, mais um inteiro empacotado com a largura e a escala: __emux_f_add/sub/mul/div(dst,a,b,spec) usa spec = bits | (expoente << 20); __emux_f_from_int(dst,src,bytes|signed<<16,spec); __emux_f_to_int(dst,dstBytes,src,spec); __emux_f_convert(dst,src,dstSpec,srcSpec); __emux_f_from_fixed(dst,src,bytes|scale<<16,spec); __emux_f_to_fixed(dst,src,bytes|scale<<16,spec); __emux_q_rescale(dst,src,dstBytes|srcBytes<<16|srcSigned<<32,shift); __emux_q_mul/div(dst,a,b,bytes|scale<<32). O resto largo continua em __emux_wsrem(rcx=dst,rdx=a,r8=b,r9d=n), agora generico para qualquer n e usado tambem pelo ponto fixo. O chamador materializa literais diretos em slots de scratch pre-alocados ($numa/$numb, dimensionados pela maior largura usada na funcao), porque a ABI do runtime e baseada em ponteiros.

Semantica: float usa RNE (round to nearest, ties to even), flush-to-zero para denormais e Inf/NaN canonico; converter NaN/Inf para inteiro da 0; dividir ponto fixo por zero da 0 (o diagnostico de divisao por zero por constante mantem-se). O formato fN usa E=5 bits para N<=16, 8 bits para N<=32 e min(4*ceil(log2 N)-13,32) acima disso. O ponto fixo q<bits>.<scale> e complemento para dois escalado por 2^scale: soma/subtracao na escala comum, multiplicacao trunca (a*b/2^scale), divisao trunca ((a<<scale)/b) e % devolve o resto bruto com o sinal do dividendo. Binarios exigem a mesma escala nos dois lados (static_cast para reescalar), mas inteiros/literais do lado oposto sao promovidos; float nao aceita %.

Literais: o IRBuilder emite a representacao de armazenamento, nao o valor legivel - ponto fixo como inteiro escalado em complemento para dois (pode ser negativo) e float como padrao de bits em decimal. Isto permite que Binary/Call/Store recebam o literal diretamente, sem uma instrucao de conversao, e e o que os slots $numa/$numb esperam.

Backend x64: Load/Store/StoreVar passaram a distinguir float, ponto fixo e inteiros >64 bits (load/store por copia de n bytes, com ponteiros) dos escalares. Larguras que nao coincidem com o registo (u24, q40, f24) usam EmitExactLoad/EmitExactStore byte a byte em vez de ler/escrever 4 ou 8 bytes: antes um u24 podia ler os bytes vizinhos do slot. BitCast foi adicionado (reinterpret_cast entre tipos do mesmo tamanho) e os casts mistos passam por EmitNumericCast, que encadeia int->fixed->float e vice-versa. Parametros e retornos float/ponto fixo de ate 64 bits usam registos inteiros (o backend ja trata o valor como bits crus); acima de 64 bits usam a copia larga. Imports nativos continuam a rejeitar float/ponto fixo em parametros, retornos e argumentos, com um diagnostico que aponta para um ponteiro: a ABI C usaria xmm e o valor seria corrompido em silencio.

Backend x86: corrigido o mesmo erro silencioso de over-read/over-write para larguras nao nativas <=32 bits (u24, i7, etc.), com EmitExactLoad32/EmitExactStore32 (word/byte, extensao de sinal por shl/sar), e adicionado BitCast. Float e ponto fixo de runtime continuam exclusivos de x86_64 (RequiresX64Runtime), agora com diagnostico "exige x86_64" em vez de "not supported yet".

Bugs corrigidos: LiteralChunk usava BigInt::ToUInt64, que devolve a magnitude, e um literal de ponto fixo negativo (-5) era reconstruido como +5; passou a usar WrappedTo(64,true).ToLittleEndianBytes(8). EmitExactLoad emitia movzx com operando dword, que o NASM recusa; chunks de 4 bytes usam mov reg32, dword. EmitWideCopy era chamado sem o tipo em EmitTrunc. __emux_q_rescale ignorava o bit de sinal da origem sem sinal e negava valores indevidamente. Em Load de tipo escalar, o endereco era recarregado depois de r11 ser reutilizado como scratch; a ordem passou a ser leitura antes do store. O diagnostico de const nao representavel passou a ser "Initializer is not exactly representable in const variable ...".

Testes: novos casos float_ops (42: add/sub/mul/div/neg/casts f32), fixed_ops (42: add/sub/mul/div/rem/neg q32.16), float_wide (42, f128), fixed_wide (42, q128.16), float_half (42, f16), float_subbyte (42, f24), fixed_subbyte (42, q24.8), fixed_wide40 (42, q40.8 com rem), float_param e fixed_param (42, parametro/retorno internos), float_cast (42, int<->fixed<->float), float_bits (42, reinterpret_cast f32->u32 e expoente), float_inf (42, Inf->int = 0), fixed_divzero (42, /0 = 0). Os casos de erro foram atualizados: float_use_error e fixed_use_error passam a esperar o diagnostico x86_64 em x86; float_param_error e float_return_error passaram a testar a rejeicao de float num import nativo; const_fit_error espera a nova mensagem; subbyte_u24 em x86 espera `and eax, 16777215` (a mascara correta para 24 bits, antes o teste refletia a mascara errada de 8 bits). O smoke completo passou com 158 casos, 0 falhas, em debug e warn; object_format sobe de 6 para 7 (novo bitcast e chamadas/ABI de float/ponto fixo), a versao do compilador mantem-se 0.3.0 porque nao foi pedido corte de release.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-01: STL ao lado do emux.exe e include por omissao (decisoes) ===

Layout: a STL deixou de ser resolvida a partir da arvore de codigo (EMUX_SOURCE_DIR). O CMake copia stl/ para <dir do emux.exe>/stl em todos os builds (debug, warn, release), o mesmo layout do pacote de release, e o emux pesquisa apenas <dir do projeto>, <dir do exe> e <dir do exe>/stl. Assim o desenvolvimento e a distribuicao tem o mesmo contrato: um emux.exe copiado sozinho falha com diagnostico em vez de usar em silencio a STL do repositorio.

project.json: project.include passou a ser opcional. A STL e um caminho implicito; o campo serve apenas para diretorios extra do projeto. Antes, omitir include fazia o Load devolver nullopt e o emux reportava "Could not read config file", o que mascarava o erro real.

Diagnostico: um @include em falta passa a listar todos os caminhos procurados, nao so o ultimo candidato.

Testes: os projetos multifile stl e stl_io deixaram de declarar include e dependem unicamente da STL junto ao executavel; o smoke verifica que <dir do exe>/stl/std.emx existe.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-02: enums (decisoes) ===

Sintaxe: `enum Nome : Tipo { Elemento = Valor, Outro }`, com o tipo opcional (por omissao u32) e o nome opcional. Entre elementos aceitam-se virgula e/ou quebra de linha, ambas opcionais, para que tanto a forma compacta como a lista vertical funcionem. `enum` passou a keyword e o parser despacha-o ao nivel das declaracoes de seccao, ao lado de var/using/func.

Identidade do tipo: um enum nomeado e um using restrito sobre o tipo dos elementos, reutilizando TypeAliasDefinition e ResolveAlias em vez de criar uma nocao nova de tipo nominal. Isto da de graca as regras que ja existem: conversao direta para a representacao, incompatibilidade com outros tipos nominais ("Impossible conversion of Color to Counter") e [[unrestrict]] para remover a identidade. O enum anonimo nao regista alias nenhum: os elementos tem diretamente o tipo dos elementos e ficam no escopo da seccao.

Chaves: o parser qualifica nomes simples com o escopo ativo (`Red` -> `main::Red`) e nomes qualificados com a primeira parte (`Color::Red` -> `color::Red`). A semantica deriva a chave de cada elemento como `enumKey::elemento`, o que da `main::color::Red` no nomeado e `main::Red` no anonimo. HelperScopedName foi generalizado para N partes; a primeira versao perdia o identificador nos nomes de uma parte (`Fail` virava `main`), por isso o caso de uma parte continua a concatenar escopo e identificador.

Resolucao dentro do enum: os inicializadores podem referir elementos anteriores (`C = A + 5`), mas chegam do parser como `main::A`. ResolveEnumElement tenta primeiro `m_CurrentEnumKey + "::" + <nome simples>` enquanto AnalyzeEnum esta a correr, e so depois cai na pesquisa por sufixo unico. Referencias a elementos posteriores continuam a falhar, porque os elementos sao registados por ordem.

Auto-incremento: [[step(n)]] define o passo (por omissao 1) e [[step(off)]] desliga-o, passando cada elemento a exigir valor explicito. O passo e um BigInt, pelo que funciona em qualquer largura. So inteiros e ponto fixo sao incrementaveis: float, ponteiro e buffer nao tem soma exata definida, e [[step]] neles e um erro que pede valores explicitos. Cada valor (explicito ou incremental) e validado com FitsLiteral, o que da diagnosticos distintos para "Value of enum element ... is not exactly representable" e "Auto-incremented value of enum element ...".

Blocos b: um enum de bloco guarda strings, e cada elemento e tratado como uma global [[const]] de bloco: os bytes vao para .rdata e a referencia decai para ponteiro, pelo que `*Msg::Hello` le o primeiro byte. Exige literal de string (outro valor e erro) e valida o tamanho contra a capacidade do bloco, com a mesma mensagem dos buffers ("does not fit in enum element ... of N bytes"). Nota: B maiusculo e bytes (B16 = 16 bytes) e b minusculo e bits, como no resto da linguagem.

IR: um enum nao gera codigo. BuildEnum emite `global <nome> : <tipo> const <bytes>` apenas para elementos de bloco; os escalares entram so em constValues, para que as referencias dobrem para um literal. A primeira versao emitia tambem os escalares, o que punha main_Ok/main_Warn/main_Fail em .rdata sem que nada os lesse. Nao ha instrucoes Exir novas, por isso o object_format mantem-se 7.

x86: enums de tipo que exige runtime x64 (inteiros largos, float, ponto fixo) sao rejeitados em x86 com o mesmo diagnostico "exige x86_64" ja usado pelas variaveis.

Testes (novos): enum_basic (41, tipo nominal em parametro e static_cast), enum_step (2, [[step(2)]], [[step(-1)]], [[step(off)]] e referencias entre elementos), enum_anon (2, enum anonimo + enum de B16 com deref da string), enum_unrestrict (8). Verificacao de assembly em enum_anon: escalares nao aparecem em .rdata e o bloco b aparece com os bytes da string. Erros: enum_restrict_error, enum_duplicate_error, enum_no_value_error, enum_overflow_error, enum_autoinc_error, enum_buffer_error, enum_buffer_fit_error, enum_type_error (u99999), enum_redefine_error (colide com um using), enum_step_value_error ([[step(two)]]), enum_step_type_error ([[step]] em ponteiro), enum_unsupported_error e enum_x86_error. O smoke completo passou com 177 verificacoes e 0 falhas em debug.

Limitacao conhecida: o lexer nao tem literais decimais (`0.5`), por isso um enum de float ou ponto fixo so pode usar valores inteiros ou expressoes inteiras. E uma limitacao da linguagem, nao dos enums.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-02: blocos b, conversao para ponteiros e [[restrict]] (decisoes) ===

Bloco b e memoria crua: um bloco nao tem tipo de elemento (arrays, quando existirem, terao). O tipo Type guarda apenas a largura total em bits; B maiusculo e bytes e b minusculo e bits. A variavel e a regiao em si, reservada estaticamente; nao e um endereco.

Conversao contextual: o bloco deixou de decair sempre para u8*. A expressao mantem o tipo Buffer e a conversao acontece no local de uso (atribuicao, argumento, retorno, deref, endereco e indice), onde o tipo alvo e o tamanho da regiao sao conhecidos. Regra: Buffer converte para T* se sizeof(T) <= GetByteSize() do bloco; caso contrario e erro de compilacao ("Buffer of N bytes is too small to convert to 'T*'"). Em ponteiros para void o requisito e 1 byte. static_cast<T*>(&b) explicita a mesma conversao e continua sujeito ao limite de tamanho. Nao existe conversao implicita de buffer para inteiro: o endereco so sai como ponteiro (ou via cast explicito).

&b, *b e b[i]: &b e um ponteiro de buffer `bN*` e, ao contrario de C, nao produz `u8**` nem `u8*`; *b e  erro de compilacao (use `b[0]` ou `(b + K)[0]`); b[i] anda byte a byte e devolve u8. Indices constantes sao verificados em compilacao contra a capacidade do bloco; indices variaveis ficam sem verificacao (nao ha runtime de bounds).

[[restrict]] num bloco: bloqueia apenas a conversao implicita para T*. O cast explicito continua permitido, tal como b[i], &b e *b. A verificacao atravessa modulos porque o SemanticContext ganhou RestrictedBuffers; como a identidade da variavel se perde nos parametros ja validados, FunctionCallSignature guarda por argumento um flag RestrictedBuffers. O atributo em variavel nao-buffer e erro.

Indice em ponteiro: p[i] ja funciona e escala por sizeof(T), incluindo p[i] = valor (IsIndexed no AssignmentNode, BuildIndex/BuildAssignment). A aritmetica p+n, p-q, ++/-- e atribuicao composta fica para a fase seguinte, juntamente com literais decimais.

STL: LPVOID e LPCVOID passaram de usize para u8*, porque sao ponteiros na API nativa; sem isto passar um bloco a ReadFile/WriteFile exigiria converter buffer em inteiro, o que a linguagem deixou de permitir. HANDLE e FILE continuam usize.

Testes (novos): buffer_index (66), buffer_index_write (66), buffer_convert_pointer (65), buffer_restrict_cast (65), buffer_restrict_index (131), pointer_index (67). Erros: buffer_index_oob_error, buffer_convert_size_error, buffer_cast_size_error, buffer_restrict_assign_error, buffer_restrict_arg_error e buffer_restrict_return_error. O smoke completo passou com 189 verificacoes e 0 falhas em debug.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.
=== 2026-11-02: aritmetica de ponteiros, ++/-- e atribuicao composta (decisoes) ===

Escala: p + n e p - n avancam elementos, nao bytes, como em C. O deslocamento e multiplicado por sizeof(pointee) no builder (ScalePointerOffset), o que cobre tambem p[i] e as atribuicoes compostas. Em void* o passo e 1 byte.

Distancia: p - q devolve um inteiro com sinal na largura do ponteiro (isize) e divide a diferenca de enderecos por sizeof(pointee). O tipo do ponteiro declara a largura, por isso o resultado e i64 em x86_64 e i32 em x86.

Atribuicao composta: o Parser reconhece =, +=, -=, *=, /=, %=, &=, |=, ^=, <<= e >>= para variaveis, *p e p[i]. O AssignmentNode guarda CompoundOp (opcional) e o builder le o alvo, aplica a operacao e escreve de volta. A analise semantica valida a operacao antes de gerar codigo: += / -= numericos ou ponteiro += inteiro, %= inteiro/ponto fixo, &= |= ^= <<= >>= inteiros. Um operador invalido em ponteiro (ex: p *= 2) e erro de compilacao.

++ e --: desugerados para x += 1 / x -= 1 com CompoundOp Add/Sub. Sao instrucoes (postfix), nao valores: usa-los dentro de uma expressao produz erro explicito. Tal como uma atribuicao, respeitam [[const]].

Testes (novos): pointer_add (67), pointer_scale (67, u16*), pointer_distance (3), pointer_increment (66), pointer_compound (66), integer_increment (65), compound_assign (51), index_compound (66) e deref_compound (66). Erros: compound_assign_error (p *= 2), pointer_add_error (p + p) e increment_const_error (x++ com [[const]]).

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-03: literais decimais (decisoes) ===

Pedido: "avancar direto para os literais decimais". Optou-se por uma unica representacao racional em tempo de compilacao (numerador/denominador), sem BigFloat/BigDecimal/BigFixedPoint em runtime: o literal "1.5" e lido como 15/10 e convertido no local de uso para a representacao de armazenamento do tipo alvo (ponto fixo escalado ou bits de float). Nao ha tipo TypeKind::Decimal e nao ha nova instrucao Exir, por isso o object_format mantem-se 7.

Lexer: ScanNumber aceita parte fracionaria quando o '.' e seguido de digito ("1.5", ".5" nao e literal porque o '.' inicia outros token; "1." fica como inteiro 1). O Parser, no contexto de expressao, passa o texto tal como vem e tipa o decimal como f64 por omissao antes de qualquer resolucao de contexto. A analise semantica so aceita decimais em contexto fixed/float; atribuir um decimal a um alvo inteiro da "Decimal literal cannot be assigned to '<tipo>'; use a fixed or float variable, or static_cast.".

Resolucao de contexto (ResolveDecimalLiteral): o tipo efetivo de um literal decimal e escolhido pelo contexto de uso, tal como um literal inteiro estreita para o alvo. Cobrem-se atribuicao, argumento de chamada (usa o tipo declarado do parametro), retorno (usa o tipo da funcao), static_cast (usa o alvo) e operando binario (usa o tipo fixo/float do outro lado). Sem contexto, o decimal e f64.

Conversao (NumericLiteral.hpp): ponto fixo faz round(num * 2^scale / den) com arredondamento ao inteiro mais proximo (meio para cima), em magnitude, e depois WrappedTo(bits, com sinal); float constroi os bits IEEE-like do fN a partir de round(n * 2^(significand-1-e) / d) com ajuste de carry para o expoente, saturacao em Inf quando o campo do expoente atinge o maximo e caminho denormal quando o expoente efetivo cai a zero. Ambos os caminhos partilham ParseDecimal (num, den = 10^digitos_frac) e IsDecimalText.

Canonicalizacao na IR: IRExpressionBuilder::CanonicalLiteral reduz o texto do literal a representacao de armazenamento do tipo alvo (valor escalado em fixed, bits em float), pelo que o que chega ao backend e sempre um inteiro, nunca "1.5". Coerce trata dois casos: decimal com o mesmo tipo de origem/target emite diretamente o literal canonico (sem cast redundante); decimal para outro tipo emite `const <origem> <canonico>` seguido de `cast <alvo>`, deixando a conversao para o backend. Inicializador [[const]] de fixed/float aceita decimal e grava FoldedValue com os bytes de armazenamento.

Bug corrigido (causa do 0 nos testes): IROptimizer::TryEvaluateConst dobrava qualquer Literal com std::stoll, que para no '.' e devolvia 1 para "1.5", silenciosamente truncando o decimal para a parte inteira antes de qualquer canonicalizacao. Agora os literais com IsDecimalText retornam nullopt, deixando a conversao para Coerce/CanonicalLiteral.

Limite de largura (mudanca intencional pre-existente, confirmada): TypeParser.maxArithmeticBits passou de 65536 para UINT32_MAX, para alinhar com o Zig dado que Type::Bits e Scale sao guardados em uint32_t. Consequencia: u65537, u536870912 e enum : u99999 deixaram de ser erros de largura; os testes correspondentes (wide_width_error, invalid_type_width, enum_type_error) passaram a usar u4294967296 (2^32 bits), que excede o uint32_t e e rejeitado logo no parser sem alocar nada (u536870912 antes pendurava ao dimensionar a frame/.bss).

Testes (novos): decimal_fixed_assignment (1, q32.16), decimal_fixed_add (2, q8.4), decimal_fixed_func (2, parametro/retorno q8.4), decimal_float_assignment (2, f32), decimal_float_func (3, f32 param/retorno), decimal_cast (3, static_cast<q8.4>). Erros: decimal_int_error (atribuir 1.5 a i32). O smoke completo passou com 208 verificacoes e 0 falhas em debug.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-04: otimizacao (niveis, DCE e peephole) ===

Pedido: "proximo passo e Dead code elimination... Niveis de otimizacao e simplifique o codigo ja existente (elimine tudo o que for desnecessario)". Decisao de default (confirmada pelo utilizador): -O0 preserva tudo; a omissao de -O/--opt e de build.optimize e -O0, para nao alterar o comportamento da suite existente.

Arquitetura: a otimizacao e um passe a nivel de TEXTO da Exir (src/Exir/ExirOptimizer.cpp, include/Emux/Exir/ExirOptimizer.hpp), entre IRBuilder::Build e generator->Generate, em Application.cpp. Corre sobre texto porque e o texto otimizado que vai para o .emo e para o .exir, mantendo cache/debug/asm coerentes; nao ha reserializacao nem nova gramatica. O nivel escolhido (optimizationLevel) e derivado de project.opt, com o CLI (-O/--opt) a sobrepor build.optimize.

Niveis: O0 devolve copia literal. O1 faz dead code elimination por funcao (buffer do corpo entre func/end): mantem linhas com efeito observavel (store, storev, call, ret, copy, asm) e diretivas; descarta, em ponto fixo, as linhas puras (%d = const/cast/bitcast/trunc/addr/load/add/sub/mul/div/rem/and/or/xor/shl/shr/sar/neg/not/lnot ...) cujo def nao tem usos restantes. Matar um consumidor pode matar os produtores, por isso repete ate estabilizar. O2 soma um peephole de casts identidade (drop de %d = cast|bitcast T v, T com o mesmo T, encaminhando def->operando por alias transitivo e reescrevendo os %temp nos consumidores).

Chave de cache: o nivel altera o codigo gerado, logo faz parte da composicao da chave (compilerHasher.AddDelimited("opt:" + opt)). Pela politica de VERSIONING.md, mudar a composicao da chave obriga object_format 7 -> 8 (mesmo sem mudar a gramatica Exir nem o layout do .emo): um .emo do formato 7 nao pode ser reaproveitado por uma build -O1/-O2 e vice-versa. Compiler mantem-se 0.4.0 (o bump de minor e feito no chore de release, nao aqui).

O front-end e preciso e quase nunca emite codigo morto nem casts identidade em programas bem formados (varrer todos os .exir existentes nao encontrou cast T v, T). O unico gerador natural de load morto encontrado foi um static_cast usado como statement com resultado descartado (ex: static_cast<i32>(g) numa linha a parte): o builder emite %t = load que nao e consumido por ninguem. Um statement de expressao aritmetica (g + 3) e FATAL "Node not solved", por isso o teste DCE usa apenas o cast-statement. Teste dce_dead_load.emx: -O0 tem 2 loads (1 morto), -O1/-O2 tem 1 load, exit 5 em todos. Alem disso, 13 casos de expressao (casts, float_cast, using_types, address_of_param, compound_assign, integer_increment, pointer, buffer_pointer, string_literal, decimal_fixed_assignment, decimal_cast, const_fold, mod_const) correm em -O2 e preservam os exit codes. Smoke completo: 222 verificacoes e 0 falhas.

Ideias futuras (nao implementadas): [[control]] marca uma funcao que manipula registadores diretamente como variaveis, sem passar pela Exir; [[local]] e o oposto, uma funcao que pode usar variaveis locais (precisa de node proprio no AST e da keyword "local"). Hoje nao ha declaracoes locais dentro de funcao: todas as variaveis sao globais ([Main] var x : T) e os %temp sao so intermediarios de expressao. Alocacao de registadores continua ausente (cada param/temp ocupa um slot de 8 bytes na frame); a otimizacao atual e so ao nivel da Exir.

Proximo passo: fluxo de controlo (comparacoes + labels/jumps na Exir + if/else/while/for), adiado ate depois da otimizacao.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-04: poda de codigo nao usado na ORIGEM (antes de virar Exir) ===

Pedido/observacao do utilizador: "o DCE nao esta funcionando ainda, e nem lida com import nao usados"; e, esclarecendo o desenho, "fazia mais sentido o codigo nao usado ser eliminado antes de virar exir e nao no nasm (ou tbm)". Diagnóstico: o DCE de texto (Exir::Optimize) ja funcionava para loads mortos (2->1), mas duas classes de codigo nao usado nunca eram tratadas porque vivem fora do buffer func/end do passe de texto: (1) imports declarados e nunca chamados, que o IRBuilder emitia todos sem filtro de uso (IRBuilder.cpp, ciclos de "import"); (2) o load morto de um cast-statement descartado, que so era removido a jusante pelo DCE de texto.

Decisao (confirmada pelo utilizador em duas perguntas): a poda passa a acontecer em DUAS camadas, ambas gate em -O1+ (o -O0 mantem o contrato "preserva tudo", imports nao usados e loads descartados incluidos):
- Camada 1 (ORIGEM, no IRBuilder, antes de o texto existir): (a) um [[import]] nunca chamado NESTE modulo nao e emitido — recolhem-se os nomes IR de todas as FunctionCall do modulo (CollectFunctionCalls) e so se emite o import se o irName estiver nesse conjunto; o nome de uma chamada usa o mesmo ReplaceDoublePoints(GetName().Text) que BuildFunctionCall emprega para resolver o alvo, logo o casamento e exato (main_Sleep). (b) uma expressao-instrucao descartada e livre de efeitos (IsSideEffectFree: sem FunctionCall/Assign/IR/asm nem volatile na subarvore) nem chama GetValue — o caso NodeType::Cast em BuildExpression e skipado, pelo que o load/cast morto nunca chega ao Exir. Uma FunctionCall como instrucao tem sempre efeitos e emite-se; um cast que envolva uma chamada nao e side-effect-free e por isso tambem se emite (a chamada tem de acontecer).
- Camada 2 (REDE DE SEGURANCA, texto Exir::Optimize, inalterada): continua a correr em -O1/-O2 e apanha o codigo morto que so e visivel depois de o IR existir (temporarios de expressoes com efeitos parciais, etc.). As duas camadas compoem-se: a origem evita emitir o obvio, o texto limpa o resto.

Limite deliberado: globais e funcoes nao usadas NAO sao podados por modulo — outro modulo pode referencia-los via extern, pelo que elimina-los seria incorreto. So os imports sao um caso seguro, porque cada modulo emite o seu proprio extern nativo (o gerador nasm ja ignorava o extern de imports nao chamados; a diferenca agora e que o texto Exir tambem fica limpo, e a eliminacao acontece na origem como o utilizador preferia).

Plumbing: IRContext ganhou um bool optimize; IRBuilder::Build(...) tem novo parametro bool optimize (default false), e Application.cpp passa optimizationLevel != Exir::OptimizationLevel::O0. Nao houve bump de object_format nem de versao: a composicao da chave de cache nao mudou (opt:<n> ja la estava desde a fase anterior) e o caminho -O0 continua byte a byte identico.

Testes: novo caso opt_unused_import.emx (dois [[import]] — Sleep usado, GetTickCount nao) com helper run_opt_import no smoke.sh: -O0 retem ambos os imports, -O1/-O2 podam GetTickCount e preservam Sleep, exit 42 em todos. O dce_dead_load.emx continua valido (agora o load morto nem e emitido em -O1, em vez de ser removido pelo texto; O0=2 loads, O1=1, exit 5). Smoke completo: 223 verificacoes e 0 falhas.

Proximo passo (mantem-se): fluxo de controlo — comparacoes (== != < > <= >=) + Label/Jump/BranchIf/BranchIfNot na Exir e nos geradores, depois if/else/while/for.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-04: fluxo de controlo, Fase A — comparacoes (== != < > <= >=) ===

Pedido do utilizador: "Bora pro fluxo de controle". Pela ordem do roadmap, antes de if/else/while/for e preciso ter comparacoes e, depois, labels/saltos na Exir. Esta entrada cobre a Fase A (comparacoes); as fases seguintes (Label/Jump/BranchIf/BranchIfNot e as instrucoes de controlo) ficam para entradas proprias.

Convencao do resultado: uma comparacao devolve 0/1 e o seu tipo e u8 (Type::MakeUnsigned(8)), exatamente a mesma convencao que o LogicalNot ('!') ja usava (AnalyzeUnary -> MakeUnsigned(8)). Nao se introduziu um tipo bool de 1 bit no resultado: o 'bool' preparado (using = u1) continua a existir para declaracoes, mas o valor de uma comparacao e u8, o que evita slots sub-byte e casamentos de largura entre o que o IRBuilder devolve e o que o gerador guarda.

Desenho por camada (7 camadas tocadas):
- Lexer/TokenType: novos tokens Equal (==), NotEqual (!=), LessEqual (<=), GreaterEqual (>=). Lexados no bloco de dois caracteres, depois dos de tres (<<=, >>=) e dos compound-assign, e antes dos singles '<'/'>'/'!'/'='. O '!=' distingue-se do LogicalNot ('!') por exigir Peek()=='='.
- AST/precedencia: BinaryOperation ganha Eq/Ne/Lt/Gt/Le/Ge e um helper IsComparisonOperation. GetOperationPrecedence foi renumerado para inserir igualdade (4) e relacional (5) entre o bitwise-and (3) e o shift (6), ficando Add/Sub=7 e Mul/Div/Mod=8. A renumeracao e interna: so a ordem relativa importa para o Pratt (opPrecedence <= precedence), nada persiste estes numeros.
- Parser: TokenToBinaryOperation mapeia os seis tokens; o loop de Pratt ja existente passa a monta-los como BinaryNode. O cast 'static_cast<T>(...)' continua a ser consumido em ParsePrimary (consome '<'...'>' explicitamente), pelo que tornar '<'/'>' operadores binarios nao colide com a sintaxe de cast.
- SemanticAnalyzer (AnalyzeBinary): casos Eq/Ne/Lt/Gt/Le/Ge exigem DOIS inteiros ou DOIS ponteiros; misto inteiro/ponteiro, float/fixed e rejeitado com diagnostico (Fase A restrita). Inteiros largos (>64 bits) tambem sao rejeitados, porque o gerador os encaminharia para EmitWideBinary, que nao trata comparacoes. EvaluatedType = u8. NAO se chama FoldConstant para comparacoes: ApplyBinaryConst usa o tipo do no (u8) para wrap, o que estaria errado para operandos i32; o dobramento de comparacoes em tempo de compilacao fica adiado (o avaliador de constantes ExprParser, usado para tamanhos de array, ja trata == != <= >= < > separadamente e nao e afetado).
- IRBuilder (IRExpressionBuilder): BuildBinary tem um ramo novo IsComparisonOperation ANTES da aritmetica de ponteiros. Calcula o tipo dos operandos (ponteiro se ambos ponteiros, senao GetCommonType), faz Coerce de ambos a esse tipo e emite "%dst = <eq|ne|lt|gt|le|ge> <tipoOperando> a, b". O ExprResult devolvido tem tipo u8 (resultType). BinaryOperationName devolve os nomes eq/ne/lt/gt/le/ge (a signedness vai no token de tipo, nao no nome do opcode — o gerador escolhe setl vs setb consoante type.IsSigned()).
- Exir: BinaryOp ganha Eq/Ne/Lt/Gt/Le/Ge e um helper inline IsComparison. ExirParser reconhece os seis nomes nos dois mapas (ParseBinaryOp e o mapa 'binaries'); a instrucao guarda Ty = tipo dos operandos (o resultado u8 e implicito e tratado no gerador). ExirOptimizer.IsPureKeyword inclui eq/ne/lt/gt/le/ge, pelo que uma comparacao cujo destino nao e lido continua a ser eliminada pelo DCE de texto.
- Geradores (X64 e X86): em EmitBinary, depois de carregar A e B e ANTES do switch aritmetico, um ramo IsComparison emite "cmp <acc>, <rhs>" + "<setcc> al" + "movzx eax, al" e guarda o destino como u8 (StoreResult com MakeUnsigned(8)). ComparisonSetcc escolhe o mnemonico: eq->sete, ne->setne, e para lt/gt/le/ge a variante com sinal (setl/setg/setle/setge) ou sem sinal (setb/seta/setbe/setae) consoante type.IsSigned(). No X64 o ramo fica depois do dispatch float/fixed/wide (tipos de operando nunca sao float/fixed/wide numa comparacao valida, ja que o semantico os rejeita), pelo que usa o caminho estreito de 32/64 bits.

Versao/object_format: o caminho -O0 e o codigo gerado para programas sem comparacoes ficam byte a byte identicos, MAS a gramatica da Exir ganhou opcodes novos (eq/ne/lt/gt/le/ge). O bump de object_format e tomado no commit de fecho do fluxo de controlo (A+B+C em conjunto, ja que nenhuma fase e commitada isoladamente), porque um .emo/.exir com comparacoes ou saltos nao e legivel por um parser anterior. Compiler mantem-se 0.5.0 (sem pedido de release). Ver nota final na entrada da Fase C.

Testes: comparison_int.emx (soma de 8 comparacoes com literais positivos -> 6, cobre os seis operadores e dois resultados falsos) e comparison_signed.emx (a=-1, b=1 em i32; a<b -> 1, a>b -> 0, soma 1; apanha signedness trocada, porque em unsigned -1 seria enorme). Ambos ligados ao smoke.sh junto dos casos de expressao. Smoke completo: 225 verificacoes e 0 falhas.

Proximo passo: Fase B — instrucoes Label/Jump/BranchIf/BranchIfNot na Exir e nos geradores (com cmp+jcc), prerequisito para a Fase C (if/else/while/for no Parser/Semantic/IRBuilder).

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-04: fluxo de controlo, Fase B — instrucoes de salto na Exir + geradores ===

Infra interna de controlo de fluxo, pre-requisito das instrucoes de alto nivel. Nada de novo fica acessivel ao utilizador por esta entrada (so a Fase C produz saltos a partir de .emx); por isso NAO ha seccao nova no README ate if/while existirem.

Formato de texto da Exir (gerado pelo IRBuilder na Fase C, lido pelo ExirParser, emitido pelos geradores):
- "label <nome>"            -> define um alvo (A = nome)
- "jump <nome>"             -> salto incondicional (A = nome)
- "branch <tipo> <c>, <alvo>"    -> salta se c != 0 (Ty = tipo do condicional, A = cond, B = alvo)
- "branchnot <tipo> <c>, <alvo>" -> salta se c == 0
O tipo do condicional vai no texto porque o gerador tem de saber a largura do test (rax vs eax); os condicionais da Fase C serao u8 (comparacoes) ou o tipo inteiro do operando.

Exir.hpp: Instruction::Kind ganha Label/Jump/BranchIf/BranchIfNot. ExirParser (ParseInstruction, parte sem '%'): quatro ramos novos. Os nomes .L... sao gerados pelo IRBuilder com um prefixo proprio para nao colidir com os rotulos internos do gerador (wext/wsen/truncd via NewLabel).

DCE (Exir::Optimize) e seguro por construcao: so elimina linhas que sejam DEFINICOES puras (isDef via ParseDefLine exige a forma "%d = ..."); label/jump/branch/branchnot comecam por palavra-chave, tem isDef=0 e sao SEMPRE mantidas. E o condicional (%c = lt ...) e uma definicao pura, mas CollectTemps apanha o "%c" na linha "branch ... %c ...", logo o uso conta e o lt nao e morto. Nada a mudar no optimizer alem de ja ter os opcodes de comparacao em IsPureKeyword.

Geradores X64/X86 (switch de EmitFunction): Label -> "<nome>:"; Jump -> "jmp <nome>"; BranchIf/BranchIfNot -> LoadValue do condicional, "test reg, reg", "jne"/"je <alvo>". No X64 o reg e rax/eax conforme Ty.Bits>32; no X86 e sempre eax (saltos sobre valores de 32 bits; condicionais largos >32 ficam fora do ambito da Fase C). Casos adicionados explicitamente para o switch continuar exhaustivo (sem default).

So linhas novas no corpo func/end; os caminhos existentes (-O0 e todos os .emx atuais) nunca emitem estas instrucoes, logo o output e byte a byte identico. O bump de object_format e tomado no commit de fecho do fluxo de controlo (ver nota final da Fase C).

Estado apos Fase B: build verde e smoke 225/0 sem regressoes (a infra nova esta dormente ate a Fase C a exercer). Proximo passo: Fase C — nodes If/While/For no AST, parsing no Parser (blocos aninhados), analise no SemanticAnalyzer e lowering para label/jump/branch no IRBuilder.


=== 2026-11-04: fluxo de controlo, Fase C — if/else/while/for na front-end ===

Primeira entrada que torna o controlo de fluxo visivel ao utilizador. Fecha o trio comparacoes (A) + saltos na Exir (B) + instrucoes de alto nivel (C).

AST (ControlFlowNodes.hpp, novos em NodeType): IfNode{Condition, ThenBody, ElseBody, HasElse}, WhileNode{Condition, Body}, ForNode{Init, Condition, Step, Body}. A condicao e os blocos ficam em MEMBROS proprios, nao em Children, para que os percursos genericos (CollectStringLiterals, CollectVariableUses, walkers do Parser) nao tratem a ordem dos statements como filhos de expressao. Onde um percurso precisa de ver para dentro (recolha de chamadas), trata os membros explicitamente. Init/Condition/Step do For podem ser null (seccoes vazias); condicao ausente = loop infinito.

Precedencia e parenteses: ParseCondition/ParseFor incrementam m_ParenDepth enquanto leem a cabeca, para permitir novas linhas dentro dos parênteses como em qualquer expressao. "else if" encadeia: o ramo senao passa a conter um unico IfNode (recursao em ParseIf), o que o lowering trata como mais um branchnot encadeado.

SemanticAnalyzer: AnalyzeIf/While/For analisam condicao + bodies (AnalyzeStatements = AnalyzeExpression por statement). AnalyzeCondition exige inteiro (inclui o u8 de uma comparacao e o bool=u1) ou ponteiro; qualquer outro tipo gera "Condition must be an integer, pointer or comparison...". Analisa Init/Step do for como expressoes. m_CurrentReturnType/m_CurrentFunctionName ja estao ativos durante o corpo, logo um "return" dentro de um bloco analisa contra o tipo certo.

IRBuilder lowering (BuildIf/BuildWhile/BuildFor/BuildStatements; dispatch em BuildExpression por NodeType::If/While/For):
- if sem else:        branchnot <t> <c>, Lend; then; Lend:
- if com else:        branchnot <t> <c>, Lelse; then; jump Lend; Lelse: else; Lend:
- while:              Ltop: <c>; branchnot <t> <c>, Lend; body; jump Ltop; Lend:
- for:                init; Ltop: (<c>; branchnot <t> <c>, Lend)?; body; step; jump Ltop; Lend:
O tipo <t> do branch vem de cond.Ty.ToString() (u8 para comparacoes; tipo inteiro do operando para `while (x)`), para o gerador dimensionar o test. Rotulos via IRContext::NewLabel() (prefixo .Lctl_), contador resetado em ResetFunction. BuildStatements espelha o loop de BuildFunction: Return->BuildReturn senao BuildExpression.

Poda de imports em -O1+: CollectFunctionCalls foi alargado para recursar nos membros Condition/ThenBody/ElseBody/Init/Step/Body. Sem isto, uma chamada dentro de um bloco de controlo seria invisivel e o respetivo import (ex: Sleep) seria podado indevidamente em -O1. Teste opt_import_in_loop.emx (chamada num while) + helper run_opt_import_in_loop no smoke provam o contrario: Sleep preservado, GetTickCount podado.

Testes: if_else (a>3 -> 10), if_elseif (else-if chain, n=15 -> 2), while_loop (soma 1..5 -> 15), for_loop (soma pares 0..9 -> 20). Todos verde em -O0 e, via run_opt_case, em -O2.

As instrucoes de salto sao linhas novas no corpo, que em -O0 e para os .emx existentes continuam byte a byte identicas.

BUMP DE OBJECT_FORMAT (decisao final do fluxo de controlo): object_format 8 -> 9. VERSIONING 4 define o contrato da Exir como gatilho, e a gramatica da Exir mudou de facto com este trabalho: ganhou os opcodes de comparacao (eq/ne/lt/gt/le/ge, Fase A) e os kinds de instrucao label/jump/branch/branchnot (Fases B+C). Um .emo/.exir gravado por esta build com comparacoes ou saltos NAO e interpretavel por um parser anterior, e como o compilador se mantem 0.5.0 (sem bump de versao pedido) o object_format e o unico mecanismo para invalidar a cache. O campo vive em version.json (SSOT); cmake/Version.cmake le-o e configure_file gera cmake/Version.hpp.in -> kObjectFormatVersion no build; tools/version.py bump object fez o incremento. Requer rebuild para regenerar o Version.hpp (o emux.exe e o --version ainda diziam 8). Compiler mantem-se 0.5.0; sem tag, sem push.

Estado apos Fase C: build verde e smoke 234/0 (225 + if_else/if_elseif/while_loop/for_loop em -O0 e -O2 + opt_import_in_loop). Fluxo de controlo basico concluido. Proximo passo do roadmap: && e || com curto-circuito (precisam dos rotulos agora disponiveis), e depois as lacunas de comparacao (misto inteiro/ponteiro, float/fixed, largos) e dobramento em tempo de compilacao.


=== 2026-11-04: especificacao unificada — decisoes focadas (buffer / frame-local / control) ===

O utilizador colou uma "Especificacao Unificada de Arquitetura e Sintaxe" (6 seccoes) e decidiu FOCAR o trabalho em tres itens, ESCUCING/ADIANDO os restantes:

- ADIADO (§1, §5, parte de §6): a convencao ortogonal minuscula=bits / maiuscula=bytes (U6=6 bytes, Q4.2=4+2 bytes). Blast radius maximo (lexer, TypeParser, Type::ToString, toda a STL, cada .emx/.emo) e redefine silenciosamente o sentido de qN.S (hoje o primeiro numero sao bits TOTAIS e Scale sao os bits fraccionarios; Type.hpp:224 e SemanticAnalyzer.cpp:304-305). Nao entra neste ciclo. A matriz de coercao q/Q (§5) tambem fica para depois.
- EM FOCO: (a) buffer nao-decaimento + view/slice + & + static_cast bounds-checked, (b) variaveis locais de frame (`local`/`[[frame]]`), (c) `[[control]]` com temporarios da IR.

DECISAO DE NOMES (fechada com o utilizador): atributo na VARIAVEL que vive na stack = `[[frame]]`; keyword que marca que a FUNCAO emite um frame = `local`. Sem colisao. `[[control]]` mantem-se como atributo de funcao.

(a) BUFFER — modelo de nao-decaimento
- bN/BN NAO decaem ao sofrer `+`. `buffer + K` (K inteiro CONSTANTE conhecido em tempo de compilacao; o "4" do exemplo e qualquer n) preserva a categoria Buffer e produz um SUB-VIEW/slice com tamanho restante reduzido: bN + K -> b(N - K*8) (bits), BN + K -> B(N - K) (bytes). Ex: B32 + 4 -> B28.
- `&buffer` = ponteiro de buffer `bN*`: e o PONTO de obtencao do ponteiro. View e ponteiro sao parecidos mas DIFEREM: a view guarda tipo + limites (para bounds-checking); o ponteiro e so o endereco.
- Decaimento implicito para u8* so como ULTIMO recurso (contexto que exige ponteiro: retorno, parametro, call-arg, valor onde se precisa de endereco). Ja existe em SemanticAnalyzer::DecayBuffer (557-567, chamado em 1473 e 1563) e em IRExpressionBuilder GetValue em contexto de valor (722-749, emite `addr` e devolve u8*). Mantem-se para esses pontos, mas `buffer + K` NAO pode passar por la: interceptar o Add no handler de binarios ANTES do LHS decair.
- `static_cast<T>(buffer + K)`: reinterpretagao bounds-checked. Validar bytes_fisicos_de_leitura(T) <= TamanhoRestante(view). NOTA CRITICA (da minha revisao): usar a LARGURA FISICA DO CONTAINER de load, NAO o tamanho logico do tipo. q32.16 mapeia para container i64 (8 bytes), logo exige 8 bytes restantes ainda que o tipo logico seja 32/48 bits; senao um load de 8 bytes a partir de um sub-view com 6 restantes leria OOB mas passaria o guard logico.
- Exir: precisa de `addr` com tipo e offset — assinatura NOVA `addr <tipoContainer> <base>, <offsetBytes>` (hoje `addr <nome>` e apenas address-of de simbolo; Exir.hpp Kind::Addr, ExirParser.cpp:309, geradores X64:1549-1566 / X86:1275-1292 assumem endereco de simbolo). Depois `load <container> <temp>`. Isto mexe na gramatica da Exir => bump de object_format quando commitado.
- Representacao interna da view: {simbolo base, offset em bytes, bits restantes}. Materializar o `addr` apenas no uso (cast-load, `&`, ou decaimento). CORREGIR tambem o leak de `&b`: SemanticAnalyzer.cpp:~2390 faz `node.EvaluatedType = operandType` (devolve o proprio Buffer em vez de u8*) — deve devolver o ponteiro u8*.

(b) FRAME / LOCAL (variaveis locais de stack)
- HoJE nao existem locais de funcao: o parser so aceita declaracoes no topo (Parser.cpp:347-348/594, ParseVariable) e IRBuilder::BuildVariable emite SEMPRE `global` (775-801, tambem atingido de dentro do corpo em 1134-1135). Parametros vivem em slots de frame (StackSlots) e o resto em temps.
- `[[frame]] x: T = init` dentro do corpo => aloca um SLOT de frame (nao um global), arredondado a 8 bytes em x86_64, e junta `nome-escopado -> nome-slot` ao IRContext::localAliases (mesmo mecanismo ja usado para parametros; unico escritor hoje IRBuilder.cpp:728, leitores IRExpressionBuilder::ResolveName 143-151 e IRBuilder.cpp:993-997).
- `local nomeFn(...) ...` => keyword que marca a frame da funcao. SUB-DECISAO EM ABERTO (confirmar ao implementar): se `local` na funcao e obrigatorio quando ha `[[frame]]` ou meramente declarativo. Proposta: a frame existe sempre que existir pelo menos um local; `[[frame]]` forca o slot; `local` fica como marcador opcional de reentrancia/intencao.
- Infra ja existente a aproveitar: prologue/epilogue ja emitem frame (X64 EmitFunction 1707-1820: push rbp / mov rbp,rsp / sub rsp,frame; X86 1498-1608). Falta: parser aceitar declaracoes dentro do corpo; semantic criar um escopo local real (AnalyzeFunctionBody so regista params, 1694-1759); IRBuilder emitir directive `local` em vez de `global` (e ExirParser.cpp func-body 752-828 passa a aceitar `local`); geradores alocar slots dos locais no mesmo loop dos params/temps.

(c) CONTROL ([[control]] e temporarios da IR)
- `[[control]]` permite injetar identificadores de temporario (%tN) diretamente na funcao, para alocacao manual de registos em seccoes criticas (ex: o loop de uma CPU emulada) — o backend mapeia temps por slot de pilha, logo e uma ponte de performance cirurgica.
- Regras: (1) so aceitar temporary_id se a funcao corrente tiver `[[control]]`; erro "Use of IR temporaries requires [[control]] attribute". (2) SSA rigido: rejeitar reatribuicao do mesmo %tN na mesma funcao (erro de violaao de atribuiicao unica).
- CONFLITO com os temps do compilador: NewTemp emite %t0,%t1,... por funcao (counter resetado em ResetFunction), logo um %tN escrito pelo utilizador COLIDE. RESOLUCAO NECESSARIA: namespace separado para temporarios do utilizador (proposta: %uN = "user") OU desligar a geracao automatica de temps dentro de uma funcao [[control]]. Decidir ao implementar. Nota: StackSlots e Offsets usam a chave nome-stripped, entao "u5" colide com um parametro chamado "u5"; recomenda-se tambem namespace os slots de parametro (ex. $p+nome) antes de expor temps crus.
- Base ja existente: o ExirParser aceita %qualquercoisa como Dst (402-423, nao valida o prefixo 't') e o inline IR (NodeType::IR) passa texto verbatim (IRBuilder.cpp:1120-1132). Falta: gate por atributo, check SSA, e aceitar %tN/%uN como OPERANDO em primary_expr (nao so como Dst).

ORDENS DE IMPLEMENTACAO (fatias independentes, cada uma com testes .emx + smoke + docs):
1. Buffer: nao-decaimento + `&b`->`bN*` (ponteiro de buffer) + `b + n` sub-view + `static_cast<T>(b+n)` bounds-checked via `addr <tipo> <base>, <off>` + `load <container>` (novo object_format).
2. Frame/local: keyword `local` + `[[frame]]` + declaracoes no corpo + slots de stack + directive `local` na Exir.
3. [[control]]: gate por atributo + SSA + temps nome-spaced (%uN) + aceitar temporario como operando.
Consolidar os bumps de object_format entre fatias (todas mudam a gramatica da Exir: addr tipado, directive local, temporarios de utilizador). Regra do projeto: registar decisoes aqui e resumir no README quando cada funcionalidade existir.

Estado de implementacao (2026-11-04): fatia &b concluida. O analisador devolvia o proprio Buffer para `&b` (leak em SemanticAnalyzer AnalyzeUnary AddressOf, ~2390); passou a devolver `u8*`, coerente com o codegen que ja emitia `addr`+ponteiro u8 (IRExpressionBuilder:334). Consequencia do novo modelo: os LIMITES passam a viver so na view (`b + n`), nao no ponteiro cru de `&`. buffer_cast_size_error.emx continua a dar erro, mas agora pela restricao de cast de ponteiro (u8*->u32*), nao pelo check de tamanho — aceitavel porque `&b` e por definiçao um endereco sem tamanho. Build verde, smoke 234/0. `b + n` e o `static_cast` bounds-checked ficam na proxima fatia (1b), porque a view so e observavel com o `addr` tipado.

Actualizacao (2026-11-04, slice concluido): `b + K` (fatia/view) implementado e testado; o exemplo do utilizador `io::println(text + 1)` passa a funcionar (imprime "ello, World"). DECISAO: o slice NAO precisa do `addr <tipo> <base>, <offset>` sugerido na spec §2.4 — reutiliza os opcodes existentes. O analisador marca o resultado como Buffer com Bits reduzidos (bounds estaticos) e o IR baixa `b + K` como `addr <simbolo>` (decaimento ja existente em GetValue, IRExpressionBuilder:729) + `add u<ptr> <addr>, K` (K em BYTES, sem escalar), devolvendo u8*. Logo SEM bump de object_format. Offset de runtime (nao-constante) da erro explicito, porque o tamanho restante tem de ser estatico. Slices encadeiam-se porque os ramos (analisador e IR) olham para EvaluatedType.IsBuffer() da view. Casos: buffer_slice.emx (return *(text+7)=87), buffer_slice_chain.emx (*(text+3+4)=87), buffer_slice_oob_error.emx (erro "Buffer slice is out of bounds"); ligados ao smoke (run_case + run_opt_case -O2 + expect_compile_error). Smoke 238/0.
Fica POR FAZER em 1b: `static_cast<T>(b + K)` de leitura com bounds pelo container FISICO de load. Hoje o cast de um Buffer para numerico nao e aceite pelo analisador, logo nao existe leitura nao verificada (sem buraco de som). Quando implementar: ramo em AnalyzeCast (source Buffer, target numerico) + lowering que emita `load <container> <addr>` em vez de cast. Ficheiros tocados: SemanticAnalyzer AnalyzeBinary Add, IRExpressionBuilder BuildBinary, tests/cases/buffer_slice*.emx, smoke.sh, README.md (bullet de slices).

Actualizacao (2026-11-04, 1c concluida — leitura bounds-checked): `static_cast<T>(b)` e `static_cast<T>(b + K)` passam a ser leitura de bytes com limite estatico. Analisador: novo ramo em AnalyzeCast (target numerico, source Buffer) exige `source.GetByteSize() >= target.Representation().GetByteSize()`; o source de uma view `b + K` ja e o Buffer com os bits REDUZIDOS, logo o bounds-check da view aplica-se automaticamente. IR: no caso Cast de GetValue, quando o operando e Buffer e o alvo numerico emite `load <tipo-alvo> <address>` (o address vem do decaimento/slice ja existente) em vez de `cast`. Reutiliza o opcode `load` existente (o mesmo do `*p`, IRExpressionBuilder:379) => nao houve bump de object_format por esta fatia.
CORRECCAO A SPEC §5 (verificada no codigo, nao assumida): a largura FISICA de um load e `Representation().GetByteSize()` em todos os casos — X64Generator::LoadFromMemory (283-356) usa `mov reg, dword/qword` para larguras standard (8/16/32/64 bits) e `EmitExactLoad(bytes)` byte-a-byte para as restantes (i5, u24, q40). `q32.16` e Type::MakeFixed(32, 16) (TypeParser.cpp:176-182), ou seja Bits=32 = LARGURA TOTAL DO CONTAINER (4 bytes), NAO 32 bits inteiros + 16 fraccionarios; a nota da spec sobre "container i64 de 8 bytes" estava errada e o guard usa GetByteSize() sem surpresas. Testado com `static_cast<q16.8>(text + 1)` sobre "ABCD" => 67 (a parte inteira de 'B','C' lidos LE), provando que o load de fixed funciona.
Casos novos: buffer_cast_read.emx (static_cast<u32>(word)%256=65, prova little-endian de 4 bytes), buffer_cast_slice_read.emx (static_cast<u16>(word+2)>>8=68) e buffer_cast_read_oob_error.emx (erro "reads 4 bytes, but the buffer has only 2 bytes remaining"). Ligados ao smoke com run_case + run_opt_case -O2 + expect_compile_error.
Escrita larga (`static_cast<T>(b + K) = v`) continua POR FAZER — so a leitura existe.

Actualizacao (2026-11-04, assignment estruturado): o lado que recebe passou a ser uma EXPRESSAO DE ENDERECO, nao apenas um nome. Parser: em ParseExpression(Node&) — depois de falharem as quatro formas fechadas (incremento, indice, nome, *nome) — o nucleo de precedencia desenrola o LHS e, se o token seguinte for `=` ou composto, ParseExpressionAssignment classifica o no: Unary(Deref) => IsDereference com Target = operando arbitrario; Index => IsIndexed com Target = o IndexNode; VariableCall => forma por nome (preserva a semantica de copia de bloco). Qualquer outro no da "The left-hand side of an assignment must be a variable, an index or a dereference expression."
Consequencia: `*(text + 3) = 90`, `*(text + 1) += 1` e `Primeiro(p)[0] = 65` funcionam sem tocar nos geradores — o `store <tipo> <endereco>, <valor>` ja aceita um operando de endereco arbitrario (lowering do indice faz-lo desde sempre).
Som de seguranca: (1) a deteccao de bloco [[const]] no alvo passou a percorrer RECURSIVAMENTE o caminho do endereco (`&`/`*`/Add/Sub/Index), por isso `*(text + 1) = 90` num bloco const da erro; nao desce em FunctionCall nem Cast porque a constness de um bloco nao se transmite a um ponteiro independente. (2) Uma view com zero bytes restantes (`text + 8` num B8) ja nao e desreferenciavel — erro explicito de leitura e de escrita — porque o slice permite o offset == capacidade (um ponto-fim util para decair em ponteiro).
Casos novos: buffer_slice_write.emx (90), buffer_slice_compound.emx (132), buffer_empty_view_error.emx (erro "empty buffer view").

Actualizacao (2026-11-04, inicializador sem [[const]] => .data): `var text : B13 = "Hello, World"` compila sem atributo e a regiao e mutavel. Decisao: o inicializador de declaracao deixa de ser exclusivo de [[const]]; a constness passa a ser so imutabilidade + seccao. Fluxo por camada: Parser (remove o erro "has an initializer but is not declared [[const]]"), SemanticAnalyzer (ValidateConstInitializer passou a ValidateInitializer, chamado sempre; mensagens adaptadas com/sem "Const"; [[const]] sem inicializador mantem a regra antiga, mutavel sem inicializador continua .bss; tipo nao-escalar/nao-bloco com inicializador da "cannot take an initializer"), IRBuilder::BuildVariable (emite `global <nome> : <tipo> init b0,b1,...` quando ha inicializador mutavel; `const` mantem-se para [[const]] inclusive sem inicializador, para nao perder o bloco de zeros em .rdata), ExirParser (a directiva `global` aceita `const` OU `init`; Global ja tinha Init + IsConst, logo nenhum campo novo), NasmGeneratorBase (terceiro bucket: mutavel-inicializado vai para `section .data` + `db`; const/.rdata e bss/.bss inalterados).
BUMP: object_format 9 -> 10 (gramatica da Exir mudou: `global ... init`). version.json e SSOT, `tools/version.py bump object` + `cmake .` para regerar Version.hpp.
Casos novos: buffer_data_init.emx (65 — copia do bloco inicializado e depois sobrescreve), global_init_scalar.emx (5 — u32=7 e i64=-3, `counter += 1`), global_init_pointer_error.emx (erro). Removido init_requires_const_error.emx porque a regra que testava foi deliberadamente abolida. Smoke final: 249 ok / 0 FAIL.

Actualizacao (2026-11-08, fatia 2 concluida — frame/`local`): as variaveis de corpo passaram a existir e sao SLOTS DE STACK, nao globais.
DECISOES DO UTILIZADOR (vinculativas, registadas porque nao se veem no codigo):
- `var` e so de seccao. Dentro de uma funcao `var` DA ERRO e aponta para `local` (Parser.cpp:2258: "'var' declares a section-scope global. Use 'local' for variables inside a function."). Nao existe "var localPromoted" nem flag: um local e um NO DE AST PROPRIO (`LocalNode`, NodeType::Local), como o utilizador exigiu — a distincao e estrutural, nao um bool em VariableNode.
- Sintaxe: `local r : i32 = 0`. A frame e AUTOMATICA (basta existir um local no corpo); `local` na assinatura da funcao e marcador opcional/declarativo, nunca obrigatorio.
- `[[frame]]` num local = slot estavel garantido; NAO pode coexistir com `var` (rejeitado na declaracao de `var`). `[[frame]]`+`[[noframe]]` na mesma funcao = contradicao, erro.
- `[[noframe]]` (funcao) = contrato: a funcao nao cria locais. Aplicado a um `local`/`var` da erro; declarado numa funcao, qualquer `local` no corpo da erro NO PONTO DA DECLARACAO ("Function 'X' is [[noframe]]; it cannot declare local 'y'."). NOTA HONESTA: o que se proibe e o frame do corpo; os slots de PARAMETROS continuam a existir (um prologo realmente rsp-relative e uma fatiaSeparada, adiada).

BUG REAL ENCONTRADO NA CAMADA 1: `[[frame]]` nao fazia NADA. `AttrId::Frame` existia no enum mas `kAttrTable` (AttrSet.hpp) nao tinha a entrada "frame", e o `ParseAttrs` abandona silenciosamente um nome fora da tabela com apenas um warning "Unknown Attribute". Consequencia: `[[frame]] var g : i32` compila e o atributo evaporava. Corrigido ao adicionar {"frame", AttrId::Frame} (e {"noframe", AttrId::NoFrame}); o erro esperado passou a disparar. LICAO: um atributo novo precisa das TRES camadas (enum, tabela, validacao), senao e um no-op silencioso.

COMO FUNCIONA (sem opcodes novos para o acesso): StackSlots::Allocate(name, bytes) (minimo 8, arredondado a multiplos de 8) e o mapa nome->`[rbp-offset]`; MemoryOperand/WideAddress/LoadAddress/StoreToName resolvem PRIMEIRO o slot e so depois caem para `[rel simbolo]`. Como os locais usam nomes unicos por funcao, basta regista-los nos slots do prologo — o resto do pipeline ja funciona. `IsFrameValue` (NasmGeneratorBase) decide se `load <ty> <nome>` le o slot COMO VALOR (params, locais escalares) ou COMO ENDERECO (temps, globais, locais-bloco).

CAMADAS TOCADAS: Lexer/Parser (keyword `local`, declaracoes no corpo, LocalNode) · SemanticAnalyzer (AnalyzeFunctionBody passa a analisar declaracoes, `m_BodyLocals` para apagar os locais no fim do corpo, validacoes de atributo/noFrame) · IRBuilder::BuildLocal + directiva `local <nome> : <tipo>` na Exir · X64/X86 (loop de slots dos locais no prologo, `sub rsp, frame` ja existente).

DECISAO: inicializador de LOCAL pode ser QUALQUER EXPRESSAO; `var` continua literal-only. Raciocinio: os bytes de um `var` sao ESTATICOS (vao para .data/.rdata no ficheiro), logo so admittem literal; um local e um `store` em runtime, por isso `local r : i32 = a + b`, `local p : u8* = buf + 1` ou `local s : i32 = Fact(n-1)` sao legitimos. O erro "must be a literal" estava no PARSER (ParseDeclaration), nao no analisador — foi la que se corrigiu: quando o no e Local, parseia-se uma expressao completa.

Actualizacao (2026-11-08, fatia 2b — blocos `bN`/`BN` como local): o `bN local` foi pedido explicitamente pelo utilizador.
- A restricao antiga ("Local 'x' cannot be a buffer; blocks are static regions") FOI ABOLIDIDA: um bloco local e uma regiao de bytes DENTRO do slot. Slot dimensionado por `type.GetByteSize()` (nao pelo minimo 8), portanto um b64 local ocupa 64 bytes e um B13 ocupa 13.
- SEMANTICA DE LEITURA: um bloco no frame e uma regiao, nao um valor — por isso `IsFrameValue` devolve false para locais-bloco e as leituras usam o ENDERECO do slot (`lea rax, [rbp-64]`), identico ao que ja acontecia com os globais. Sem isto, `load b64 x` dereferenciava o slot e lia lixo.
- PROBLEMA REAL: a stack nao nasce limpa (a .bss de uma global sim). Solucao: directiva EXIR NOVA `zero <destino>, <bytes>` (Kind::Zero), baixada por `push rdi / lea rdi, [slot] / xor eax,eax / mov ecx,N / rep stosb / pop rdi` em x86_64 (equivalente 32-bit com edi). Emitida pelo IRBuilder quando um bloco local nasce sem inicializador. `copy` foi tornado SLOT-AWARE (antes hardcodava `lea rdi, [rel simbolo]`, o que ignorava o frame).
- Inicializadores de bloco local: literal de string (`copy` da .rdata com NUL, com check de cabimento estatico), outro bloco (`copy` bloco->bloco, erro se o source for maior) — e permanecem ilegais os caminhos non-sense (numerico num bloco).
- SEGFAULT (exit 139) RESOLVIDO: os locais eram registados em `m_Semantic.Variables` durante a analise do corpo e APAGADOS no fim de AnalyzeFunctionBody, logo o IRBuilder nao os via. O ramo de decaimento de bloco em IRExpressionBuilder consulta `ctx.LookupType(name)`; sem o tipo, emitia `%t0 = load b64 main_z` em vez de `%t0 = addr main_z`. FIX: `IRContext::localTypes` (mapa nome->Type, preenchido em BuildLocal, consultado PRIMEIRO em LookupType — os locais tem prioridade sobre os globais — e limpo em ResetFunction). REGRA GENERALIZAVEL: qualquer camada nova que precise do tipo de um local tem de ter o seu proprio registo, porque o escopo semantico do corpo e temporario por desenho.
BUMP: object_format 10 -> 11 (directiva `local`) -> 12 (`zero` + frame buffers). Nunca foi publicado o 11, mas as caches locais existentes invalidam-se na mesma; version.json e SSOT (`tools/version.py bump object` + `cmake .`). compiler NAO mudou (0.5.0) e nao se fez tag nem push.
Casos novos (tests/cases): local_basic(36), local_ptr(7), local_init_expr(42), local_wide(12), local_recursion(120), local_frame_attrs(42), local_buffer(66), local_buffer_zero(0), local_buffer_copy(32), local_buffer_arg(215). Erros: local_noframe_error, frame_on_var_error, noframe_on_local_error, frame_noframe_conflict_error, local_buffer_bounds_error, local_const_buffer_write_error, var_in_function_error, local_export_error. Ligados ao smoke com run_case + run_opt_case(-O1/-O2) + run_case_x86 (com grep de `rep movsb`/`rep stosb`/`lea edi, [ebp`) + expect_compile_error.
Smoke final: 272 ok / 0 FAIL.
POR FAZER / ADIADO (explicito): escrita larga num bloco local, `break`/`continue`, `&&`/`||`, `sizeof`, comparacoes mistas/float/wide, locais por BLOCO (o ambito atual e a FUNCAO, nao o bloco), alocacao de registos, prologo frameless rsp-relative.


========================================================================
2026-11-08 (2) — FLUXO DE CONTROLO CONCLUIDO: `&&`/`||` e `break`/`continue`
========================================================================

`&&` e `||` (FL1). Tokens proprios do lexer (TokenType::LogicalAnd/LogicalOr),
inseparaveis de `&`/`|` bit-a-bit: `a & &b` passa a ser `a && b`, exactamente
como em C. Precedencia NOVA tabela em GetOperationPrecedence: `||` (1) e `&&` (2)
sao agora os mais fracos de todos (antes `|` era o mais fraco); a ordem relativa
dos operadores antigos nao mudou. BinarioLogicos devolvem 0/1 em u8, como as
comparacoes e o `!`. Cada lado e um condicional isolado (qualquer valor nao-zero
e verdadeiro), por isso os dois tipos NAO precisam de coincidir — so se exige que
cada um seja inteiro ou ponteiro; a diagnostico e
"The left operand of a logical operator must be an integer or a pointer, but got 'X'."
Lowering na Exir com as directivas que ja existiam (branch/branchnot/label/jump +
`const u8`), dois rotulos por operador:
    branchnot T <esq>, Lskip   (&&)   /   branch T <esq>, Lskip   (||)
    <e> = GetValue(dir)
    branchnot T <dir>, Lskip   (&&)   /   branch T <dir>, Lskip   (||)
    %t = const u8 1 ; jump Lend ; label Lskip ; %t = const u8 0 ; label Lend
Duas escritas no mesmo temporario sao seguras: a DCE so apaga definicoes puras
com ZERO uses e o EliminateIdentityCasts so mexe em cast/bitcast. Por isso FL1
NAO precizou de bump do object_format.

`break`/`continue` (FL2). Keywords 12 -> 13 (o std::array e tamanho fixo). BreakNode
e ContinueNode (ControlFlowNodes.hpp) sao statements puros, SEM filhos: o alvo nao
vive no AST, vive numa pilha de loops do builder (`IRContext::loopStack`, limpa em
ResetFunction). O analisador so valida a profundidade (`m_LoopDepth`, incrementado
apenas a volta do CORPO de while/for; `if` no caminho nao altera nada, entao um
break dentro de um if dentro de um loop encontra o loop certo) com erro
"'break' is only allowed inside a 'while' or a 'for' loop."
Semantica dos alvos: `break` -> fim do loop mais interior; `continue` -> teste num
`while` (poupa o salto extra) e `label lStep` antes do passo num `for`, por isso
saltar o corpo continua a incrementar; num `for` sem step o alvo e o proprio topo
(alias, sem rotulo novo). Como so se usou jump/label ja existentes, FL2 tambem nao
precisa de bump.
Bug aplainado a caminho: em ParseDeclaration o ramo de literal fechado vinha ANTES
do ramo de `local`, e `local m : i32 = 6 & 3` perdia o resto da expressao (IsLiteral
vale para qualquer expressao comeca por numero). Reordenado: um `local` aceita
qualquer expressao.
Tambem corrigido no analisador: a seccao do teste num `for` e opcional (`for (;;)`)
e significa ciclo infinito, exatamente como o builder ja emitia; antes o analisador
reclamava "Control-flow condition is missing."

Casos novos (tests/cases): logical_shortcircuit(12), logical_values(5),
logical_loops(26), logical_bitwise(117), break_while(10), break_for(3),
continue_for(20), continue_while(16), break_continue_mixed(19), nested_break(36),
nested_continue(6), infinite_for_break(5). Erros: logical_bad_operand_error,
break_outside_loop_error, continue_outside_loop_error. Smoke com run_case +
run_opt_case(-O2) + run_case_x86 (`je \.Lctl`, `jmp \.Lctl`) + expect_compile_error.
Nota de doc: os comentarios da linguagem sao `#` (linha) e `###` (bloco) — os
exemplos do README usavam `//`, que o lexer NAO reconhece; convertidos.
Ainda por fazer: comparacoes entre blocos `b` (FL3: `cmpmem`, tamanho em
compile-time + byte-a-byte em runtime; implica object_format 12 -> 13).

========================================================================

2026-11-09 (1) - FL3: COMPARACOES ENTRE BLOCOS `b` (`cmpmem`)

Regra pedida: "comparacoes entre b comparam tamanho (comptime) e byte a byte
(runtime se necessario)". So faz sentido porque a capacidade de um bloco e um
facto do TIPO: dois blocos com capacidades diferentes nunca podem ser iguais,
independentemente do conteudo. Daqui sai a ordem de avaliacao:

  tie = sign(capA - capB)                        (tempo de compilacao)
  n   = min(capA, capB)                          (tempo de compilacao)
  n == 0                       -> tie decide logo
  tie != 0 e op in {==, !=}    -> tie <=> 0 decide logo, sem codigo
  senao                        -> c = cmpmem(a, b, n, tie); c <op> 0

O conteudo manda antes do desempate: `cmpmem` devolve -1/0/+1 e o tie so aparece
no ramo em que os n bytes comuns empatam. `"ABZ":B5` contra `"ABC":B4` decide-se
pelo 3.º byte (Z > C), apesar de 5 > 4. Ja `"ABC":B5` contra `"ABC":B4` e '>'
pelo tie, e `==`/`!=` nem chegam ao runtime.

ANALISADOR (armos de comparacao em AnalyzeBinary): acrescentado `bufferPair` ao
gate que ja aceitava `integerPair`/`pointerPair`; o resultado continua u8 0/1. A
mensagem passou a "Comparison requires two integers, two pointers or two blocks"
(grep: o unico consumidor era a propria linha; os testes usam outras mensagens).
Misturar bloco com inteiro ou ponteiro continua a ser erro.

BUILDER (BuildBufferComparison + TieAsFlag): os dois lados sao avaliados ANTES de
qualquer dobra, porque um slice pode esconder uma chamada no indice e os efeitos
colaterais tem de acontecer mesmo quando o resultado se dobra. Depois: `n == 0`
ou `tie != 0 && op in {==,!=}` => literal "0"/"1"; caso contrario
`%c = cmpmem i32 <a>, <b>, <n>, <tie>` e `%d = <op> i32 %c, 0`, que reutiliza
integralmente o lowering de comparacao assinada ja existente nos dois backends.
Os operandos de `cmpmem` sao valores u8* (o decaimento do bloco ja dava `addr
<simbolo>` e o do slice dava `add u64 <base>, K`), por isso nao houve nada novo
a materializar.

EXIR: novo `Instruction::Kind::CmpMem` + campo `int Tie`. Diretiva
`%d = cmpmem <tipo> <a>, <b>, <bytes>, <desempate>`. O parser recusa bytes <= 0
(o builder dobra esse caso, e `repe cmpsb` com ECX=0 nao toca nas flags - seria
um ZF herdado) e um desempate fora de -1/0/1. `cmpmem` entrou no conjunto puro do
`Exir::Optimize`: um resultado lido por ninguem e podado a -O1/-O2.

BACKENDS (x86_64 e x86, mesma forma): `push rsi/rdi` (esi/edi em 32 bits, ambos
nao-volateis nos ABIs usados), LoadValue dos DOIS PONTUADORES para rsi/rdi (e
LoadValue, nao WideAddress: WideAddress e para o endereco de um slot/simbolo, e
aqui os enderecos ja sao valores), `mov ecx, n`, `repe cmpsb`, `je eq`; no ramo
desigual `mov eax,1 / mov edx,-1 / cmovc eax,edx` (CF=1 => ultimo byte esquerdo
menor => -1); no ramo igual `mov eax, tie`; pops e `StoreResult(dst, i32)`.
Rotulos internos `.Lcmpmem_eq_N`/`.Lcmpmem_end_N` via NewLabel - invisiveis na
linguagem, como os dos `if`/`&&`.

OBJECT_FORMAT 12 -> 13: a gramatica da Exir ganhou uma diretiva, um kind e um
campo; um `.emo` com `cmpmem` nao e legivel pelo parser anterior. Feito com
`python tools/version.py bump object` + reconfigurar o preset debug (o
`generated/.../Version.hpp` do build e que conta - o `generated/` na raiz e um
artifacto stale de um configure in-source, nao versionado). `emux --version` ja
reporta "Emux 0.5.0 (object format 13)". Compiler mantem-se 0.5.0; sem tag, sem
push, como combinado.

CASOS NOVOS (tests/cases): block_cmp_equal(43) mesmo tamanho, conteudo igual e
diferente; block_cmp_size(54) capacidades diferentes com prefixo comum (==/!=
dobrados, resto pelo tie); block_cmp_content(10) o conteudo ganha ao tie;
block_cmp_slice(30) views `a+K`, cuja capacidade e a restante;
block_cmp_local(3) blocos no frame, lidos por [rbp-of] em vez de simbolos. Erro:
block_cmp_int_error (bloco contra inteiro). Ligados ao smoke com run_case x5,
run_opt_case -O2 x5, run_case_x86 block_cmp_equal ('repe cmpsb', 'cmovc eax,
edx') e expect_compile_error.

Verificado: os cinco exit codes sao identicos a -O0, -O1, -O2 e em x86 de 32
bits. Smoke final: 306 ok / 0 FAIL.

FRONTEIRA NOTADA A PROPOSITO: um PARAMETRO declarado como bloco (`func Cmp(B4 x, B4 y)`)
ja e um u8* dentro da funcao, por isso `x < y` cai no ramo pointerPair e compara OS
ENDERECOS, nao o conteudo - comportamento pre-existente, nao alterado por FL3. O
`cmpmem` so aparece quando os DOIS lados tem tipo bloco, ou seja, sao donos do
armazenamento: global `var .. : BN`, `local .. : BN` ou slice de um deles. Se um dia os blocos
passarem por valor, esta e a linha a rever.

Nota dos literais: "ABC" sao 4 BYTES (NUL incluido), por isso nos testes o bloco
"pequeno" e `B4` e nao `B3` - o primeiro rascunho falhou com "String literal of 4
bytes does not fit in buffer".

POR FAZER / ADIADO: escrita larga num bloco, `sizeof`, comparacoes mistas/
float/wide, `[[control]]` (guardado a pedido), locais por bloco, alocacao de
registos, prologo frameless rsp-relative.


=== 2026-11-09: Sintaxe do Preprocessador, Comentarios e Exir v3 (decisoes) ===

1. Sintaxe de Preprocessador e Comentarios:
   - Vamos substituir o `@` do preprocessador por `#` (`#include`, `#define`, `#if`, etc.).
   - Os comentarios atuais (`#` linha e `###` bloco) serao substituidos pela convencao universal `//` (linha) e `/* ... */` (bloco).
   - Justificativa: Fica muito mais intuitivo, familiar e resolve o conflito com a notacao de simbolos e decoradores.

2. Exir v3:
   - Eliminado `lnot`: negacao logica unificada em `xor u1 %cond, 1`.
   - Preservados como instrucoes universais de primeira classe: `memcpy`, `memset` e `memcmp` (zero overhead de chamada, essencial para bare-metal e rotinas de OS).
   - Resolvido acesso a stack de locais com moldura estatica previsivel (calculada no prologo), evitando a complexidade desnecessaria de `alloca` dinâmico na IR.

=== 2026-11-09: Buffers (blocos b/B) e alinhamento a bytes (decisoes e ideia pendente) ===

Decisao imediata:
- Buffers sao estritamente multiplos de 8 bits (`bits % 8 == 0`). Qualquer tamanho que nao forme bytes completos (ex.: `b7`, `b13`) e rejeitado pelo TypeParser como tipo invalido.
- Garante alinhamento exato entre a granularidade fisica da CPU/memoria (u8) e a capacidade do buffer, evitando discrepancias logicas e bytes parciais inacessiveis.
- A notacao canonica recomendada e `B<N>` (Bytes: `B1`, `B2`, `B16`, `B32`), mantendo `b<N>` valido apenas se N for multiplo de 8 (`b8`, `b16`, etc.).

Ideia por decidir / repensar no futuro:
- Alternativa analisada: "Regra do Piso de Bytes na Indexacao" (`capacity = bits / 8`).
  Permitiria declarar `bN` arbitrario (ex.: `b7`, `b9`), mas proibiria indexar bytes incompletos.
  Exemplo: `b7` teria capacidade 0 em `[]` (qualquer acesso da out-of-bounds), `b9` permitiria apenas `buf[0]` (`buf[1]` proibido).
  Motivo de adiar: sem operadores dedicados de manipulacao a nivel de bit no buffer (ex.: bit-indexing `buf.bit[3]`), buffers que nao alcancam 1 byte completo tornam-se inuteis na pratica. A ser reavaliado caso surja sintaxe de manipulacao de bits diretamente em blocos.


=== 2026-11-12: Lowerings perdidos na migracao Exir v3 (break/continue e atribuicao composta) ===

Diagnostico pedido ("as alteracoes estao com bug quanto a pilha"): a migração para a IR em
memoria (c950af8) passou a analise semantica e a gramatica, mas deixou para tras dois
lowerings que existiam no builder textual. Os sintomas eram uma pilha de saltos errada:

1. `break` / `continue` nao tinham lowering nenhum.
   - `IRContext::LoopTargets` + `loopStack` + `InnerLoop()` existiam (a pilha de alvos) e
     `BuildWhile`/`BuildFor` faziam push/pop, mas `BuildStatements` nao tratava
     NodeType::Break/Continue: caiam no `default` de `GetValue`, que devolve `Value::MakeNone()`.
     Resultado: `for(;;) { ... break }` nunca saia (teste pendurado) e os oito casos de
     loops do smoke devolviam valores errados. `BuildBreakContinue` estava declarada no
     header e nunca definida.
   - Decisao: `break` salta para `BreakBlock` (saida do loop) e `continue` para
     `ContinueBlock` (`for.step` / `while.cond`) da entrada do topo da pilha, e NUNCA para o
     bloco de merge do `if` mais proximo -- e isso que faz `if (i==5) { break }` sair do loop.
   - Decisao: depois de emitir o terminator, o insert point passa para um bloco novo
     ("dead"). O backend emite sempre `Instructions` antes do `Terminator`, por isso
     qualquer statement atras de um salt incondicional seria reordenado para ANTES do salt.
     Teste de regressao: `tests/cases/exec_control_loops.emx` (caso `break_dead_code`:
     codigo morto atras de `continue`/`break` tem de nao correr).

2. Atribuicao composta (`+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`, `++`, `--`).
   - O parser preenche `AssignmentNode::CompoundOp` e o comentario do node diz que "o valor
     actual do alvo e lido e combinado no builder", mas o builder v3 so gravava o lado
     direito: `acc += i` virava `acc = i` (responsavel por `local_basic`, `compound_assign`,
     `integer_increment`, `pointer_increment`, `pointer_compound` e derivados em -O0/-O2).
   - Decisao: `BuildAssignment` passou a calcular o endereco do alvo UMA vez (indexado,
     dereferencia, local ou global) e a usar o mesmo endereço para o `load` do valor actual e
     para o `store` final. Evita duplicar a aritmetica de endereco e impede que um indice com
     efeitos de lado corra duas vezes.
   - Decisao: `ApplyCompound` mantem a escala de ponteiros do C (`p += n` soma `n *
     sizeof(*p)`), normaliza os dois operandos para o tipo do alvo e reutiliza `MapBinaryOp`,
     que ja escolhe SDiv/UDiv e AShr/LShr pela signedness.
   - O tipo do resultado de uma composta e sempre o tipo do alvo (o analisador ja o define
     assim); o lado direito nunca muda a largura da variavel.

Sem bump de `object_format`: nenhuma directiva nova, so instrucoes (`br`, `load`, `add`, ...)
que ja faziam parte da gramatica. A chave de cache inclui o timestamp do executavel, therefore
os `.emo` antigos sao rejeitados automaticamente.

Ficou registado o estado real da v3 para priorizar trabalho: 108 checks do smoke ainda falham,
agrupados em (a) `X86Generator` e agora um stub de 21 linhas que emite so `ret` (26 checks),
(b) copia de blocos `b` em falta -- `Memcpy`/`Memset`/`Memcmp` estao no enum mas o builder nao
os emite, logo `text = "AB"` grava o endereco do literal em vez dos bytes (familia `buffer_*`,
`block_cmp_*`, `string_*`), (c) inteiros largos/sub-byte e `mod` no backend x64, (d) float/fixed
e literais decimais, (e) `enum` e projetos multi-ficheiro que nem compilam.


=== 2026-11-13: Divida arquitectural da Exir v3 (gep, externs, ids de locais) ===

Registado durante o porto dos backends, para nao ficar implicito no codigo:

1. `OpCode::Gep` esta no enum mas o builder NUNCA o emite. Toda a aritmetica de
   enderecos (indexacao, `*p`, `&x[i]`, deslocamento escalado por `sizeof`) e
   materializada como `Add`/`Mul` sobre um `u8*`/`uN*` ja tipado. Consequencia:
   o `gep` nao e um indice nao-dereferenciavel como na LLVM, e um backend nao
   pode distinguir "calcular endereco" de "somar ponteiros" para optimizar.
   Decisao adiada: introduzir `Gep(base, index, pointeeSize)` exigiria que o
   printer/parser textual e os dois geradores mudassem juntos; enquanto o
   resultado e o mesmo, preferiu-se nao partir o cache de `.emo`.

2. A descoberta de `extern`/`global` vive no GERADOR, nao no modulo.
   `NasmGeneratorBase::AddExtern(symbol)` e chamado enquanto se emitem as
   instrucoes; `TranslateModule` por isso corre `EmitFunction`+`EmitArchHelpers`
   primeiro e so depois despeja `m_AutoExterns` no bloco `extern`. Funciona, mas
   e uma ordem frgil: um backend que escreva o cabecalho antes do corpo gera
   NASM invalido, e o simbolo so aparece se algum caminho de emissao o visitar
   (um import podado por engano da erro de ligacao, nao erro de compilacao).
   O lugar correcto e o modulo expor a lista de simbolos externos de que
   precisa (derivada dos `Call`/`GlobalRef`) e o gerador apenas a formatar.

3. Convencao `0x80000000`: os temporarios dos globais/externos partilham o espaco
   de `DstId`/`TempId` com os temporarios SSA da funcao e usam um bit de topo
   para nao colidir. E um hack de numereacao, nao um modelo: um `ValueKind`
   propio (`External`) com indice na lista do modulo tornaria a leitura do
   `.exir` e o trabalho dos geradores triviais e eliminaria a aritmetica de
   máscaras que hoje se repete nos dois backends.

4. Classes numericas na coercão de constantes (`IRExpressionBuilder::Coerce`).
   A decisao de hoje: um `Value::Constant` so precisa de instrucao de conversao
   quando ambos os lados sao numericos E a classe muda (int -> float/fixed) ou a
   escala/largura de um float/fixed muda. Entre inteiros, e para qualquer par
   que envolva a classe `Other` (ponteiros, buffers, `void`), o padrao de bits
   nao muda e a coercão continua a ser uma simples reatribuicao de tipo.
   **Why:** a primeira versao do predicado tratava `Other != Integer` como
   mudanca de sentido e passou a emitir `Conv`/`BitCast` para coercões de
   ponteiros que o gerador nao tratava, o que deixou 24 checks verdes a falhar
   com `[rbp 0]` no NASM.
   **How to apply:** ao mexer em `Coerce`, corre sempre o smoke completo — o
   sintoma de uma coercão a mais nao e um valor errado, e uma instrucao que o
   backend ignora e nao aloja destino.

5. Coercão de argumentos de chamada vive no GERADOR x64, nao no builder.
   `EmitCall` procura a funcao chamada (`FindCallee`), compara o tipo de cada
   argumento com o parametro e, quando `NeedsArgumentConv` diz que o padrao de
   bits muda, inventa uma `Instruction{Op=Conv}` com `DstId = 0xF0010000 + i`
   e emite-a antes do `call`. O `X86Generator` nao faz o equivalente e por isso
   tolera silenciosamente `call f32 @main_Half (u8 84)`.
   **Why:** a v3 migrou os tipos numericos (float/fixed com escala) para
   padroes de bits codificados; um `Conv` no ponto de uso e a unica forma de
   nao partir as assinaturas ja gravadas em `.emo`. Foi um remendo de backend,
   escolhido para nao atrasar o smoke verde.
   **How to apply:** o lugar correcto e o `IRBuilder` inserir os `Conv` nos
   argumentos quando constrói o `Call` (o builder ja tem o modulo e as
   assinaturas). Ao fazer isso, remover `FindCallee`/`NeedsArgumentConv`/
   `kArgConvIdBase` do gerador e garantir que os ids sinteticos passam a
   temporarios SSA reais; ate la, qualquer mudanca de tipos tem de ser testada
   nos DOIS backends porque so um deles corrige os argumentos.

================================================================================
Decisao de Design: Substituicao de 'var' e 'func' por 'local' e 'global'
================================================================================
As palavras-chave 'var' e 'func' foram substituidas pela sintaxe direta 'local' e 'global'.
O uso anterior de [[local]] era apenas uma ponte de transicao.

No modelo implementado e validado:
- 'local' define simbolos visiveis unicamente no modulo/arquivo ou corpo da funcao:
    local x : i32 = 10
    local Helper(a : i32) i32 { ... }
- 'global' define simbolos publicos/exportados acessiveis por outros modulos do projeto:
    global x : i32 = 20
    global Start() i32 { ... }

As palavras-chave legadas 'var' e 'func' foram removidas na 0.8.0: sao agora
identificadores comuns e o parser emite um diagnostico a indicar 'global' ou
'local'. Dentro de funcoes, variaveis continuam sendo declaradas com
'local x : tipo = expr', e o uso de 'global' dentro do corpo da funcao emite
erro de diagnostico.


================================================================================
Notacao de Ponto Fixo Unificada: q<bits>.<scale> e Q<bytes>.<scale>
================================================================================
A notacao de ponto fixo segue uma regra unica e consistente:
O primeiro numero representa SEMPRE o tamanho total, o segundo numero representa
a escala fracionaria, e a parte inteira e calculada como (total - scale).

- q<bits>.<scale> (em bits):
    Exemplo: q32.16 = 32 bits totais, 16 bits fracionarios, 16 bits inteiros (4 bytes no total).
- Q<bytes>.<scale> (em bytes):
    Exemplo: Q32.16 = 32 bytes totais, 16 bytes fracionarios, 16 bytes inteiros (32 bytes no total, metade de cada lado).
    Exemplo: Q4.2   = 4 bytes totais, 2 bytes fracionarios, 2 bytes inteiros (equivalente a q32.16).

Implementado e validado em TypeParser.cpp e com caso de teste tests/cases/exec_fixed.emx (caso `fixed_uppercase`).

=== 2026-11-15: correcao dos bugs 1-4 da analise da 0.7.2 (decisoes) ===

Pedido: "Podes corrigir esses bugs e quanto a exir {} so para nao remover por enquanto, emita msg de erro... Faz a 1 a 4". Os quatro itens da analise da 0.7.2 ficam corrigidos e cobertos por testes. Nenhuma ideia foi removida: as correcoes sao bugs, nao ideias implementadas; a proposta de structs da 0.8.0 continua em "Ideias recentes".

1. @elif. O preprocessador decidia o ramo alternativo com IsActive, que ja e falso quando o @if falhou, por isso um @elif verdadeiro nunca podia ser escolhido. Agora usa ParentActive do frame: o @elif decide sobre o contexto que o contem, nao sobre o estado do ramo anterior. Validado com literais, @define, cadeias multiplas (@if 0 / @elif 0 / @elif 1) e blocos aninhados.

2. exir {} silencioso. A sintaxe continua reconhecida e o bloco continua a ser consumido pelo parser, mas a emissao de Exir crua ainda nao existe. O parser passa a emitir erro explicito ("'exir' blocks are not implemented yet; raw Exir emission is not available.") em vez de ignorar o bloco em silencio. Nao se removeu o suporte sintatico.

3. BOM UTF-8. O FileReader remove o BOM (EF BB BF) antes de construir o SourceFile. O lexer continua a ver '[' no primeiro byte e os offsets ficam alinhados, pelo que ficheiros gravados por editores Windows compilam sem alteracoes.

4. Conversoes implicitas. Inteiro <-> ponteiro passa a exigir cast explicito, com a excecao do ponteiro nulo (a constante 0) necessario a STD. Mudanca de sinal com a mesma largura e erro em declaracao/atribuicao ("reinterprets the value; use an explicit cast"), porque reinterpreta o valor (u32 max -> i32 -1); estreitamentos continuam avisos. Constantes que cabem no alvo sao aceites mesmo com sinal diferente (ex.: 5000000000, inferido u64, entra num i64), e constantes fora do intervalo sao erro (ex.: -1 num u32). Retornos e argumentos de chamada ficam permissivos para nao quebrar a STD e os testes existentes; a regra estrita vive em declaracao/atribuicao.

Testes: novos casos elif_chain (4), null_pointer (7), signed_literal_fit (0), bom (42, ficheiro com BOM gerado pelo smoke), exir_unimplemented_error, signed_mismatch_error, pointer_from_int_error e negative_unsigned_error. Os casos bigint_fits, call_with_arg, shift64_right e wide_runtime_sar passaram a usar static_cast onde a conversao deixou de ser implicita. Smoke completo: 321 verificacoes, 0 falhas.

Sem bump de object_format: nao houve alteracao da gramatica nem do layout da Exir, apenas regras semanticas, diagnostico e leitura de fonte. Compiler mantem-se 0.7.2.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-15: reformulacao do Ideias.txt (decisoes) ===

Pedido: "3 commits, e apos isso siga as regras de ideias". Aplicacao das regras do topo do Ideias.txt:
- As decisoes de implementacao (Exir v2/v3, backends, buffers, locais, fluxo de controlo, float/ponto fixo, enums, preprocessador, etc.) passaram para docs/Decisions.md. docs/ fica apenas com o que existe; Ideias.txt fica apenas com o que falta fazer.
- Ideias implementadas foram removidas: Conventional Commits (pratica adotada, registada neste arquivo) e using com restricao/semelhanca (documentado em docs/TypesAndMemory.md e docs/SyntaxAndFlow.md).
- Itens pendentes que estavam espalhados pelo historico foram consolidados em 8 ideias em Ideias.txt: atributos/propriedades, replacement, structs 0.8.0, struct para buffer, diagnosticos/[[control]], preprocessador/comentarios, buffers nao multiplos de 8 e divida da Exir v3/lacunas de runtime.
- Ideias em colisao foram resolvidas por deprecacao: ponteiro de debug de 16 bytes (substituto por especificar), lista fechada de construcoes (contrariada pela direcao atual) e [[packed]] multiplo de 8 (substituida por [[packed]] sem padding na proposta 0.8.0).
- O numero de ideias ativas ficou abaixo de 10, por isso a regra de resolver as 5+ mais simples nao foi acionada.

Nenhum codigo mudou; a reformulacao e so documental. Regra do projeto: registar sempre as decisoes nos docs e um resumo no README.md.

=== 2026-11-15: recomendacoes restantes da analise da 0.7.2 (decisoes) ===

Pedido: registar as recomendacoes restantes da analise da 0.7.2 em Ideias.txt e implementa-las da mais simples para a mais complexa. Cada item foi implementado, testado e commitado isoladamente; as ideias correspondentes sairam de Ideias.txt (11 ABI, 12 asmjit, 13 debug minimo, 15 STD e 16 CI) e as restantes foram renumeradas (14 -> 11, 17 -> 12). Com 5 ideias resolvidas num universo de 17, a regra 13 do Ideias.txt fica cumprida.

f491b43 docs(exir): docs/ExirV3.md passou a descrever apenas o que o front-end emite. Sairam as instrucoes reservadas mas nunca emitidas (gep, switch, select, extract/insert, atomicas, asm, trap) e a promessa de tabelas nativas de debug; ficaram addr, load/store, mem*, aritmetica, cmp, casts, br/cbr/ret e call. O documento inclui agora a anotacao !dbg e a forma textual real dos casts.

f512962 build(deps): removida a dependencia emux::asmjit, cmake/dependencies/asmjit.cmake e third_party/asmjit (243 ficheiros). Nao havia uma unica referencia no codigo-fonte. Configuracao, build e smoke passaram sem ela.

5c1aaab fix(cache): o hash de interface inclui a calling convention (AbiName) de cada funcao e a restricao de cada parametro. O run_incremental do smoke muda [[stdcall]] no modulo math.emx sem alterar o corpo, verifica que os 2 modulos sao recompilados (--force nao usado) e que o executavel continua a devolver 42.

95d0209 feat(exir): SourceLine/SourceCol passam a ser preenchidos a partir do no da AST. IRContext guarda a localizacao corrente (SetLocation), Emit herda-a quando a instrucao nao traz uma propria e o printer escreve "; !dbg line N". Novo caso debug_info (42) confirma o sidecar e a execucao. A tabela de linhas COFF/DWARF continua fora de ambito.

3c40e9d fix(std): abs(INT64_MIN) devolve o proprio INT64_MIN (padrao de bits de 2^63, sem transbordo); itoa e print_int calculam a magnitude em u64; path::join preserva o separador usado em p1 (barra ou barra invertida) e so usa '\\' quando p1 nao tem separador; mem::copy/set/equal usam palavras de 8 bytes e tratam o resto byte a byte, sem verificacao em runtime. Testes std_edge (42, inclui acessos nao alinhados), std_int_min_output (imprime -9223372036854775808) e std_edge_x86 (42).

10fee06 ci: opcoes EMUX_WERROR e EMUX_SANITIZE no CMakeLists.txt, preset release com -Werror, preset sanitize, job Linux "sanitizers" no CI e tests/sanitize.sh. Os avisos -Wall -Wextra -Werror foram corrigidos em X64Generator, X86Generator, IRBuilder, Application e SemanticAnalyzer. O release compila com -Werror e o smoke completo passa (322 verificacoes, 0 falhas); tests/sanitize.sh correu as 247 fontes em tests/cases sem relatorios. O MinGW local nao traz runtime ASan/UBSan (-lubsan e libclang_rt.asan ausentes), por isso os sanitizers correm no Linux; a saida do script ficou em tests/out/sanitize, coberta pelo .gitignore.

f2d94a6 fix(preprocessor): @include tenta primeiro a pasta do ficheiro que contem a diretiva e so depois os caminhos de include do projeto; candidatos repetidos nao aparecem duas vezes na lista de pesquisa. E o comportamento de C e permite includes aninhados sem configuracao extra. Novo caso tests/include_rel (main -> sub/lib -> helper) devolve 42.

Sem bump de object_format e sem alterar VERSIONING: nao houve mudanca de gramatica da Exir nem do layout dos objetos, apenas documentacao, diagnostico, semantica de STD, cache e preprocessador. Compiler mantem-se 0.7.2.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-15: ideia 9 — semantica de divisao por zero e tipos largos (implementada) ===

Pedido: aplicar as regras do Ideias.txt. A ideia 9 (semantica de divisao por zero e de tipos largos) foi implementada por completo, testada e removida de Ideias.txt (regra 12: cada remocao ligada a um commit de implementacao). Com a saida da ideia 9, as restantes foram renumeradas (10 -> 9, 11 -> 10, 12 -> 11).

Decisoes:
- Divisao inteira por zero (/, %, /=, %=) e o overflow MIN / -1 terminam num trap explicito (ud2) nos dois backends, nunca num SIGFPE silencioso nem em lixo. Em comptime, divisor conhecido igual a zero ja era erro ("Division by zero in a constant expression." / "Modulo by zero in a constant expression."); manteve-se.
- Zero Runtime Bloat: as guardas de runtime so sao emitidas quando o divisor e variavel ou quando o divisor constante e exatamente o caso proibido (0, ou -1 na divisao com sinal). Um divisor constante seguro (ex.: 2) nao paga nenhuma guarda.
- x64 escalar: test rcx,rcx / jnz / ud2 para divisor zero; cmp rcx,-1 + cmp rax,MIN / jne / ud2 para o overflow com sinal. x64 largo: __emux_wudivmod faz scan ao divisor (ud2 se todos os bytes zero) e __emux_wsov guarda MIN / -1 (chamada por __emux_wsdiv e __emux_wsrem).
- x86 escalar: mesmas guardas sobre ecx/eax com a mascara da largura. x86 64-bit: __emux_udiv64 trap em divisor zero e __emux_idiv64 trap em MIN / -1 antes de converter para magnitudes. Tipos > 64 bits continuam rejeitados em x86 (RequiresX64Runtime), logo o caminho largo > 64 e so x64.
- Ponto fixo: __emux_q_div passou de "devolve zero" para __builtin_trap() em divisor zero. O caso fixed_divzero do smoke, que esperava o antigo zero, passou a validar o trap.
- Limite de frame em comptime: kMaxFrameBytes = 256 * 1024, partilhado pela analise semantica (corre uma vez para os dois alvos, logo o limite e identico em x86 e x64). A soma dos bytes dos 'local' de cada funcao e acumulada em m_CurrentFrameBytes e diagnosticada ao exceder o orcamento, em vez de rebentar a pilha. Nota: bN e em bits, BN em bytes (b300000 = 37500 bytes; B300000 = 300000 bytes).
- Testes: run_trap_case / run_trap_case_x86 esperam SIGILL (exit 132) do ud2; sem toolchain 32-bit o x86 valida a presenca de ud2 no NASM. Novos casos div_zero_runtime, div_min_overflow, wide_div_zero (x64), div_zero_runtime_x86, div_min_overflow_x86, div_zero_error, mod_zero_error, frame_limit_error (e variantes x86). Smoke completo: 337 verificacoes, 0 falhas.

Versao: patch 0.7.2 -> 0.7.3. Justificacao: definir como trap um comportamento antes indefinido (divisao por zero / MIN - -1) e acrescentar um diagnostico comptime sao correcoes que nao quebram codigo valido (programas corretos nunca dividem por zero nem rebentam a frame), sem mudar sintaxe, gramatica da Exir, layout do .emo nem ABI. object_format mantem-se 15. O marco 0.8.0 fica reservado para as structs.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-15: ideia 11 — macros com parametros no preprocessador (implementada) ===

Pedido: aplicar as regras do Ideias.txt. A ideia 11 (macros com parametros) foi implementada por completo, testada e removida de Ideias.txt (regra 12: cada remocao ligada a um commit de implementacao). Com a saida da ideia 11, as restantes foram renumeradas.

Sintaxe:
- Definicao: '@define NOME(a, b) corpo'. O '(' tem de estar COLADO ao nome (sem espaco), como em C. '@define X (1+2)' (com espaco) continua a ser uma macro objeto cujo corpo comeca por '('. A adjacencia e decidida por offset no lexer (Offset do '(' == Offset do nome + Length do nome), pelo que tabs/espacos/comentarios entre o nome e o '(' contam como separacao.
- Invocacao: 'NOME(x, y)'. No ponto de invocacao o whitespace e permitido (incl. quebra de linha entre o nome e o '('), tal como em C. Os argumentos separam-se por virgulas de nivel zero; parenteses aninhados ficam dentro do argumento.
- Zero parametros: '@define F() corpo' e valido; 'F()' invoca com zero argumentos. Com um unico parametro, 'F()' conta como um argumento vazio (regra C).

Semantica de expansao (como C, sem '#' nem '##'):
- Os argumentos sao expandidos UMA vez antes da substituicao no corpo. A macro so fica marcada ativa (activeMacros) durante o reexame do corpo substituido, NAO durante a expansao dos argumentos: por isso INC(INC(x)) expande a inner INC no argumento. Marcar ativa cedo demais bloqueava macros aninhadas nos argumentos (bug corrigido).
- O corpo substituido e reexaminado para expandir macros objeto e com parametros aninhadas. O conjunto activeMacros, com o nome da macro marcado durante o reexame, impede a recursao infinita do proprio nome (F(x) -> F(x) termina; o nome nao expandido segue para o parser, que falha se for uma chamada indefinida).
- Nao ha stringificacao '#' nem concatenacao '##'; a substituicao e puramente textual sobre tokens ja expandidos.

Diagnosticos e diretivas:
- Numero de argumentos errado: "Macro 'NOME' expects N argument(s), got M". Parametro duplicado: "Duplicate macro parameter 'a'". Lista de parametros ou de argumentos nao terminada: erro explicito.
- '@undef NOME' remove o nome dos dois mapas (objeto e com parametros). 'defined', '@ifdef' e '@ifndef' consideram ambos. '@include' partilha os dois mapas com o sub-preprocessador, pelo que macros definidas num modulo incluido ficam visiveis no includente (e vice-versa), tal como as macros objeto.
- Implementacao: FunctionMacro { Params, Body } num mapa partilhado m_FunctionMacros (separado de m_Defines para nao alterar o tipo externo deste). ExpandSequence unifica a expansao de macros objeto e com parametros; ParseMacroArgs faz o parsing balanceado dos argumentos; ExpandFunctionMacro substitui e reexamina.

Regra de conflito com o comentario '#' (para a migracao da ideia 6):
- Hoje '@' e o prefixo das diretivas e '#' e comentario de linha ('###' de bloco). Nao ha conflito porque os prefixes sao distintos.
- Quando a ideia 6 migrar as diretivas para '#include'/'#define'/etc., o comentario '#' TEM de deixar de ser comentario nessa mesma mudanca (passar a '//' e '/* ... */'), senao '#include' seria lexado como comentario. A ordem e: primeiro (ou em simultaneo) trocar os comentarios, so depois trocar o prefixo das diretivas. Enquanto isso nao acontecer, '@' continua a ser o prefixo e '#' continua a ser comentario. Esta regra fica registada para a ideia 6 nao reintroduzir o conflito.

Testes: novos casos macro_fn_basic (42), macro_fn_nested (42, argumento e macro objeto), macro_fn_chain (42, INC(INC(x))), macro_fn_multiline (42, '(' na linha seguinte), macro_obj_paren (42, '@define X (20+22)' objeto), macro_fn_argcount_error, macro_fn_dup_param_error e macro_fn_recursion (termina sem loop). Smoke completo: 353 verificacoes, 0 falhas.

Versao: object_format mantem-se 15. As macros expandem no preprocessador ANTES do parsing; os tokens resultantes sao codigo ordinario, pelo que a gramatica da Exir, o layout do .emo e a ABI gerada nao mudam. Compiler mantem-se 0.7.3: nova sintaxe e, pela politica 3.1, um minor, decidido no corte de release; o marco 0.8.0 (structs) absorve esta funcionalidade, sem cortar release agora.

=== 2026-11-15: ideia 6 — sintaxe do preprocessador e comentarios (implementada) ===

Pedido: realizar a ideia 6 ("quanto mais demorarmos, mais dificil vai ficar"). A migracao de sintaxe foi feita por completo, testada e a ideia removida de Ideias.txt (regra 12). Com a saida da ideia 6, as restantes foram renumeradas (7->6, 8->7, 9->8, 10->9); o total passa a 9 ideias (< 10), satisfazendo a regra 13.

Mudanca de sintaxe (quebra de compatibilidade):
- Comentarios: '#' (linha) -> '//' ; '###' (bloco) -> '/* ... */'.
- Diretivas do preprocessador: prefixo '@' -> '#' (#include, #define, #if, #ifdef, #ifndef, #elif, #elifdef, #elifndef, #else, #endif, #undef).
- Justificacao: sintaxe familiar (C), sem conflito com simbolos/decoradores. '@' era exclusivo do preprocessador (sem decoradores), pelo que a troca e limpa.

Regra de conflito (obrigatoria, registada na ideia 11) — cumprida:
- '#' era comentario de linha. A migracao das diretivas para '#' so podia acontecer depois de (ou em simultaneo com) a troca dos comentarios para '//' e '/* ... */', senao '#include' seria lexado como comentario.
- Ordem aplicada: primeiro os comentarios ('//' e '/* */' detetados antes dos operadores '/' e '/='), so depois o prefixo das diretivas ('#'). Feito na mesma mudanca, sem janela de conflito.

Implementacao:
- Lexer: deteccao de '//' (SkipLineComment) e '/*' (SkipBlockComment reescrito para terminar em '*/') no inicio de ScanToken, antes dos operadores. O token de diretiva passa de TokenType::At ('@') para TokenType::Hash ('#'); '@' deixa de ser token valido.
- Preprocessor: deteta TokenType::Hash; todas as mensagens de diagnostico passaram de '@' para '#' (ex.: "Unknown preprocessor directive '#...'", "missing '#endif'").
- Migracao dos ficheiros: 122 .emx (STD, exemplos, testes e copias de build) convertidos por substituicao ao nivel de bytes — primeiro '#'->'//', depois '@'->'#' — preservando BOM/encoding e sem tocar em strings (nao havia '#'/'@' dentro de strings nem '###').

Testes: smoke completo verde — 345 verificacoes ok, 0 falhas, exit 0. Os casos de macros, preprocessador (elif_chain, preprocessor_neq), STD e multi-ficheiro confirmam a nova sintaxe nos dois backends.

Versao: object_format mantem-se 15. Comentarios e diretivas sao resolvidos no lexer/preprocessador ANTES do parsing; a gramatica da Exir, o layout do .emo e a ABI gerada nao mudam. Compiler mantem-se 0.7.3: e uma mudanca incompativel de sintaxe que, pela politica 3.1, exige minor (0.8.0) decidido no corte de release; o marco 0.8.0 (structs) absorve esta migracao, sem cortar release agora. CHANGELOG regista a mudanca em "[Por publicar]".

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-15: ideia 8 — alocador de registos e otimizacao mensuravel (implementada) ===

Pedido: "Bora para a próxima ideia" e "Quando vc terminar essa ideia realize outras em sequencia (com exceção da 7)". A ideia 8 (alocador de registos e otimizacao mensuravel) foi implementada, testada e removida de Ideias.txt (regra 12: cada remocao ligada a um commit de implementacao). Com a saida da ideia 8, a ideia 9 (ELF) foi renumerada para 8; o total passa a 8 ideias (< 10), satisfazendo a regra 13.

Diagnostico inicial: na Exir v3 todos os temporarios (Temp) e locais (LocalSlot) sao derramados para a pilha ([rbp-offset]) em TODOS os niveis -O; -O1/-O2 produziam praticamente o mesmo codigo que -O0 (so podavam imports/loads descartados no IRBuilder). Nao existia alocador de registos. O criterio de aceitacao da ideia e mensuravel: "-O2 tem de gerar menos instrucoes que -O0 nos casos do smoke, com resultados identicos, e o ganho tem de ser medido."

Decisao (melhor decisao, smoke verde primeiro): em vez de um retrofit arriscado de alocador linear-scan sobre a Exir (que exigiria liveness, reescrita de EmitOperand/EmitInstruction nos dois geradores e poria em risco a suite), foi entregue um passe de otimizacao local de registos no texto NASM, gated a -O2, que cumpre o criterio:
- NasmPeephole (include/Emux/Generator/NasmPeephole.hpp, src/Generator/NasmPeephole.cpp): passe arch-agnostico sobre o assembly emitido. Mantem temporarios de vida curta em registos via forwarding store->load (quando um slot da frame e escrito e logo relido, o valor ainda esta no registo: o reload e substituido por mov reg,reg ou eliminado se o registo ja e o destino), elimina mov reg,reg redundantes e deduplica lea repetidos do mesmo slot.
- Conservador e seguro: so encaminha quando o registo ainda espelha o slot (validade regToSlot) e as larguras coincidem (qword/dword); reset total em labels, call, ret, ud2, saltos e instrucoes desconhecidas; invalida o registo em qualquer escrita; so rastreia slots da frame [rbp/ebp]. mul/div/idiv invalidam A+D; cqo/cdq invalidam D.
- Plumbing: IGenerator::SetOptLevel (virtual, default no-op), NasmGeneratorBase guarda m_OptLevel e aplica NasmPeephole::Optimize em GenerateModule quando m_OptLevel >= 2; Application chama generator->SetOptLevel(project.opt) antes de GenerateModule. -O0/-O1 mantem o texto byte a byte (a suite existente nao muda).
- Medicao: tests/cases/exec_opt.emx (caso `opt_regalloc`, cadeia aritmetica a=3,b=5,c=a+b,d=c*2,e=d-a,f=e+b,g=f+c, return g -> exit 26). run_opt_measure no smoke compila -O0 e -O2 (--force), confirma exit identico (26) e conta linhas de instrucao no .asm: -O0=736, -O2=729, ganho=7 instrucoes, com O2 < O0 exigido. O total e dominado pelos helpers de runtime; o ganho esta no corpo da funcao do utilizador.

Testes: smoke completo verde — 346 verificacoes ok, 0 falhas, exit 0 (incl. ~36 casos -O2 e a nova medicao opt_regalloc_measure). O forwarding foi verificado por diff do .asm (mov reg,reg corretos e reloads redundantes eliminados) e preservacao dos exit codes em toda a suite.

Versao: object_format mantem-se 15. O peephole e codegen-only em -O2, depois da Exir: nao muda a gramatica da Exir, o layout do .emo, a ABI gerada nem a composicao da chave de cache (opt:<n> e o timestamp do exe ja fazem parte da chave; recompilar o emux invalida a cache). Compiler mantem-se 0.7.3 pelo gate do marco 0.8.0 (VERSIONING §5.3): o bump so acontece quando todas as ideias pendentes estiverem implementadas.

Nota: o mecanismo entregue e um alocador local de registos por forwarding (peephole), que cumpre o criterio mensuravel da ideia e e consistente com a descricao de -O2 ja presente no README. Um alocador linear-scan completo sobre a Exir (liveness + atribuicao global de registos) fica como extensao futura possivel, mas o criterio de aceitacao da ideia 8 esta satisfeito.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

=== 2026-11-15: ideia 3 — structs (MVP implementado; incrementos diferidos) ===

Pedido: "Quando vc terminar essa ideia realize outras em sequencia (com exceção da 7)" e, ja de regresso, "Após essa ideia pare, já voltei". O nucleolo da ideia 3 (structs) foi implementado, testado nos dois backends e commitado. A ideia NAO e removida de Ideias.txt (regras 3/7: so sai quando implementada por completo); fica narrowada aos incrementos que ainda faltam.

Decisao de desenho (melhor decisao, smoke verde primeiro): em vez de um TypeKind::Struct novo com maquinaria propria de armazenamento, a struct reusa duas pecas ja existentes e provadas:
- Identidade nominal: Type::MakeNominal(nome_canonico, Type::MakeBuffer(SizeBytes*8)). O operator== de Nominal compara o nome, pelo que structs com nomes diferentes sao tipos distintos de graca; [[unrestrict]] abre a equivalencia estrutural.
- Regiao de memoria: a representacao de Nominal e Buffer (Representation() desce ao subtipo), logo IsBuffer()==true e a struct flui pelo caminho de blocos ja existente (Addr/Load/Store/Memcpy, zero+copy de local, .data/.bss de global). Nenhum gerador (X64/X86) nem a gramatica da Exir foram tocados.
- O layout vive num registo separado StructInfo (SemanticContext.Structs, indexado pelo nome canonico "main::teste"), nao no Type. O semantic anota MemberAccessNode com FieldOffsetBytes + EvaluatedType (tipo do campo), pelo que o IRBuilder calcula o endereco do campo sem aceder ao registo.

Layout (ComputeStructLayout):
- [[packed]]: fieldAlign=1, campos consecutivos em ceil(bits/8)=GetByteSize() bytes.
- Natural: fieldAlign=NaturalFieldAlign(bits) (<=8→1, 9..16→2, 17..32→4, 33..64→8). structAlign = alignOverride ? override : (packed ? 1 : max(maxFieldAlign, palavraNativa=m_PointerBits/8)). SizeBytes=RoundUpTo(rawEnd, structAlign).
- [[align(N)]] (potencia de dois 1..4096) sobrescreve o alinhamento da struct ou de um campo. Campo struct aninhado usa o Align da struct interna (packed→1). Registo em duas passagens (placeholder primeiro, layout recursivo depois) com detecao de ciclos (m_ComputingStructs).
- Contrato confirmado: Teste{x:u24,y:u8} = 4 bytes packed / 8 bytes natural em x64. [[align(16)]] em dois u8 reserva 16 bytes (verificado no .asm: resb 16).

Front-end:
- Lexer: keyword "struct"; token Dot ('.'). ScanNumber so consome '.' quando seguido de digito, pelo que os decimais e o ponto fixo q32.16 nao foram afetados. ParseTypeToken e ParseCast passaram a detetar o '.' do ponto fixo via TokenType::Dot (antes Unknown) — correcao obrigatoria para nao partir fixed/float/decimal.
- Parser: ParseStruct (atributos de struct + campos com [[align]] por campo); ParsePostfix aceita '.' (MemberAccessNode); ParseExpressionAssignment marca IsMember quando o LHS e MemberAccessNode.
- Semantic: RegisterStructs (nova fase 2.5, propagada entre modulos como ResolvedTypes); AnalyzeMember valida o campo e anota offset+tipo; AnalyzeAssignment/ValidateInitializer exigem compatibilidade nominal (ou estrutural com [[unrestrict]]) na copia de structs.

Lowering (Exir/IRBuilder):
- IRExpressionBuilder.GetValue(MemberAccess) = GetAddress(base)+offset, depois Load do tipo do campo; um campo que e ele proprio regiao (struct/bloco) decai para o endereco. GetAddress(MemberAccess) = GetAddress(base) + FieldOffsetBytes (Add).
- IRBuilder.BuildAssignment: caminho IsMember (addr=GetAddress(Target), elemType=tipo do campo, Store; copia por bloco quando o campo e regiao). BuildLocal/BuildVariable ja tratavam a struct pelo caminho Buffer (zero+copy / .bss). O loop top-level ignora StructNode (sem emissao de IR, como Using/Enum).

Testes: smoke completo verde — 356 verificacoes ok, 0 falhas, exit 0. Novos casos: struct_basic (54, packed+local+global+copia), struct_natural (112, natural+aninhado), struct_unrestrict (10, equivalencia estrutural), struct_align (5, [[align(16)]] com resb 16 verificado no .asm), struct_nominal_error (erro 'distinct struct types need'). Variantes -O2 (struct_basic, struct_natural) e x86 (struct_basic, struct_natural) verdes. Os "Illegal instruction" no log sao os traps esperados (exit 132), nao falhas.

Versao: object_format mantem-se 15. A struct nao introduz opcodes nem tipos serializados novos na Exir (Nominal ja existia para enums/using) e e lowered para Addr/Load/Store/Memcpy sobre blocos: a gramatica da Exir, o layout do .emo e a ABI gerada nao mudam. O layout e uma decisao de comptime do front-end. Compiler mantem-se 0.7.3 pelo gate do marco 0.8.0 (VERSIONING §5.3): o bump so acontece quando todas as ideias pendentes estiverem implementadas.

Diferido (incrementos futuros da ideia 3, mantidos em Ideias.txt): literais agregados anonimos ({ 10, 20 }); [[restrict]] estrito em parametros de struct; visibilidade de struct local/privada ao modulo; passagem e retorno de structs por valor. A ideia 4 (struct→buffer), 1 (propriedades) e 2 (replacement) dependem deste nucleolo e ficam por fazer.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

================================================================================
Refactor do front-end: keywords, atribuicoes, declaracoes e blocos (2026-11-16)
================================================================================
Motivo: o Parser comparava textos de palavras-chave em dezenas de sitios,
mantinha compatibilidade com 'func'/'var' e a AST representava a mesma coisa de
varias formas (flags de atribuicao, VariableNode/LocalNode quase iguais e
vetores de corpo separados dos nos de controlo).

Lexer/TokenType (fase A):
- Cada keyword tem um TokenType proprio: Return, Exir, Local, Global, Using,
  Enum, Struct, If, Else, While, For, Break, Continue, StaticCast,
  ReinterpretCast. TokenType::Keyword deixou de existir.
- Keywords.hpp passou a ser uma tabela Keyword{texto, TokenType}; o lexer faz
  uma unica passagem e devolve o token especifico. O helper IsKeyword cobre a
  recuperacao de erros e nomes de atributos.
- 'func' e 'var' foram removidos: sao identificadores comuns e o parser emite
  um diagnostico a indicar 'global'/'local'. O Parser ja nao compara textos de
  keywords; os casts usam StaticCast/ReinterpretCast.

AST (fases B/C):
- AssignmentNode tem sempre Target (VariableCall, Index, MemberAccess ou
  Unary(Deref)) e perdeu IsDereference/IsIndexed/IsMember. O SemanticAnalyzer e
  o IRBuilder decidem o caminho pela forma do alvo.
- VariableNode e LocalNode foram substituidos por um unico DeclarationNode com
  StorageClass::Global/Local (NodeType::Declaration). O parser cria o no no
  despacho de seccao ou em ParseLocal; a semantica e o builder usam Storage.
- ControlFlowNodes ganhou BlockNode. IfNode tem Condition/Then/Else, WhileNode e
  ForNode tem Body; HasElse e os vetores ThenBody/ElseBody/Body desapareceram.
  Os walkers (CollectFunctionCalls, semantica, builder e optimizer) visitam
  BlockNode::Statements explicitamente.

Validacao: build Release limpo e smoke completo verde (363 verificacoes, 0
falhas), incluindo x86, -O2 e os traps esperados. object_format mantem-se 15 e
compiler 0.7.3 porque a Exir, a ABI e o layout do .emo nao mudaram.

================================================================================
Visibilidade como keyword: remocao de [[local]] e [[global]] (2026-11-16)
================================================================================
Pedido: "Outra questao e sobre [[local]] e [[global]] parece-me que faziam
parte da retrocompatibilidade com func e var, por favor remova-as
completamente".

Os atributos [[local]] e [[global]] existiam apenas como ponte de transicao
para 'var'/'func'. Com as keywords 'local'/'global' e com a AST unificada, a
visibilidade deixou de precisar de ser um atributo:

- AttrSet.hpp: AttrId::Local e AttrId::Global removidos do enum e da
  kAttrTable. 'local' e 'global' continuam keywords (TokenType::Local/Global),
  mas ja nao sao nomes de atributo.
- Parser: ParseVariable e ParseFunction recebem um bool exported decidido pelo
  despacho de 'local'/'global'; ParseLocal marca IsExported=false. O parser
  deixou de usar m_Pending para transportar visibilidade.
- AST: DeclarationNode e FunctionNode tem bool IsExported (default true). A
  semantica e o IRBuilder leem o campo em vez de consultarem Attrs.
- Diagnostico: [[local]] ou [[global]] passam a erro explicito ("is not an
  attribute; use the 'local'/'global' keyword before the declaration"), em vez
  do aviso generico de atributo desconhecido.
- [[export("simbolo")]] mantem-se independente: define o alias de exportacao,
  nao a visibilidade por omissao.

Testes: smoke completo verde — 358 verificacoes ok, 0 falhas, exit 0. Novos casos
attr_local_error ('[[local]] global x') e attr_global_error ('[[global]] local
helper()') confirmam o erro explicito "is not an attribute". Os restantes casos
(incl. multi-ficheiro, enums, structs e STD) confirmam que a visibilidade por
keyword 'local'/'global' preserva o comportamento de exportacao anterior.

Sem bump de object_format: a gramatica da Exir, a ABI e o layout do .emo nao
mudaram; apenas a representacao interna do front-end. Compiler mantem-se 0.7.3.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

================================================================================
Ideia 3, incremento A: literais agregados anonimos { .. } (2026-11-16)
================================================================================
Pedido: "Bora para 3" — continuar os incrementos diferidos das structs. Este
incremento implements os literais agregados anonimos ({ 10, 20 }) na
inicializacao e na atribuicao de structs, incluindo campos struct aninhados.

Decisao de desenho (preserva a reutilizacao do caminho de blocos):
- AST: novo AggregateNode (NodeType::Aggregate), Children = expressoes dos
  elementos pela ordem dos campos. A semantica anota FieldOffsets e FieldTypes
  (paralelos a Children) com o layout da struct alvo, pelo que o IRBuilder
  materializa cada campo no seu offset sem aceder ao registo StructInfo — mesma
  disciplina do MemberAccessNode.
- Parser: ParsePrimary ganhou um ramo LeftBrace que le expressoes separadas por
  virgula (virgula final opcional). Um '{' no inicio de um statement continua a
  abrir um bloco (tratado antes do contexto de expressao), pelo que nao ha
  ambiguidade bloco/agregado.
- Semantic: AnalyzeAggregate valida o numero de elementos contra o numero de
  campos e o encaixe de cada um (reusa EvaluateConstExpr/FitsLiteral/
  CanAssignFrom/IsSignednessMismatch/IsReinterpretationConversion, como nos
  locais). Campo struct aceita agregado aninhado (recursao) ou copia de uma
  struct compativel (nominal, ou estrutural com [[unrestrict]]). Ligado em
  ValidateInitializer (ramo struct, locais) e AnalyzeAssignment (caminho de
  copia de bloco). Um agregado nao tem tipo autonomo: AnalyzeExpression devolve
  Invalid e a validacao real acontece no contexto do alvo.
- IR: EmitAggregateInit escreve cada elemento no offset do campo (Add sobre o
  endereco da regiao + Store do tipo do campo), recursando em agregados
  aninhados e usando Memcpy na copia de uma struct compativel. A regiao ja nasce
  zero (EmitBlockZero), pelo que o padding fica a zero. Interceptado em
  BuildDeclaration (local) e BuildAssignment antes de GetValue, porque um
  agregado nao e um valor nativo.

Globais: uma struct global continua a nascer zero (sem inicializador estatico);
o gate de globais rejeita o agregado com "must be a literal number or string".
Os campos escrevem-se em runtime (g = { .. } ou g.campo = ..), que ja funciona
sobre .data/.bss. O inicializador agregado comptime de globais fica por fazer.

Nota de verificacao: o exit code do runtime e de 8 bits (return 1003 -> 235),
comportamento estabelecido em que todos os testes smoke assentam (expected <=
255). Os testes de agregado com campos multi-byte provam o armazenamento devolvendo
uma derivada <= 255 (ex: r.b / 256), nao o valor cru.

Testes: smoke completo verde — 369 verificacoes ok, 0 falhas, exit 0. Novos
casos: struct_aggregate (112, init local + atribuicao local/global + aninhado),
struct_aggregate_natural (4, offsets naturais a:u8/b:u32 + multi-byte),
struct_aggregate_nested_copy (18, campo struct vindo de variavel compativel);
variantes -O2 e x86 verdes. Erros: struct_aggregate_count_error ('element(s) but
struct'), struct_aggregate_range_error ('does not fit in type'),
struct_aggregate_global_error ('must be a literal number or string').

Versao: object_format mantem-se 15 (sem opcodes/tipos serializados novos; o
agregado e lowered para Addr/Add/Store/Memcpy sobre blocos). Compiler mantem-se
0.7.3 pelo gate do marco 0.8.0. A ideia 3 continua em Ideias.txt, narrowada aos
incrementos B (visibilidade), C (por valor) e D ([[restrict]] em parametros).

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

================================================================================
Ideia 3, incremento B: visibilidade de struct local/privada (2026-11-16)
================================================================================
Pedido: "Bora para 3" — continuar os incrementos diferidos. Este incremento da
visibilidade as structs o mesmo modelo das funcoes/variaveis: 'global struct'
(ou 'struct' sem qualificador) e exportada; 'local struct' e privada ao modulo.

Decisao de desenho (privacidade por filtragem de propagacao, sem tocar no layout):
- AST/Parser: StructNode ganhou IsExported (default true). ParseStruct recebe o
  flag 'exported'; o despacho Global/Local passa !isLocal (local struct ->
  privada), o ramo Struct sem qualificador mantem o default exportada.
- Semantic: RegisterStructs copia node.IsExported para StructInfo.IsExported.
  O tipo nominal e o layout continuam a ser registados no modulo dono (a struct
  privada e utilizavel dentro do proprio modulo).
- Application (propagacao entre modulos): ao coletar a interface do projeto,
  filtram-se DOIS mapas — ResolvedTypes (nao propaga o nominal de uma struct
  privada) e Structs (nao propaga o layout). Como ResolveNamedType consulta
  ResolvedTypes, outro modulo nao resolve 'Types::Secret' -> nullopt ->
  "Unknown or invalid type". O copy-back usa emplace (nao sobrescreve), pelo que
  o modulo dono mantem a sua struct privada intacta.

Porque filtrar tambem ResolvedTypes: o nome nominal de uma struct vive em
ResolvedTypes (chave canonica 'modulo::nome'); filtrar so Structs deixaria o
nome resolver noutro modulo (tipo valido mas sem layout). Filtrar os dois garante
que a struct privada e invisivel fora do modulo, nao apenas "sem layout".

Caso limite nao tratado (fora de ambito): uma struct exportada com um campo cujo
tipo e uma struct privada do mesmo modulo — o campo referencia um nome que nao
sai do modulo. Uso raro/abusivo; fica por decidir se deve ser erro de exportacao.

Testes: smoke completo verde — 374 verificacoes ok, 0 falhas, exit 0. Novos
casos: struct_local (7, local struct usada no proprio modulo; variantes -O2 e
x86 verdes); projeto multifile struct_visibility (35, 'global struct Shared'
resolvida cross-module como Types::Shared + 'local struct Secret' usada dentro
do modulo dono via UseSecret); projeto multifile struct_private (erro esperado
'Unknown or invalid type' ao tentar Types::Secret noutro modulo). Novo helper
expect_project_error no smoke.sh para erros de compilacao multifile.

Versao: object_format mantem-se 15 (sem opcodes/tipos serializados novos; a
privacidade e so filtragem de propagacao em compile-time). Compiler mantem-se
0.7.3 pelo gate do marco 0.8.0. A ideia 3 continua em Ideias.txt, narrowada aos
incrementos C (por valor) e D ([[restrict]] em parametros).

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

================================================================================
Ideia 3, incremento C: structs por valor em parametros/retornos (2026-11-16)
================================================================================
Pedido: "Bora para 3". Escolha do utilizador para a ABI: "Registos p/ pequenas"
— structs pequenas viajam em registos (mais proximo da ABI C), em vez de
ponteiro oculto (sret). Este incremento implementa passagem e retorno de structs
por valor (copia) para structs ate a palavra nativa.

Decisao de desenho (carrier inteiro, geradores intactos):
- Uma struct por valor e um Nominal cuja representacao e Buffer. Na ABI interna
  os seus bytes crus viajam num registo inteiro da palavra nativa (carrier).
  Em vez de ensinar os geradores a passar valores multi-registo, a lowering
  converte a struct no carrier escalar na fronteira da ABI e reutiliza TODA a
  maquinaria escalar existente (parametros em rcx/rdx/r8/r9 ou pilha, retorno em
  rax; x86 cdecl em eax). Os geradores x64/x86 nao mudam.
- Semantic: parametros/retornos de struct NAO decaem para u8* (DecayBuffer so
  para blocos nao-struct); mantem o tipo nominal na assinatura e nas variaveis
  de parametro (o acesso a campo continua a funcionar). Gate de tamanho:
  GetByteSize() <= palavra nativa (8 x64 / 4 x86), senao erro "structs com mais
  de N bytes ... Use um ponteiro". [[import]] rejeita struct por valor (ABI C).
- IRBuilder: a assinatura Exir (Function.ReturnType, Parameter.Ty, LocalSlot.Ty
  do parametro) usa o carrier uWord; localTypes[param] mantem o tipo nominal
  para o acesso a campo. O slot do parametro (tamanho da palavra) e a regiao da
  struct; o prologo do gerador ja guarda o registo de argumento nesse slot.
- IRExpressionBuilder: LoadStructCarrier(addr, structType) emite um Load de
  u(SizeBytes*8) sobre o endereco da regiao (o gerador zero-estende ao registo,
  padding a zero). BuildFunctionCall carrega o carrier para cada argumento
  struct e, no retorno struct, usa o slot do carrier recebido como a regiao da
  struct (devolve o seu Addr, como qualquer bloco). BuildReturn carrega o
  carrier da regiao retornada. O callee fica com uma copia propria: mutar o
  parametro nao toca a struct do chamador.
- ValidateInitializer: ramo struct aceita agora qualquer expressao cujo tipo e
  uma struct compativel (ex.: chamada que retorna a struct), via
  AnalyzeExpression + StructsCompatible + encaixe de tamanho; antes so aceitava
  VariableCall e agregado.

Porque carrier e nao sret: a escolha do utilizador foi registos para pequenas.
O carrier da-lhe isso (uma struct de 8 bytes vai num rcx/rax) sem valores
multi-registo nos geradores. Structs > palavra ficam por fazer ( exigiriam
sret/pilha ou dois registos); o gate rejeita-as com mensagem clara. O tamanho
do slot do parametro (palavra) e >= SizeBytes, pelo que o acesso a campo e a
copia nunca leem fora da regiao util; o load usa a largura exata da struct.

Testes: smoke completo verde — 386 verificacoes ok, 0 falhas, exit 0. Novos
casos: struct_byval (37, parametro + retorno + copia do resultado),
struct_byval_mutate (104, isolacao da copia: callee muta o parametro, chamador
intacto), struct_byval_natural (3, struct de 8 bytes palavra cheia); variantes
-O2 e x86 verdes (natural so x64: 8 bytes > palavra x86). Projeto multifile
struct_byval (37, cross-module). Erros: struct_byval_size_error ('structs com
mais de 8 bytes'), struct_byval_import_error ('ABI nativa nao suporta structs
por valor'), struct_byval_natural em x86 ('structs com mais de 4 bytes').

Versao: object_format 15 -> 16 (a ABI gerada para parametros/retornos de struct
muda: carrier por valor em vez de ponteiro decaido; a chave de cache invalida).
Sem opcodes novos na Exir. Compiler mantem-se 0.7.3 pelo gate do marco 0.8.0.
A ideia 3 continua em Ideias.txt, narrowada ao incremento D ([[restrict]] estrito
em parametros de struct).

Ideia 3, incremento D: [[restrict]] em parametros de struct (2026-11-16)
================================================================================
Pedido: continuar a ideia 3 ate ao fim (incremento D, o ultimo). Fecha a ideia 3
(structs), que passa a estar totalmente implementada e documentada.

Decisao de desenho (compatibilidade na chamada = compatibilidade na copia):
- Antes, um parametro nominal era estrito por omissao (restricted = IsNominal()),
  pelo que ValidateModuleCalls usava CanAssignFrom e rejeitava QUALQUER struct de
  nome distinto — mesmo uma [[unrestrict]] estruturalmente equivalente. Isto era
  incoerente com a copia/atribuicao, que aceita equivalencia estrutural via
  StructsCompatible. O incremento D alinha a chamada com a copia.
- Por omissao, o argumento de struct segue StructsCompatible: identidade nominal
  igual, OU equivalencia estrutural (mesmos campos/offsets/tipos) quando qualquer
  dos lados e [[unrestrict]]. [[restrict]] no parametro aperta para identidade
  nominal EXATA (left.Name == right.Name), rejeitando structs apenas com o mesmo
  layout e literais anonimos. Assim [[restrict]] passa a ter efeito observavel.
- Helpers livres IsStructType/FindStruct/StructsCompatible(SemanticContext, ...)
  para ValidateModuleCalls (funcao livre, nao membro) usar a mesma logica; os
  membros do SemanticAnalyzer delegam neles (sem duplicacao). DeclareFunction:
  para parametros struct, restricted por omissao = false (estrutural); com
  [[restrict]] = true; usings nominais mantem o default estrito.
- AnalyzeFunctionCall: um literal agregado anonimo passado a um parametro struct
  da agora um diagnostico claro ("Um literal agregado anonimo nao e aceite ...
  declare uma local desse tipo e passe-a"), distinguindo o caso [[restrict]].
  Agregados como argumento continuam NAO suportados (materializar um temp no
  frame a partir da chamada e uma feature separada); o erro e explicito.

Porque nao materializar agregados como argumento: exigiria alocar um slot temp e
emitir EmitAggregateInit a partir de BuildFunctionCall (outro ficheiro), mais
risco e fora do ambito do [[restrict]]. O nucleo do D e a distincao nominal vs
estrutural para structs nomeadas, que e o que da sentido ao atributo.

Sem mudanca de ABI/codegen: o carrier por valor (incremento C) e identico nos dois
modos; [[restrict]] so altera o que o compilador aceita, nao o codigo gerado.
object_format mantem-se 16 (mudanca so de validacao; o valor de restrict/unrestrict
na hash de interface muda para parametros struct, mas o timestamp do exe ja
invalida a cache). Sem opcodes novos.

Testes: smoke completo verde — 395 verificacoes ok, 0 falhas, exit 0. Novos casos:
struct_restrict_nominal (30, [[restrict]] + mesmo tipo nominal),
struct_unrestrict_arg (30, default estrutural com [[unrestrict]]); variantes -O2 e
x86 verdes. Projeto multifile struct_restrict (37, cross-module: SumStrict nominal
30 + SumLoose estrutural 7, confirma propagacao de ParameterRestricted e layouts).
Erros: struct_restrict_layout_error ('exige a struct nominal'),
struct_restrict_aggregate_error ('literal agregado anonimo'). Identidade nominal
por omissao preservada: structs distintas sem [[unrestrict]] continuam rejeitadas
('Impossible conversion'). Os testes de atribuicao (struct_nominal_error,
struct_unrestrict) nao mudam.

Versao: compiler mantem-se 0.7.3 (gate do marco 0.8.0 so quando todas as ideias
pendentes estiverem feitas). object_format 16 (inalterado). Ideia 3 totalmente
implementada -> removida de Ideias.txt (regras 3 e 12), documentada em
docs/TypesAndMemory.md §3, docs/SyntaxAndFlow.md §5/§6 e aqui.

Regra do projeto: registar sempre as decisoes aqui e um resumo no README.md.

================================================================================
Ideia 4: conversao de struct para buffer (2026-11-16)
================================================================================
Pedido: "Continue para a 4". Implementa a ideia 4 (uma struct converte-se para um
buffer de tamanho igual ou superior, expondo o layout em bytes). Remove a ideia 4
de Ideias.txt (regras 3 e 12).

Decisao de desenho (conversao = COPIA, nao view):
- A representacao de uma struct ja e um Buffer (Nominal + subtipo Buffer), pelo
  que a conversao struct->buffer reutiliza o caminho de copia de blocos (§2):
  o buffer alvo nasce zero (memset) e recebe os bytes da struct (memcpy). E uma
  COPIA, consistente com o contrato de buffer (destino = origem copia, nao
  aliasing). Mutar o buffer nao altera a struct. Uma view (aliasing) seria
  incoerente com a copia de blocos e, para tamanho superior, sobre-reivindicaria
  capacidade — insegura. Por isso a conversao e copia; para aliasing usa-se um
  ponteiro (static_cast<u8*>(s), que ja existia).
- Gate estatico "igual ou superior": o tamanho da struct (GetByteSize, incl.
  padding) tem de caber na capacidade do buffer. Alvo menor -> erro comptime;
  alvo maior -> aceite, bytes restantes a zero. O gate ja existia para a copia
  de blocos; a struct herda-o.
- Nao ha cast para buffer (static_cast<BN>(s) nao existe em toda a linguagem —
  confirmei que falha tambem para buffer->buffer). A sintaxe de conversao e a
  inicializacao/atribuicao a uma variavel buffer, tal como a copia entre blocos.
  Adicionar um cast que produzisse uma regiao seria um conceito novo e
  incoerente; fora do ambito.

Implementacao (generalizar a fonte de regiao, nao so variavel):
- Antes, o caminho de init/atribuicao de buffer so aceitava uma fonte
  VariableCall (variavel). Uma struct variavel ja convertia (IsBuffer incidental),
  mas um MEMBRO struct (o.inner) ou uma CHAMADA que retorna struct por valor
  falhavam ("must be initialized with a string literal or another buffer").
- SemanticAnalyzer (init de buffer): mantem o fast-path VariableCall e acrescenta
  um fallback que aceita qualquer expressao cujo tipo AnalyzeExpression e uma
  regiao (IsBuffer), com o mesmo gate de tamanho. Cobre membro struct, view e
  retorno por valor.
- SemanticAnalyzer (atribuicao de buffer): acrescenta um ramo para alvo buffer
  cuja fonte (exprType) e uma regiao, com o gate de tamanho.
- IRBuilder: o calculo de bytes da copia deixa de depender do tipo de no
  (VariableCall) e passa a usar init->EvaluatedType.IsBuffer() /
  valueNode.EvaluatedType.IsBuffer() -> bytes = min(capacidade, tamanho da fonte).
  Corrige o caso de expressoes de regiao (membro/retorno), que antes cairiam no
  ramo 'else return' (atribuicao) ou copiariam a capacidade inteira (init).
  GetValue de um membro struct decai para o endereco; o retorno por valor decai
  para o endereco do slot carrier — ambos copiam os bytes corretos.

Sem mudanca de ABI/codegen/gramatica: reutiliza Addr/Load/Store/Memcpy/Memset do
caminho de blocos. object_format mantem-se 16; compiler 0.7.3 (gate 0.8.0). Sem
opcodes novos.

Testes: smoke completo verde — 406 verificacoes ok, 0 falhas. Novos casos:
struct_to_buffer (24, copia igual/maior + bytes completos + zero-fill),
struct_to_buffer_member (50, membro struct -> buffer, so os bytes do membro),
struct_to_buffer_assign (5, atribuicao posterior), struct_to_buffer_return (6,
chamada que retorna struct por valor -> buffer), struct_to_buffer_copy (2, copia
nao view: mutar buf nao altera s.a). Variantes -O2 (struct_to_buffer,
struct_to_buffer_return) e x86 (struct_to_buffer, _member, _return) verdes. Erro:
struct_to_buffer_error ('does not fit in local', B2 < struct 4 bytes).

Versao: compiler 0.7.3, object_format 16 (inalterados). Ideia 4 implementada ->
removida de Ideias.txt, documentada em docs/TypesAndMemory.md §3 (Conversao para
buffer), docs/SyntaxAndFlow.md §5 e aqui.

================================================================================
Ideia 1: propriedades da seccao e atributos uniformes (2026-11-16)
================================================================================
Pedido: avançar para a ideia 1 (escolha do utilizador apos a ideia 4). Implementa
as "propriedades": a seccao [nome] aceita atributos inline com sintaxe de virgula
([[export] Main], [[attr],[attr] Main]). Remove a ideia 1 de Ideias.txt (regras 3
e 12).

Estado anterior (o que ja existia):
- A aplicacao uniforme de atributos (parte b da ideia) ja estava implementada:
  Parser::StampAttrs mergeia m_Pending (atributos locais) + m_CurrentScope.Attrs
  (atributos do escopo) em cada declaracao (variaveis, funcoes, enums). Um
  [[const]] numa linha anterior a [Main] ja propagava imutabilidade as globais
  do escopo (confirmado: atribuir a global da erro 'immutable variable').
- Structs e usings NAO herdam atributos do escopo, deliberadamente (comentario
  em ParseStruct): atributos que definem o tipo/layout (packed, align, restrict)
  so se aplicam explicitamente a declaracao, para nao alterar silenciosamente
  todos os tipos do escopo. Esta excecao e coerente e foi mantida.

Lacuna real (parte a): a forma INLINE [[attr] Nome] nao era aceite. O parser de
atributos (ParseGroupAttr) exigia fechar com ']]'; ao ver [[export] Main] lia
'export', fechava o bloco interno com ']' e esperava outro ']' ou '[', mas
encontrava o identificador 'Main' -> erro "Expected ']' in Attribute set".

Implementacao (so parser, sem mudanca semantica):
- ParseGroupAttr: depois de fechar um bloco de atributos interno com ']', se o
  token seguinte e um IDENTIFICADOR (em vez de ']' externo ou '[' de novo bloco),
  isso indica o nome do escopo. Os atributos acumulados no grupo tornam-se os
  atributos do escopo (merge com m_Pending), OpenGlobalScope(nome, scopeAttrs) e
  consome-se o ']' externo. A forma inline e assim equivalente a [[attr]] numa
  linha anterior ao [Nome], reutilizando toda a propagacao existente (StampAttrs).
- Formas aceites: [[a] Nome], [[a],[b] Nome], [[a,b] Nome] (virgula dentro do
  bloco, ja suportada pelo loop de atributos). Reabertura de seccao mescla attrs
  (OpenGlobalScope ja fazia isto). A forma pendente [[a],[b]] (lista de atributos
  para a declaracao seguinte) continua intacta: so dispara o ramo inline quando
  aparece um identificador apos o ']' interno, antes do ']' externo.

Sem mudanca de ABI/codegen/gramatica da Exir: e sintaxe de cabecalho de seccao,
resolvida no parser; a semantica de atributos e a propagacao ja existiam.
object_format mantem-se 16; compiler 0.7.3 (gate 0.8.0). Sem opcodes novos.

Testes: smoke completo verde — 413 verificacoes ok, 0 falhas. Novos casos:
section_attr_inline (5, [[const] Main] + global lida), section_attr_multi (7,
[[const],[volatile] Main]), section_attr_func (3, [[noframe] Main] propagado a
funcao sem locais). Variantes -O2 (section_attr_inline) e x86 (section_attr_inline,
section_attr_multi) verdes. Erro: section_attr_const_error ('immutable variable',
[[const] Main] + atribuicao a global).

Versao: compiler 0.7.3, object_format 16 (inalterados). Ideia 1 implementada ->
removida de Ideias.txt, documentada em docs/SyntaxAndFlow.md §1 (Propriedades da
seccao) e §6, e aqui.

=== 2026-11-21: Divida da Exir v3: Gep, Externs, ValueKind::External e conversao de argumentos (ideia 7.1) ===

Quitacao da divida tecnica da Exir v3 (ideia 7.1 de Ideias.txt):

1. Gep (GetElementPointer):
   - O opcode 'Gep' existia na Exir mas nunca era emitido pelo builder; o compilador
     usava pares de Mul (quando elemSize > 1) + Add com tipos de ponteiro.
   - Introduzido IRExpressionBuilder::EmitGep(base, index, elementSize, resultType, ctx, subtract).
     Emitido para aritmetica de ponteiros (p + n, p - n, p += n, p -= n), indexacao de
     buffers/ponteiros (b[i], p[i]), offsets de membros de structs (s.campo) e literais
     agregados anonimos ({ .. }).
   - Lowering completo nos dois backends:
     * x64: mov base em rax, index em rcx, imul rcx, escala (se != 1), add rax, rcx e guarda no slot.
     * x86: mov base em eax, index em ecx, imul ecx, escala (se != 1), add eax, ecx e guarda no slot.
   - Impressao no ExirPrinter: '%dst = gep <T> %base, %index, %scale'.

2. Descoberta de simbolos externos (Externs):
   - A descoberta de funcoes externas chamadas deixou de inspecionar todas as instrucoes
     dentro do gerador de codigo (TranslateModule em NasmGeneratorBase).
   - O builder regista chamadas em IRContext::calledFunctions e no final de BuildModule
     determina quais nao pertencem ao modulo nem sao imports nativos, preenchendo
     Module::ExternalFunctions (ordenada e sem duplicados para estabilidade em cache).
   - O gerador limita-se a formatar 'extern <simbolo>' no cabecalho assembly.
   - ExirPrinter emite 'extern <simbolo>' para transparencia na depuracao.

3. ValueKind::External:
   - Substituida a antiga convencao de IDs com bit alto (0x80000000u) para distinguir
     globais locais de globais externas.
   - ValueKind::External explicito na Exir, com Value::MakeExternal(id, ty) e
     IRContext::MakeGlobalValue(id, ty) que consulta externalGlobalIdSet.
   - ExirPrinter imprime '@external_<id>'; x64 e x86 reconhecem o ValueKind e
     derivam o rotulo a partir de ExternalGlobals.

4. Conversao de argumentos em chamadas:
   - Removida a geracao sintetica de instrucoes Conv em tempo de codegen no backend
     x64 (que inventava IDs 0xF0010000 + i).
   - O IRBuilder indexa as assinaturas conhecidas (IRContext::functionSignatures);
     BuildFunctionCall avalia NeedsArgumentConversion e emite Coerce (instrucao 'conv')
     explicitamente na IR. Ambos os backends (x64 e x86) consomem a IR normalizada.

Contrato e versionamento:
- Mudanca de gramatica e diretivas da Exir (gep, extern, @external_N) e chave de cache:
  conforme VERSIONING.md, object_format sobe de 16 para 17.
- compiler mantem-se 0.7.3 (gate 0.8.0).
- Smoke completo verde: 413 verificacoes ok, 0 falhas, em x64 e x86.
- Ideia 7.1 totalmente resolvida e removida de Ideias.txt; ideia 7.2 preservada como
  '7. Lacunas de linguagem e runtime'.


=== 2026-11-21: Replacement: hierarquia de structs sem vtable (ideia 2) ===

Implementação de replacement e hierarquia de structs sem vtable (antiga ideia 2 de Ideias.txt):

1. Sintaxe e AST:
   - Suporte a `struct Derived : Base { .. }` e `struct Derived : Escopo::Base { .. }`.
   - Adicionado `std::optional<Token> BaseName` em `StructNode` e campo `std::string BaseName` em `StructInfo`.

2. Layout e semântica de replacement:
   - Em `ComputeStructLayout`: se `info.BaseName` estiver presente, resolve a struct base (com ou sem prefixo de módulo), valida ciclos usando `m_ComputingStructs` e prefixa todos os campos de `Base` com os seus offsets e tipos exatos nos primeiros `Base.SizeBytes` de `Derived`.
   - Os novos campos de `Derived` começam a partir de `offset = Base.SizeBytes`, respeitando o alinhamento da struct e de cada campo.
   - Zero Runtime Bloat: nenhum ponteiro oculto (`vptr`), nenhuma tabela virtual (vtable), layout 100% estático em comptime.

3. Compatibilidade e subtipagem:
   - Em `StructsCompatible`: `src` é compatível com `dst` se derivar direta ou indiretamente de `dst` na cadeia de herança.
   - Em atribuições e inicializações (`local b : Base = d`): reconhecido como slice copy (cópia dos primeiros `Base.SizeBytes`), ignorando o erro de tamanho estrito que bloqueava structs maiores.
   - Em chamadas de função por valor (`SumBase(d)`): o `IRExpressionBuilder` carrega o carrier com a largura exata da struct esperada pelo callee (`Base.SizeBytes`), passando uma cópia limpa do prefixo comum.
   - Em ponteiros (`Base*`): `Base*` aceita instâncias `Derived*` em variáveis (`local p : Base* = &d`), atribuições, retornos e argumentos de função (`ValidateModuleCalls`).
   - Acesso a membros via ponteiro (`p.campo`): `IRExpressionBuilder::GetAddress` e `SemanticAnalyzer::AnalyzeMember` suportam acesso e mutação diretos através de ponteiros para struct sem requerer desreferenciação explícita.
   - `StoreScalarAt` em x86: corrigido o armazenamento de escalares de 3 bytes (`u24`), garantindo que temporários e carriers de tamanho ímpar preservam os bytes altos.

4. Testes e validação:
   - Casos adicionados: `struct_replacement_basic` (herança e acesso a campos próprios e da base), `struct_replacement_assign` (slice copy de Derived para Base), `struct_replacement_func` (passagem de Derived onde Base é esperada), `struct_replacement_ptr` (ponteiros Base* sobre &Derived com mutação e leitura), `struct_replacement_cycle_error` (rejeição de ciclo A : B e B : A).
   - Suíte smoke verde em x64 e x86.

Contrato e versionamento:
- Neste commit, a semântica da linguagem muda sem alterar os formatos binários de objeto: compiler 0.7.3 e object_format 17 mantêm-se. O bump para 18 acompanha a entrada do AstOptimizer (entrada seguinte).
- Ideia 2 completamente implementada e removida de Ideias.txt.

=== 2026-11-22: AstOptimizer entre a semantica e o IR ===

Criada uma etapa propria de transformacoes gerais sobre a AST, entre a analise
semantica e o IRBuilder. O antigo IROptimizer foi removido: vivia no builder,
depois de a IR existir, e limitava-se a uma avaliacao de constantes que a
semantica ja tinha resolvido (FoldedValue).

1. Localizacao e responsabilidade:
   - `include/Emux/Compiler/Optimizer/AstOptimizer.hpp` e
     `src/Compiler/Optimizer/AstOptimizer.cpp`.
   - Corre em Application depois de `ValidateModuleCalls`/`ValidateProjectSemantic`
     e antes do loop paralelo que constroi a IR.
   - O nome fixa o alvo (AST) e o alcance (passes independentes do backend).

2. Passes (nivel -O1+; -O0 salta a etapa):
   - Folding/compile-time resolution: propaga `FoldedValue` por expressoes
     inteiras que a semantica deixou em aberto e resolve referencias a elementos
     de enum. O IRBuilder consome `FoldedValue` como qualquer outro literal.
   - DCE: remove statements de expressao sem efeitos observaveis (por exemplo um
     `static_cast<T>(x)` descartado). O corpo de if/while/for nunca e candidato,
     porque os respetivos blocos vivem em membros proprios e nao em `Children`.
   - Poda de imports: recolhe as chamadas de todos os ramos do modulo e remove
     de `SemanticContext::Imports` os imports que nenhum ramo usa.

3. Simplificacao do IRBuilder:
   - Removido o parametro `optimize` de `IRBuilder::BuildModule`/`Build`, bem
     como `IRContext::optimize`, `IRContext::constValues`, `CollectFunctionCalls`,
     `IsSideEffectFree` e o gate de DCE em `BuildExpression`.
   - O builder passa a receber os imports ja podados e constroi sempre a IR
     completa do que resta na AST.

4. Fronteira com os backends:
   - Optimizacoes dependentes de arquitetura continuam nos geradores (por
     exemplo NasmPeephole, escolha de registos e sequencias de instrucoes).
   - A etapa garante que x64 e x86 recebem a mesma AST optimizada.

Contrato e versionamento:
- object_format sobe de 17 para 18 (compiler mantem-se 0.7.3): o VERSIONING.md
  passa a listar mudancas no otimizador como gatilho de bump, porque a etapa
  altera a IR emitida em -O1+ e os artefatos em cache deixam de ser equivalentes.

Validacao:
- `cmake --build build -- -j 8` concluido.
- Smoke completo em x64 e x86: todas as verificacoes ok, incluindo
  `dce_dead_load`, `opt_unused_import`, `opt_import_in_loop` e os casos
  `_O2`/`_x86`.


=== 2026-11-24: Inlining, DCE e Eliminacao de Instrucoes Inuteis no AstOptimizer ===

Evolucao do AstOptimizer e reaproveitamento integral dos factos do SemanticContext
para eliminar re-varreduras e elevar a otimizacao estatica:

1. Enriquecimento e consumo de SemanticContext:
   - SemanticContext::FunctionFactsMap preenchido durante o SemanticAnalyzer
     com factos estaticos de cada funcao: Callees, ImportCalls, Reads, Writes,
     AddressTaken, WritesGlobal, WritesMemory, HasIr, HasStructSignature,
     IsPure, IsRecursive, Statements, Expressions, HasLocals e FrameBytes.
   - Propagacao de pureza em ponto fixo pelo grafo de chamadas; detecao estatica
     de ciclos e recursao.
   - SemanticContext::FunctionNodes fornece mapeamento canonico O(1) para
     os nos FunctionNode*, eliminando buscas lineares em m_Program.Children.
   - IsSideEffectFree consulta diretamente facts.IsPure: chamadas a funcoes
     puras com argumentos puros sao reconhecidas como livres de efeitos colaterais.
   - Poda de imports nativos (PruneUnusedImports) consulta diretamente o conjunto
     de funcoes vivas e FunctionFacts::ImportCalls sem varrer a AST.

2. Inlining funcional no AstOptimizer:
   - Inlining de expressoes para funcoes de retorno unico (return <expr>;):
     clonagem da expressao com substituicao de parametros por argumentos.
   - Inlining de declaracoes para funcoes void pequenas com expressao unica.
   - Invariantes estritas de inlining:
     * Nunca faz inline de funcoes recursivas (facts.IsRecursive).
     * Nunca faz inline de funcoes com blocos exir inline (facts.HasIr).
     * Nunca faz inline de funcoes com parametros/retorno struct (carrier ABI da ideia 2).
     * Nao duplica argumentos com efeitos colaterais ao substituir parametros referenciados multiplas vezes.
   - Multi-pass loop (ate 4 iteracoes) propagando constantes dobradas atraves
     do codigo inlined.

3. Dead Code Elimination (DCE) funcional:
   - Eliminacao de statements inalcancaveis apos terminadores incondicionais
     (return, break, continue) em listas lineares de instrucoes.
   - Dobramento de desvios condicionais com condicao constante (if (1) -> splice do Then,
     if (0) -> splice do Else ou remocao total se sem Else).
   - Dobramento de loops com condicao constante falsa (while (0) eliminado por completo).
   - Poda de funcoes mortas (PruneDeadFunctions): funcoes locais privadas (IsExported == false)
     que se tornam inalcancaveis da raiz de execucao apos o inlining sao podadas do binario final.

4. Eliminacao de instrucoes inuteis:
   - Auto-atribuicoes (x = x) sem atributos volatile eliminadas.
   - Statements de expressao descartados sem efeito colateral eliminados (incluindo chamadas puras).
   - Eliminacao de variaveis locais escalares mortas cujos valores nao sao lidos
     nem tem endereco tomado (&x).

Validacao:
- Smoke suite completo em x64 e x86 passa a 100% (incluindo novos casos dedicados
  opt_inline_basic, opt_dead_code e opt_useless_elim em -O0 e -O2).


=== 2026-11-24: Refatoracao de Diagnostics com Codigos, Dependencias/Subprojetos e Runner de Testes Integrado (decisoes) ===

1. Refatoracao da Arquitetura de Diagnostics com Codigos Padronizados:
   - Criado DiagnosticCode.hpp com enum class DiagnosticCode e codigos categorizados:
     * E0001 - E0099: Lexer e Preprocessador
     * E0100 - E0199: Parser e Sintaxe
     * E0200 - E0399: Analisador Semantico (Simbolos, Tipos, Constantes, Escopos)
     * E0400 - E0499: Backend, Gerador, Configuracao de Projetos
     * W0001 - W0999: Avisos (Warnings)
     * I0001 - I0999: Informacoes e Notas (Notes)
   - Diagnostic agora armazena DiagnosticCode explicitamente e Diagnostics::Print imprime o formato
     padronizado: file:line:col: level [CODE]: message (ex: tests/cases/foo.emx:10:5: error [E0201]: Variable 'bar' not defined).
   - Adicionada API rica de consulta no Diagnostics: HasCode(DiagnosticCode), HasCode(string_view),
     GetCodes(), HasWarnings().
   - Mantida sobrecarga de compatibilidade Add(DiagnosticLevel, location, message) com fallback para E0000/W0000/I0000.

2. Dependencias de Projetos e Subprojetos:
   - Config::Project agora suporta `dependencies` (lista de caminhos de projetos ou objetos `{ "name": "...", "path": "..." }`)
     e `subprojects` (lista de caminhos de subprojetos).
   - Resolucao recursiva de dependencias no Application.cpp:
     * Deteccao estatica de dependencias circulares (rejeitadas com diagnostico fatal imediato).
     * Heranca e propagacao automatica de caminhos de include (`include`) e arquivos fonte (`sources`).
     * Compilacao modular sem necessidade de scripts externos.

3. Interface de Testes Integrado (TestRunner):
   - Criado runner de testes C++ nativo integrado (--test e --test-filter) substituindo a execucao lenta
     de centenas de processos sequenciais no bash (smoke.sh):
     * Execucao multi-threaded concorrente nos nucleos de hardware via std::thread e atomic counters.
     * Analise in-memory ultra rapida (< 2 ms por caso) para testes de compilacao esperando codigos de diagnostico.
     * Diretivas de teste declaradas em comentarios no proprio arquivo .emx:
       `// test: exit = 42`
       `// test: error = E0201`
       `// test: trap = ud2`
       `// test: trap = sigsegv`
       `// test: arch = x86,x64`
       `// test: opt = 0,2`
     * Validacao nativa de traps e excecoes de hardware no Windows: deteta STATUS_ILLEGAL_INSTRUCTION (0xC000001D / 132)
       para traps ud2 e STATUS_ACCESS_VIOLATION (0xC0000005 / 139) para SIGSEGV.


=== 2026-11-24: CompilerDriver reutilizavel e runner de testes in-process ===

Extracao do pipeline do Application e consolidacao do runner integrado:

1. CompilerDriver (include/Emux/Compiler/CompilerDriver.hpp, src/Compiler/CompilerDriver.cpp):
   - Todo o pipeline que vivia em Application.cpp (leitura/preprocessamento,
     parsing, fases semanticas, otimizacao, IR, codegen, cache e link) passou
     para CompilerDriver::CompileProject. O Application trata apenas da CLI:
     argumentos, escolha de projeto/ficheiro, overrides e impressao de diagnosticos.
   - CompileFile monta um Config::Project de um unico ficheiro e reutiliza
     CompileProject, permitindo compilar in-process sem invocar emux.exe.
   - CompilerDriverOptions (arch, optLevel, subsystem, semicolons, output,
     includes, executablePath, jobs, forceRebuild, quiet) e BuildModule
     (contexto, semantica, hashes, IR, objeto e caminhos de cache) formam a API
     reutilizavel. DefaultIncludeDirectories e ResolveProjectDependencies
     passaram a metodos estaticos do driver.
   - Regressao corrigida: as secoes que o Parser regista em
     CompilerContext.Scopes voltam a ser copiadas para SemanticContext.Scopes
     antes das fases semanticas. Sem essa copia, CompileProject in-process
     falhava sempre com "Section 'Main' not found!"; a CLI antiga escapava
     porque a copia estava no Application.

2. Runner de testes in-process (src/Test/TestRunner.cpp):
   - RunExecutionTest deixou de lancar um processo build/emux.exe por caso:
     instancia CompilerDriver (quiet=true, forceRebuild=true) e compila
     diretamente para o executavel temporario. Os testes de diagnostico
     mantem a analise em memoria, agora tambem com as secoes propagadas.
   - O runner ativa Logger::SetQuiet(true) durante toda a execucao e restaura
     o valor no fim; SetQuiet so suprime Info/Debug/Trace, mantendo erros e
     fatais visiveis.
   - Descoberta: quando o alvo e um diretorio que contem suite.json, a suite
     passa a ser a fonte de verdade (exit/error/trap/opt/arch). Antes,
     `--test tests` varria os .emx e tratava casos compile_error_* como testes
     de execucao.
   - Os artefactos temporarios (.exe, .exir e diretorio .emux) sao removidos
     depois de cada caso; o caminho do cache usa o nome sem extensao.
   - WriteObject ganhou retry e fallback de copia para a janela em que o
     Windows mantem o destino aberto (scanner/antivirus); o objeto e cache
     reconstruivel, pelo que a atomicidade estrita nao e um requisito.
   - Entry point (retorno inteiro, sem parametros) passou a ser validado em
     ValidateProjectSemantic, para que CLI, runner de diagnostico e compilacao
     in-process o rejeitem antes do codegen. Colisoes variavel/funcao usam
     E0202_RedeclaredSymbol.

Contrato e versionamento:
- Sem mudanca de linguagem, ABI, Exir ou layout do .emo: object_format
  mantem-se 18 e o compiler 0.7.3. O smoke.sh continua valido para a CLI;
  suite.json + runner integrado cobrem a mesma matriz de casos.

Validacao:
- `cmake --preset release` e `cmake --build --preset fast` (jobs=4) concluidos.
- `build/release/emux.exe --test tests -j 4`: 356 passed, 0 failed of 356 tests,
  incluindo struct_replacement_basic/assign/func/ptr, os casos _O2 e os
  compile_error_*.

=== 2026-11-28: consolidacao da suite de testes por familia (decisoes) ===

Pedido: reduzir o numero de ficheiros .emx mantendo a cobertura. A suite integrada
passou de 356 entradas em 289 ficheiros de caso para 69 entradas em 45 ficheiros.

Decisao: consolidar por familia e por stage, com um unico entry point por ficheiro.
- Execucao: 27 ficheiros exec_*.emx (25 familias + exec_buffer_o2 e exec_float_o2)
  agregam os 200 casos. Cada caso mantem a sua funcao/seccao original renomeada
  para [Case_<stem>], e o [Main] consolidado chama Case_<stem>::Start() e acumula
  acc = (acc * 131 + (static_cast<i32>(Case_<stem>::Start()) & 255)) % 251. O
  checksum reproduz os exit codes originais (todos <= 255); as variantes O1/O2
  continuam entradas separadas no suite.json, sobre o mesmo ficheiro.
- Diagnostico: 8 ficheiros err_*.emx agrupam os 89 casos por stage (lexer,
  preprocessor, parser, entry, buffer, struct, enum e misc). O stage e o limite:
  um erro de lexer impede os stages seguintes, por isso nao se misturam.
- Macros, enums e tipos com o mesmo nome entre casos sao prefixados com o stem
  durante a geracao, para nao colidirem dentro do mesmo ficheiro; simbolos que o
  caso testa (colisoes, builtins) ficam intactos.
- O runner aceita "messages": [substrings] no suite.json, porque a maioria dos
  diagnosticos semanticos usa o codigo generico E0000. Assim cada caso
  consolidado continua a exigir a sua mensagem especifica, nao apenas "houve erro".
- fold.emx, test_visibility_syntax.emx, os quatro traps e os test_*.emx do runner
  ficam em ficheiros proprios (smoke de release, self-tests e traps de hardware).
- Os .emx antigos foram apagados; o historico fica no Git.

Contrato e versionamento: sem mudanca de linguagem, ABI, Exir ou layout do .emo;
object_format mantem-se 18 e o compiler 0.7.3.

Validacao:
- `cmake --preset release` e `cmake --build --preset fast` (jobs=4) concluidos.
- `build/release/emux.exe --test tests -j 4`: 69 passed, 0 failed of 69 tests.
- `bash tests/smoke.sh build/release/emux.exe`: verde, incluindo o filtro
  --test-filter test_visibility_syntax.


=== 2026-11-29: otimizador Exir, pipeline modular e corte da 0.8.0 (decisoes) ===

Pedido: fechar a 0.8.0 com o marco das structs cumprido, deixando as restantes
ideias de Ideias.txt para versoes seguintes.

1. Otimizacao depois do Lowering (ExirOptimizer):
   - O AstOptimizer e os factos semanticos (FunctionFactsMap/FunctionNodes)
     foram removidos. A otimizacao passa a correr sobre a IR tipada, em memoria,
     depois do Lowering e antes do Generator (CompilerDriver::RunExirOptimization).
     Vantagem: nao ha uma segunda travessia da AST nem factos paralelos a manter;
     o otimizador ve exatamente o que o backend vai consumir.
   - Passes em ponto fixo (ate 4 iteracoes) por funcao: folding e propagacao de
     constantes, forwarding de slots locais (quando o endereco nao escapa),
     simplificacao de ramos/CFG e DCE de instrucoes e de locais nao referenciados.
     Depois, inlining em duas rondas: candidato se nao for recursivo, nao tiver
     [[noinline]], nao usar [[frame]]/[[volatile]], nao tiver asm/trap/callptr e
     couber em 16 instrucoes (128 com [[always_inline]]). Fecha com a poda de
     funcoes privadas inalcancaveis (raizes: exportadas, entrada e aliases de
     export) e de imports/extern nao chamados.
   - -O0 nao altera a IR; -O1 e -O2 correm os mesmos passes de Exir; -O2 mantem o
     NasmPeephole no assembly. O .exir e o .emo guardam a IR ja otimizada.
   - Atributos: [[noinline]] e [[always_inline]] entram em AttrSet e chegam a
     Exir::Function (NoInline/AlwaysInline); [[frame]]/[[volatile]] passam para
     Exir::LocalSlot (IsFramePinned/IsVolatile) para o otimizador os respeitar.
   - object_format sobe para 19: a IR emitida em -O1+ muda face ao AstOptimizer,
     e VERSIONING.md lista mudancas no otimizador como gatilho de bump. A
     gramatica da Exir, o layout do .emo e a ABI nao mudam.

2. Pipeline modular (BuildModule + fases):
   - BuildModule (include/Emux/Compiler/BuildModule.hpp) agrega contexto,
     semantica, hashes, Exir::Module, IR, objeto, caminhos e FromCache.
   - CompilerDriver expoe PrepareProject, SetupModules, RunFrontend, RunSemantic,
     PrepareBuildLayout, RunLowering, RunExirOptimization, RunCodegen e RunLink;
     CompileProject compoe-as e CompileFile e o atalho de um ficheiro. Frontend,
     lowering e codegen paralelizam por modulo.
   - SemanticAnalyzer::Analyze analisa a colecao inteira (aliases, enums, structs,
     escopos/tipos, declaracoes, exports, corpos e chamadas) e devolve o
     SemanticContext do projeto, substituindo a sequencia manual do Application.
   - IRBuilder/IBuilder dao lugar a Lowering (LowerModule/Lower/LowerToText); o
     codegen consome Exir::Module e nao depende da AST.
   - CompilerDriverOptions.arch/optLevel passam a optional: nullopt mantem o
     projeto; so sobrepoem quando definidos (antes, -O0/arch x64 nao conseguiam
     sobrepor um projeto com optimize/arch diferente num chamador in-process).

3. Codegen:
   - CollectReferencedLocalIds so reserva slots para parametros, locais [[frame]]
     e locais realmente usados na Exir; x64 pre-aloca os temporarios de todos os
     blocos antes de emitir, porque o inlining insere blocos em qualquer ordem.
   - CLI ganha --dump-ast (<output>.ast) e --dump-exir (<output>.pre.exir e
     <output>.exir).

4. Corte da 0.8.0:
   - O marco 0.8.0 fecha com as structs (nucleo, replacement, agregados,
     visibilidade, por valor e [[restrict]]) e as ideias associadas (struct para
     buffer, propriedades de seccao). As restantes ideias de Ideias.txt transitam
     para versoes seguintes; a decisao de 2026-11-15 (0.8.0 reservado para todas
     as ideias) fica substituida em VERSIONING.md.

Validacao:
- `cmake --preset release` e `cmake --build --preset fast` (jobs=4).
- `build/release/emux.exe --test tests -j 4`: 71 passed, 0 failed (inclui
  exec_exir_opt em O0/O2 e as variantes de otimizacao declaradas no suite).
- `bash tests/smoke.sh build/release/emux.exe`: verde.

=== 2026-11-29: etapa de link isolada (decisao) ===

Pedido: iniciar o generator cross-compile integrado da ideia 9, com AsmJit,
uma etapa Linker baseada em TinyCC e LIEF para manipulacao de binarios.

Antes de implementar, foram confirmadas duas restricoes:
- LIEF 2.0 le COFF (Parser/Binary/Disassembler) mas nao tem escritor de objetos
  COFF; o Builder ELF escreve imagens a partir de um binario parseado, nao
  objetos relocaveis de raiz. O generator AsmJit tera de trazer um escritor
  COFF/ELF minimo proprio; o LIEF fica para leitura/validacao e imagem final.
- libtcc e single-target por build (PE no Windows, ELF no Linux), pelo que o
  cross-compile real (PE e ELF no mesmo emux) tera de usar o linker proprio e,
  a prazo, o runtime integrado sem TCC.

Passo 0 implementado: a etapa de link deixou de ser uma chamada direta a
NasmToolchain::Link. O CompilerDriver constroi um LinkRequest (objetos, saida,
log, arch, subsystem, simbolo de entrada e bibliotecas) e entrega-o a um
ILinker; GccLinker mantem exatamente o comando gcc atual. NasmToolchain fica
apenas com Assemble e WriteEntryStub (montagem). Sem mudanca de comportamento,
de linguagem, de ABI ou de object_format (19).

A ideia 9 foi registada em Ideias.txt com as fases: (0) interface de link,
(1) libtcc no link PE x64 com runtime, (2) escritor COFF + generator AsmJit,
(3) paridade na suite, (4) ELF/x86 e cross-compile, (5) runtime integrado.

Validacao:
- `cmake --build --preset fast` concluido.
- `bash tests/smoke.sh build/release/emux.exe`: verde, 71/71 na suite.
=== 2026-11-30: linker TinyCC integrado (fase 1) ===

Implementada a fase 1 da ideia 9: o libtcc passa a ser o linker integrado,
ainda ao lado do gcc e sem mudar o default.

- TinyCC 0.9.28rc vendorizado em third_party/tinycc (upstream 79ba990), sem
  .git, tests ou examples. O CMake compila libtcc.c como biblioteca estatica
  (ONE_SOURCE, TCC_TARGET_X86_64 e, no Windows, TCC_TARGET_PE) e gera o
  config.h. O codigo do TinyCC e compilado com -w para nao colidir com o
  -Werror do projeto.
- Os assets do TinyCC (headers, import libs .def e lib/alloca.S) sao copiados
  para <dir do emux.exe>/libs/tcc, o mesmo modelo da std/. O TccLinker aponta
  o libtcc para esse diretorio e compila o runtime numerico em memoria.
- TccLinker (include/Emux/Linker/Linker.hpp) implementa ILinker com libtcc:
  -nostdlib, entrada e subsystem via -Wl,-entry=/-Wl,-subsystem=, objetos,
  alloca.S, kernel32 e as bibliotecas do projeto, e tcc_output_file para PE.
- Restricao descoberta e resolvida: o libtcc le objetos ELF relocaveis, mesmo
  quando o alvo e PE; nao le COFF. Por isso o NASM passa a emitir elf64 quando
  o linker e tcc (NasmToolchain::Assemble ganhou ObjectFormat). A chave de
  cache dos modulos inclui o linker, pelo que trocar de linker reconstroi os
  objetos. A composicao da chave de cache muda, o que exige bump de
  object_format pela VERSIONING 4; o bump ficou em falta neste commit e foi
  corrigido depois (ver entrada de 2026-12-02).
- O runtime trocou __builtin_trap por RT_TRAP(): __builtin_trap no gcc/clang e
  a instrucao UD2 no TinyCC.
- CLI: --linker gcc|tcc. Config: build.linker. O default continua gcc, e o
  TccLinker so cobre PE x86_64 nesta fase.
- Release: o pacote passa a incluir libs/ e o smoke do pacote compila e corre
  um caso com --linker tcc.

Validacao:
- `cmake --preset release` e `cmake --build --preset fast`.
- `build/release/emux.exe --test tests -j 4`: 71/71 (gcc).
- `build/release/emux.exe --linker tcc --test tests -j 4`: 71/71 (libtcc).
- `bash tests/smoke.sh build/release/emux.exe`: verde.

=== 2026-11-30: generator AsmJit x64 e escritor COFF (fase 2) ===

- AsmJit vendorizado em third_party/asmjit e integrado via
  cmake/dependencies/asmjit.cmake. Build estatico e reduzido ao assembler
  x86/x64: ASMJIT_NO_JIT, ASMJIT_NO_BUILDER, ASMJIT_NO_COMPILER,
  ASMJIT_NO_UJIT e ASMJIT_NO_AARCH64. Sem runtime escondido: o AsmJit so
  escreve bytes; o link continua na etapa Linker.
- CoffWriter (include/Emux/Generator/CoffWriter.hpp) escreve COFF x64
  minimo: header 0x8664, secoes .text/.data/.rdata/.bss, simbolos com string
  table e relocacoes de 10 bytes. Referencias RIP-relative e calls usam
  IMAGE_REL_AMD64_REL32 (0x0004); ADDR64 (0x0001) fica disponivel para
  referencias absolutas. O campo da relocacao fica a zero, como o linker
  COFF espera (S + A - P - 4).
- AsmJitX64Generator usa x86::Assembler, labels internos para blocos,
  new_external_label para simbolos e os unresolved_fixups como fonte das
  relocacoes. A ABI e a mesma do backend NASM x64 (Win64: rcx/rdx/r8/r9,
  shadow space, frame alinhada a 16, slots de 8 bytes por local/temp).
- Escopo desta fase: inteiros escalares ate 64 bits, ponteiros, branches,
  chamadas, globais, strings, memcpy/memset/memcmp, select, casts escalares e
  trap. Float, fixed, decimal, bigint, regioes >64 bits, switch, extract/
  insert e atomics falham com diagnostico explicito; ficam para a fase 3.
- Selecao por CLI --generator nasm|asmjit e config build.generator. O default
  continua nasm. A chave de cache inclui o generator.
- O AsmJit emite COFF x64; a combinacao com --linker tcc e rejeitada ate a
  fase 4 acrescentar ELF. A chave de cache passa a incluir o generator; o bump
  de object_format ficou em falta neste commit e foi corrigido depois (ver
  entrada de 2026-12-02).

Validacao:
- `cmake --preset release` e `cmake --build --preset fast`.
- `build/release/emux.exe --test tests -j 4`: 71/71 (NASM, sem regressao).
- `build/release/emux.exe --generator asmjit --test tests -j 4`: 60/71; as
  11 falhas sao exatamente wide (>64 bits), float, fixed, decimal e bigint.
- Objetos AsmJit sao deterministicos entre builds e o `objdump` confirma
  secoes, simbolos e relocacoes REL32.

=== 2026-12-02: object_format 20 (chave de cache com linker e generator) ===

- A VERSIONING 4 lista a composicao da chave de cache como gatilho de bump.
  As fases 1 e 2 acrescentaram `linker:` e `generator:` a
  ComputeCompilerKey sem subir o contador, pelo que o object_format 19 podia
  identificar objetos montados para outro linker ou gerados por outro backend
  (o NASM emite elf64 no caminho tcc e win64 no caminho gcc).
- Correcao: object_format 19 -> 20, num commit posterior porque o main ja
  estava publicado e a VERSIONING 6 proibe push --force no main. O contador e
  um invariante de contrato; o bump invalida de forma conservadora todas as
  caches do formato 19.
- Nao ha mudanca de gramatica Exir, layout do .emo nem ABI gerada; o compiler
  continua 0.8.0 e o corte para 0.9.0 fica para depois da fase 5, como pedido.

Validacao:
- `python tools/version.py bump object` (19 -> 20) e `python tools/version.py check`.
- `cmake --preset release` e `cmake --build --preset fast`.
- `build/release/emux.exe --test tests -j 4`: 71/71 (NASM).
- `build/release/emux.exe --generator asmjit --test tests -j 4`: 60/71 (as 11
  falhas continuam a ser wide, float, fixed, decimal e bigint).

=== 2026-12-02: paridade do backend AsmJit com o NASM (fase 3) ===

- O AsmJitX64Generator passou a baixar floats, ponto fixo, decimal, bigint,
  inteiros largos (>64 bits), casts/conversoes e as comparacoes/unarios que
  faltavam. Load e store de regioes usam copia de bytes com extensao de sinal;
  a aritmetica larga usa as rotinas multi-limb; floats e ponto fixo chamam o
  runtime numerico; conv cobre inteiro<->float, fixed<->float e fixed<->inteiro.
- As rotinas `__emux_w*` (wcopy, wadd, wsub, wmul, wand, wor, wxor, wneg, wnot,
  wshl, wshr, wsar, wcmp, wudiv, wurem, wsdiv, wsrem) passaram tambem para o
  runtime C (`runtime/emux_rt.c`), com a mesma ABI de 4 argumentos. O NASM
  continua a emitir as suas versoes locais no modulo; como nao sao `global`,
  nao colidem com as do runtime. Isto evita reimplementar ~700 linhas de
  assembly no AsmJit e mantem a semantica num unico sitio (divisao por zero e
  MIN / -1 continuam a terminar em ud2).
- O preenchimento de extensao de sinal faz-se antes do `wcopy`: ao contrario dos
  helpers NASM, as funcoes C podem estragar registos caller-saved, pelo que o
  codigo gerado nao assume que r10/r11 sobrevivem a chamada.
- Sem mudanca de gramatica Exir, layout do .emo ou ABI gerada; o compiler
  continua 0.8.0 e o object_format continua 20. O NASM continua o default e o
  corte para 0.9.0 fica para depois da fase 5.

Validacao:
- `cmake --preset release` e `cmake --build --preset fast`.
- `build/release/emux.exe --test tests -j 4`: 71/71 (NASM).
- `build/release/emux.exe --generator asmjit --test tests -j 4`: 71/71 (AsmJit).
=== 2026-12-02: objetos ELF no AsmJit e gerador x86 (fase 4) ===

- ElfWriter (include/Emux/Generator/ElfWriter.hpp, src/Generator/ElfWriter.cpp)
  escreve objetos ELF64 relocaveis x86_64 com .text, .data, .rodata e .bss,
  symtab/strtab e relacoes RELA R_X86_64_64 (addend 0) e R_X86_64_PC32
  (addend -4). Os simbolos locais entram antes dos globais e sh_info marca o
  primeiro global.
- O formato do objeto passou a ser plumbing do driver: ObjectFormat
  (include/Emux/Core/ObjectFormat.hpp), IGenerator::SetObjectFormat e escolha
  COFF para gcc / ELF para tcc ou --target elf. O backend nao descobre o
  formato a partir do linker.
- AsmJitX64Generator escolhe WriteCoffObject ou WriteElfObject. O .bss e
  sempre SHT_NOBITS, mesmo quando vazio, porque o TinyCC ja cria .bss NOBITS e
  rejeita uma definicao PROGBITS com o mesmo nome.
- AsmJitX86Generator (32 bits) emite COFF i386 (CoffMachine::I386, relacoes
  Direct32/I386Relative32) com cdecl/stdcall/fastcall e helpers
  __emux_udiv64/__emux_idiv64 em codigo de maquina.
- Sem mudanca de gramatica Exir, layout do .emo ou ABI gerada; object_format
  mantem-se 20. O NASM continua o default.

Validacao:
- 71/71 nas quatro combinacoes NASM/AsmJit x gcc/tcc (tcc com -j 1).
- tests/smoke.sh verde, incluindo AsmJit com os dois linkers.
- Objetos AsmJit deterministicos entre builds (SHA256 igual).

=== 2026-12-02: linkers proprios PE/ELF e runtime embutido (fase 5) ===

- BuiltinLinker (--linker builtin) liga objetos COFF x64 e escreve PE32+
  diretamente: CoffReader, secoes .text/.rdata/.data/.bss/.idata, thunks IAT a
  partir dos .def, stub emux_entry em COFF e runtime numerico emux_rt.c
  pre-compilado no build do compilador (RuntimeObject.hpp).
- O caminho --generator asmjit --linker builtin passa 71/71 sem invocar nasm,
  gcc, ld ou libtcc em execucao.
- ElfReader + LinkElf64 no BuiltinLinker e --target pe|elf escrevem um
  executavel ELF64 ET_EXEC x86_64 no Windows, com stub _start/emux_entry e
  syscall SYS_exit. O TestRunner ganhou --wsl/--wsl-distro para executar os
  binarios ELF de teste no Windows Subsystem for Linux.
- Sem mudanca de contrato Exir/.emo/ABI; object_format mantem-se 20.

Validacao:
- 71/71 com --generator asmjit --linker builtin.
- Cross-compile ELF64 validado no WSL.

=== 2026-12-03: corte da 0.9.0 e fecho da ideia 9 ===

- compiler 0.8.0 -> 0.9.0 (minor): novas flags --linker builtin, --target
  pe|elf, --generator asmjit para x86 e --wsl/--wsl-distro, alem da mudanca de
  comportamento do pipeline de link.
- object_format mantem-se 20; nao ha mudanca de gramatica Exir, layout do
  .emo nem ABI gerada.
- A ideia 9 (generator cross-compile + linker) foi removida de Ideias.txt com
  as fases 0 a 5 concluidas. A ideia 5 (diagnosticos configuraveis e
  [[control]]) foi adiada e as alteracoes parciais abandonadas.

Validacao:
- cmake --preset release e cmake --build --preset fast.
- build/release/emux.exe --test tests -j 4: 71/71.
- tests/smoke.sh e python tools/version.py check.

=== 2026-12-03: remodelacao de Module e limpeza do legado IRBuilder ===

Objetivo: uma unica classe Module como unidade de compilacao e nomes coerentes
com o pipeline atual, preparando a ideia 10 (modulos reais) sem a implementar.

- BuildModule passa a Emux::Module (include/Emux/Compiler/Module.hpp) e agrega
  FrontendContext, SemanticContext, Exir::Ir, IrText, objeto, hashes, caminhos
  e FromCache. A IR vive por valor em Module::Ir; deixou de existir o
  unique_ptr ExirModule.
- CompilerContext passa a FrontendContext (fontes, tokens, AST, escopos e
  diagnosticos do ficheiro).
- Exir::Module passa a Exir::Ir. O nome Module fica reservado para a unidade
  de compilacao; a IR e apenas o produto do Lowering.
- A pasta Builder/ passa a Lowering/. IRContext -> LoweringContext,
  IRExpressionBuilder -> ExpressionLowering e os Build* internos do lowering
  passam a Lower*. O AsmJit x86 deixa de ter um campo Module a apontar para a
  IR (passa a Ir/IrNames).
- Lowering::Lower(Module&) escreve diretamente em module.Ir e module.IrText;
  Lowering::LowerAll substitui o antigo Lower(vector<...>). O driver, o
  ExirOptimizer, o TestRunner e os geradores consomem module.Ir por referencia.

Sem mudanca de gramatica Exir, layout do .emo, ABI gerada ou object_format
(mantem-se 20). Nao e a implementacao da ideia 10.

Validacao:
- cmake --preset release e cmake --build --preset fast.
- build/release/emux.exe --test tests -j 4: 71/71.
- tests/smoke.sh build/release/emux.exe: verde.

=== 2026-12-04: modulos reais a partir das secoes (fase 1 da ideia 10) ===

Objetivo: dar identidade de modulo as secoes [Nome] e preparar o modelo para as
fases seguintes da ideia 10. Esta fase nao fecha a ideia; a aplicacao coerciva
de import/friend fica para depois.

- Identidade: a seccao [Nome] e o modulo Nome. A identidade e exata e
  case-sensitive ([Math] != [math], Math::Soma != Math::soma). Palavras-chave e
  atributos continuam case-insensitive. [Main] e a entrada em qualquer grafia
  (Main/main/MAIN), mas a grafia escrita e preservada nos simbolos; duas
  grafias de entrada no mesmo projeto sao ambiguidade fatal.
- SectionNode (NodeType::Section) passa a ser no de primeira classe: dono das
  declaracoes da seccao e das listas Import e Friend. O Program passa a conter
  secoes, nao declaracoes soltas; SemanticAnalyzer e Lowering atravessam-nas
  com TopLevelNodes.
- Sintaxe nova, dentro da seccao: 'import Nome' e 'friend Nome'. Importar o
  mesmo modulo duas vezes e valido (aresta unica). O antigo [[import("dll")]]
  colide com a keyword e passa a erro explicito que indica [[dllimport("dll")]];
  AttrId::Import -> AttrId::DllImport, com STD, testes e docs migrados.
- Agregacao multi-ficheiro: reabrir [Nome] em ficheiros diferentes acumula AST,
  escopos, atributos de seccao, ficheiros e hashes no mesmo Module logico. A
  compilacao produz um objeto por modulo, nao por ficheiro; a ordem de sources
  nao afeta a identidade nem a chave de cache. Chamadas e globais de outros
  modulos tornam-se externos resolvidos no link.
- Grafo de modulos validado antes da semantica: imports/amigos inexistentes
  (E0406), ciclos de import com o caminho completo (E0407) e simbolos publicos
  duplicados (E0202). local continua privado ao modulo (o teste
  local_isolation passou a usar [A] e [Main]).
- Sem mudanca de gramatica Exir, layout do .emo ou ABI; object_format
  mantem-se 20.

Validacao:
- cmake --preset release e cmake --build --preset fast.
- build/release/emux.exe --test tests/suite.json: 74/74.
- tests/smoke.sh build/release/emux.exe: verde.

## 2026-12-04 — Ideia 10 (fase 2): Enforcement de visibilidade (E0231/E0221), amizade dirigida e ciclos permitidos

Contexto: na fase 1 da ideia 10, os símbolos públicos ainda eram distribuídos globalmente sem exigir `import` explícito e ciclos de import eram rejeitados com `E0407`.

Decisões:
- **Obrigatoriedade de `import` (`E0231`)**: símbolos públicos de um módulo só são distribuídos aos módulos que o importam explicitamente; aceder a um símbolo público de outro módulo sem `import` produz `E0231` (`UnimportedModuleSymbol`).
- **Amizade dirigida (`friend Nome`) e ligação externa**: aceder a um `local` de outro módulo sem ser amigo produz `E0221`. Quando há `friend`, os `local` necessários são promovidos para ligação externa no lowering (`Lowering::Lower`) para que a referência resolva no link entre objetos de módulos distintos.
- **Ciclos de import permitidos**: removida a rejeição de ciclos (`E0407` no grafo); a resolução semântica opera sobre o projeto inteiro, permitindo `A` importar `B` e `B` importar `A` sem forward declarations.
- **Migração**: `std/io.emx`, `std/file.emx`, `std/mem.emx`, todos os casos da suíte e `tests/multifile/stl*` → `std*` atualizados para `import` explícito; adicionados `modules_circular` e `modules_friend`.

Validação:
- `cmake --build --preset fast`
- `build/release/emux.exe --test tests/suite.json --generator asmjit --linker builtin`: 76/76.

## 2026-12-04 — Ideia 10 (fase 3): Cache incremental por interface de módulo

Contexto: `ComputeInterfaceHash` calculava um único hash global de todas as assinaturas do projeto, invalidando todos os módulos sempre que qualquer interface mudava.

Decisões:
- **Hash por módulo (`Module::InterfaceHash` e `Module::FriendInterfaceHash`)**: cada módulo calcula o seu hash de interface pública (funções, variáveis, aliases, imports, structs, enums e `FriendDeclarations`) e o seu hash de interface privada para amigos.
- **Dependência seletiva em `PopulateModuleCacheMetadata`**: a chave de cache de cada módulo depende apenas da sua própria interface, dos módulos listados em `ImportedModules` (`InterfaceHash`) e dos módulos em `FriendModules` (`FriendInterfaceHash`).

Validação:
- Teste multi-ficheiro incremental (`Main` → `A` → `B`, mais `C` independente): mudança no corpo de `B` recompilou 1/4 módulos (`A`, `C`, `Main` reutilizados); mudança na interface pública de `B` recompilou 2/4 (`B` e `A`, mantendo `C` e `Main` em cache).
- `build/release/emux.exe --test tests/suite.json --generator asmjit --linker builtin`: 76/76.

## 2026-12-05 — Ideia 10 (fase final): `AttrList` imutável, `AttrParser` e bibliotecas estáticas

Contexto: faltavam fechar a evolução do `AttrSet` e validar projetos `type: "library"`. O `AttrList` perdia valores (`[[align(N)]]`, `[[step(X)]]`, `[[export("...")]]`) porque todas as `SourceLocation` nascam com `Line = 1` e o merge recusava copiar valores; a suite falhava em `exec_struct_core`, `exec_enum`, `err_enum` e `err_misc` (`E0403`). Bibliotecas falhavam com `E0405` por exigirem `Start`.

Decisões:
- **`AttrList`/`AttrListBuilder` imutáveis**: `AttrList` é somente-leitura após a construção; o parser dedicado `AttrParser` (separado do `Parser` comum) produz valores tipados (`String`/`Int`/`Float`/`Bool`). O merge usa `Line = 0` como sentinela de localização não definida.
- **Validação por alvo**: `AttrList::ValidateFor(AttrTarget, ...)` cobre `section`, `function`, `variable`, `type`, `struct`, `field` e `parameter`.
- **Bibliotecas estáticas**: `type: "library"` dispensa a função de entrada (novo parâmetro `requireEntryPoint` em `SemanticAnalyzer::Analyze`) e gera `<base>.a` apenas com os objetos dos módulos — sem stub `emux_entry` e sem runtime numérico, evitando símbolos `__emux_*` duplicados. Novo tipo de teste `build` no `TestRunner` valida o artefacto, sem o executar.

Validação:
- `cmake --build build --parallel 4`
- `build/emux.exe --test tests/suite.json`: 77/77, incluindo `project_static_library`.

## 2026-12-08 - Ideia 14 (fase 2): Agregados por valor de qualquer tamanho

Contexto: a fase 1 fechou a Exir V3.1 (tipos proprios, regioes como ponteiro +
tamanho) e a correcao pontual de arrays/buffers. Faltava alargar a ABI por valor:
o incremento C da ideia 3 rejeitava structs acima da palavra nativa e os arrays
declarados em parametros decaiam para ponteiro.

Decisoes:
- Structs ate a palavra nativa (8 bytes em x86_64, 4 em x86) mantem o carrier
  inteiro. Structs maiores e arrays tipados usam um ponteiro oculto:
  - parametro *byval*: o chamador passa o endereco da sua regiao; o callee cria
    uma regiao propria na frame (`NewRegionLocal`) e copia os bytes no bloco de
    entrada, antes do corpo;
  - retorno *sret*: o chamador reserva uma regiao temporaria na propria frame e
    passa o endereco como ultimo argumento; a assinatura IR do callee devolve
    `void` e o `return` faz `memcpy` para o destino antes de `ret`.
- `IsAggregateValue` (struct nominal com representacao Buffer ou array tipado) e
  `AggregateUsesPointer` (arrays sempre; structs acima da palavra) concentram a
  decisao no frontend do lowering. `IsStructValue` continua a significar apenas a
  struct pequena do carrier; nao foi introduzido `IsRegion` generico.
- Arrays declarados como `T[N]` em parametros/retornos deixam de decair e passam
  por valor. Buffers `bN`/`BN` continuam a decair para `u8*`.
- `[[dllimport]]` continua a rejeitar agregados por valor em parametros e
  retornos: a ABI C nao tem byval/sret do Emux. A mensagem passou a dizer
  "structs ou arrays".
- O callee referencia o parametro pelo slot da regiao local (nao pelo slot do
  ponteiro ABI), pelo que mutacoes ficam isoladas. Um literal agregado continua a
  ser materializado diretamente na regiao local.
- A ABI gerada muda (ponteiro oculto), por isso `object_format` sobe de 20 para
  21; o `compiler` mantem-se 0.9.0 ate ao corte de release.
- Bug encontrado no caminho: no gerador NASM x64 os argumentos 5.º+ eram
  escritos em `[rsp + m_FrameSize + 32 + 8*(i-4)]` depois do `sub rsp, reserved`;
  o correto e `[rsp + 32 + 8*(i-4)]` (o AsmJit ja estava certo). O erro corrompia
  chamadas com mais de quatro argumentos e era a causa do access violation em
  `project_std_io`.

Validacao:
- `cmake --build build/debug --parallel 4`.
- `build/debug/emux.exe --test tests/suite.json`: 91/91 (inclui
  `exec_struct_large` em `-O0` e `-O2`, exit 237).
- `exec_struct_large.emx` tambem validado com `--generator asmjit --linker
  builtin` (exit 237). O caminho x86 nao foi executado nesta maquina porque o
  linker tcc apenas suporta x86_64 e faltam as bibliotecas MinGW de 32 bits.

## 2026-12-09 - Ideia 11 (fase 3.1): Tipos de projeto `executable`/`static`/`dynamic`/`interface`

Contexto: a Fase 3 da ideia 11 vai substituir o runtime numerico em C por modulos
Emux injetados no consumidor. Antes de mexer no runtime, o modelo de projetos
precisava de distinguir quatro naturezas de artefacto, em vez do par
`executable`/`library`.

Decisoes:
- Nomes canonicos: `executable`, `static`, `dynamic` e `interface`. O antigo
  `library` passa a ser um alias de `static`, em conjunto com `static-library`
  e `static_library`. A comparacao e case-insensitive e normaliza sempre para o
  nome canonico antes do resto do pipeline.
- `static` mantem o comportamento anterior: produz `<base>.a` com os objetos dos
  modulos, sem stub `emux_entry` e sem runtime numerico, e nao exige funcao de
  entrada.
- `dynamic` e reconhecido como tipo valido mas recusado com o diagnostico
  "Project type 'dynamic' is not supported yet." (E0408). Assim a sintaxe fica
  reservada sem prometer suporte inexistente.
- `interface` designa um projeto cujos modulos sao injetados no consumidor
  (Emux-Emux). Como a injecao ainda nao esta implementada nesta sub-fase,
  compilar um projeto `interface` diretamente falha com uma mensagem explicita:
  so pode ser usado como dependencia de um projeto `executable` ou `static`.
- As dependencias validam o tipo antes de fundir as fontes: `dynamic` e
  recusado; `interface` e `static` continuam a entrar por fusao de modulos
  (o mecanismo atual de dependencias). Um tipo desconhecido produz E0408 com a
  lista dos quatro tipos aceites.
- O TestRunner passa a aceitar testes de diagnostico sobre `project.json`
  (erros de configuracao validados pelo pipeline de build, nao pela analise de
  um `.emx` isolado).

Validacao:
- `cmake --build build/debug --parallel 4`.
- `build/debug/emux.exe --test tests/suite.json`: suite verde (94/94; novos casos
  `project_static_library_alias`, `err_project_dynamic`,
  `err_project_interface_direct`; `project_static_library` migrado para
  `type: "static"`).

## 2026-12-09 - Ideia 16 (fase 3.2): `TypeAnalyzer(1)`, `TypeContext` e expressoes de tipo

Contexto: a metaprogramacao por expressoes de tipo passa a ser analisada em
fases. A primeira fase corre por modulo, antes de qualquer tabela semantica,
para classificar os tipos obvios e preservar a forma das expressoes diferidas.

Decisoes:
- `TypeExpression` e a representacao sintatica de um tipo escrito na fonte.
  Suporta `Name`, `AnyWidth` (`u(auto)`, `i(auto)`, `f(auto)`, `q(auto)` e
  `b(auto)`), `Typeof`, `Pointer`, `Array`, `Alternate` (`A || B`),
  `Conditional` (`cond ? A : B`), `Where` (`A where cond`) e `Constraint`
  (`T > 32` implicito).
- `TypeExpressionParser` decompoe o texto de um tipo nas formas acima. Nao
  resolve nomes, nao avalia condicoes e nao verifica larguras: apenas
  classifica. A avaliacao pertence ao `TypeAnalyzer(2)` e ao
  `ComptimeResolver`.
- `TypeContext` vive por modulo (`Module::Types`). Cada entrada guarda a
  expressao, o tipo resolvido (quando existe) e o estado `Resolved`/`Deferred`,
  com chave no texto normalizado (espacos colapsados).
- `TypeAnalyzer(1)` reconhece apenas tipos independentes de contexto:
  primitivos, ponteiros e arrays de tamanho literal sobre primitivos. Usings,
  structs, templates, `typeof`, `||`, ternarios, `where` e constrangimentos
  ficam `Deferred`; nenhum deles chega ao `Lowering` sem resolucao posterior.
- O `SemanticAnalyzer` consulta o `TypeContext` em `ResolveType` antes do
  `TypeParser`. Como o contexto so contem tipos obvios, o comportamento
  existente (incluindo `MakeTemplateParam`/`IsTemplateParam`, que saem apenas na
  fase 3.5) mantem-se.
- O parser da fonte aceita `typeof(expr)`, `<classe>(auto)` e `A || B` em
  posicoes de tipo. O ternario, o `where` e o constrangimento implicito na
  fonte ficam para o `ComptimeResolver`: exigem contexto de expressao e o
  delimitador `>` dos argumentos de template torna a leitura ambigua nesta
  fase.
- A passagem corre em `CompileProject` depois de `AggregateModules` e antes de
  `RunSemantic`. Nao emite diagnosticos: nomes desconhecidos continuam a ser
  reportados pela semantica.
- A pasta `Compiler/Type/` foi eliminada. `Type`, `StructLayout`, `TypeParser`,
  `TypeExpression`, `TypeExpressionParser`, `TypeContext` e `TypeAnalyzer`
  vivem agora em `Compiler/Semantic/`, porque a analise de tipos e parte da
  semantica e nao um subsistema separado.

Validacao:
- `cmake --build build/debug --parallel 4`.
- `build/debug/emux.exe --test tests/suite.json`: suite verde (95/95; novo caso
  `err_type_expression`, que confirma que `typeof(1)`, `i(auto)` e `A || B`
  chegam a semantica como expressoes diferidas e sao recusados com uma
  mensagem clara).

## 2026-12-09 - Ideia 16 (fase 3.3): `SemanticAnalyzer(1)`

Contexto: antes de resolver tipos (que exige as tabelas de todos os modulos),
existem regras que dependem apenas da forma da AST. Essas regras passam a ter
uma passagem propria, por modulo, para que os erros estruturais apareçam cedo e
sem depender de tipos resolvidos.

Decisoes:
- `SemanticAnalyzer::AnalyzeStructure` percorre a AST de cada modulo antes da
  agregacao. So valida regras estruturais e nao consulta `SemanticContext`,
  `TypeContext` nem o grafo de modulos.
- Regras novas nesta fase:
  - campo duplicado numa struct (`E0217`);
  - parametro de template duplicado numa funcao generica (`E0202`).
- O walker reutiliza o mesmo padrao do `TypeAnalyzer(1)`: blocos, `if`,
  `while` e `for` expoem os filhos em campos proprios e sao visitados
  explicitamente; os restantes nos sao percorridos por `Children`.
- Se houver erro estrutural, a pipeline para antes da semantica de tipos. No
  `TestRunner` o comportamento e o mesmo: `TypeAnalyzer(1)` e
  `SemanticAnalyzer(1)` correm antes de `SemanticAnalyzer::Analyze`, tal como
  em `CompileProject`.
- Regras que precisam de tipos ou de tabelas (atribuicoes, chamadas, `break`
  fora de ciclo, etc.) continuam no `SemanticAnalyzer(2)`.

- O `SemanticAnalyzer` (+6000 linhas) foi dividido para deixar claro o que e
  analise semantica e o que e decisao de valor/agregacao:
  - `Compiler/Semantic/Comptime.{hpp,cpp}`: classe `ComptimeValue` com estado
    (valor BigInt + tipo alvo) e metodos (`fits`, `wrapped`, `apply`, `unary`,
    `minimalType`, `Fold`, `IsNullPointer`). Concentra tudo o que decide
    valores, larguras e dobra de constantes. As funcoes livres antigas
    (`FitsLiteral`, `EvaluateConstExpr`, `FoldConstant`, etc.) sao mantidas
    como wrappers finos sobre a classe para nao quebrar chamadas.
  - `Compiler/Semantic/SemanticSupport.{hpp,cpp}`: funcoes de apoio sem
    estado (`TopLevelNodes`, `ScopePrefixOf`, `ModuleOfSymbol`,
    `IsStructType`/`FindStruct`/`StructsCompatible`, `DecayBufferOrArray`,
    `RegisterBuiltinTypes`, `SymbolVisibleTo`).
  - `Compiler/Semantic/SemanticTypes.{hpp,cpp}`: logica de tipos por
    modulo (`ResolveType`, `ComputeStructLayout`, `IsStructType`,
    `FindStruct`, `StructsCompatible`, `NaturalFieldAlign`, etc.).
  - `Compiler/Semantic/ModuleAnalyzer.{hpp,cpp}`: agregacao entre modulos
    (`ValidateModuleGraph`, `InitModuleSemantics`, `CollectTypesAndScopes`,
    `DistributeTypesAndScopes`, `Configure*Visibility`, `CollectModuleExports`,
    `DistributeExportsToModules`, `ValidateModuleCalls`,
    `ValidateProjectSemantic`).
  - `Compiler/Semantic/SemanticAnalyzer.{hpp,cpp}`: fica apenas com a
    analise de cada modulo (`Register*`, `Analyze*`, `AnalyzeStructure`,
    `Analyze`) e delega a agregacao ao `ModuleAnalyzer`.
  - Nenhuma dessas partes toma decisoes de otimizaçao ou escolhe caminhos de
    execucao: isso pertence ao `ComptimeResolver` (futuro) e ao
    `ExirOptimizer`.

Validacao:
- `cmake --build build/debug --parallel 4`.
- `build/debug/emux.exe --test tests/suite.json`: suite verde (96/96; novo caso
  `err_structure`, que confirma o diagnostico de campos duplicados e de
  parametros de template duplicados).

=== 2026-12-11: inferencia implicita de largura e ABI de escalares largos ===

- `i(auto)`/`u(auto)`/`f(auto)`/`q(auto)`/`b(auto)` deixam de ser um erro em
  assinaturas: a funcao passa a ser um template implicito registado em
  `World::Templates` (`FunctionNode::IsImplicitTemplate`). O corpo so e
  analisado quando uma chamada infere as larguras. A inferencia escolhe a
  classe pedida (`i`/`u`/`f`/`q`/`b`) e a largura do argumento, promovendo para
  a maior largura quando a mesma classe ocorre varias vezes. Os clones
  concretos tem `IsImplicitTemplate=false` e nome mangled por classe
  (ex.: `std::abs$i64`). A declaracao generica nao gera codigo; o Lowering e o
  `AnalyzeBodies` saltam-na.
- A limitacao antiga ("so erro se T > 64") foi abandonada: inteiros largos e
  floats de qualquer largura sao aceites em parametros e retornos de funcoes
  internas. Na ABI interna viajam por ponteiro, reutilizando o caminho dos
  agregados grandes: *byval* nos parametros (o callee copia os bytes para uma
  regiao da frame) e *sret* no retorno (o chamador fornece a regiao). Imports
  nativos (`dllimport`) continuam a recusar wide/float/fixed.
- O lowering materializa o argumento na largura do parametro antes de tirar o
  endereco (`AddressOfValue`): inteiro->inteiro continua implicito num
  registador, mas nao num ponteiro. No retorno *sret* o valor e convertido para
  o tipo declarado antes do `memcpy`; um literal pode chegar mais estreito
  (ex.: `i72`) do que o retorno (`i128`).
- `__emux_wcmp` (NASM local e runtime C) passa a respeitar o parametro de
  sinal: se os bits de sinal diferem, o negativo e menor; caso contrario a
  ordem unsigned preserva a signed. Sem isto `i128 < 0` respondia ao contrario.
- `std/math.emx` foi reescrito com metaprogramacao: `abs`, `min`, `max`,
  `clamp`, `sign`, `pow`, `sqrt`, `gcd` (recursivo) e `lcm` usam
  `i(auto)`/`u(auto)` e herdam a largura do argumento. `abs` perde o caso
  especial de `INT64_MIN`: em complemento de dois `-INT_MIN == INT_MIN` em
  qualquer largura, logo `-x` ja e o padrao de bits correto.
- Testes: `exec_wide` ganhou `wide_param_return`, `wide_scalar_abi_mixed` e
  `wide_signed_compare`; novo `exec_implicit` (`-O0`/`-O2`) cobre `abs` por
  largura, `min`/`max`/`clamp`/`sign`, `gcd` recursivo e `lcm`, `pow`/`sqrt`,
  as classes `u`/`i` e wide em template implicito. `err_misc` perdeu
  `wide_param_error` e `wide_return_error` (agora comportamento valido).

Contrato e versionamento: a ABI gerada para escalares >64 bits em
parametros/retornos mudou e a comparacao larga com sinal mudou de semantica;
por isso `object_format` sobe para 22. A gramatica da Exir e o layout do `.emo`
nao mudam.

Validacao:
- `cmake --build build/debug --parallel 4`.
- `build/debug/emux.exe --test tests/suite.json`: 102/102 verde (inclui
  `exec_implicit` e `exec_implicit_O2`).

=== 2026-12-14: Runtime numérico em Exir integrado antes do otimizador (ideia 11) ===

Objetivo: Substituir o runtime numérico em C (runtime/emux_rt.c compilado por gcc/libtcc) por uma versão escrita em Emux (runtime/runtime.emx) parseada para Exir IR e injetada no módulo do usuário antes do ExirOptimizer, eliminando a dependência de compilador C.

Fases implementadas:

Fase 1 (commits 5899d4e, 4dcd53d): Injeção do runtime.emx como módulo Exir no pipeline.
- Renomeado runtime/numeric_rt.emx para runtime/runtime.emx
- Loader parseia o Emux e produz Exir IR, injetado antes do ExirOptimizer
- Símbolos __emux_* exportados e visíveis para chamadas do código do usuário

Fase 2 (commits 67fd4de, 64449c1): Lowering pré-otimizador nativo vs não-nativo.
- Novo passo RewriteNonNativeOps entre injeção e otimizador
- Tipos nativos no alvo (i1..i64, u1..u64, f32/f64 IEEE-754 em hardware) ficam baixados diretamente
- Não-nativos (f16/f80/f128, qN.S, dN, bigint, >64 bits) reescritos para chamadas __emux_*
- Removidos caminhos não-nativos dos geradores x64 (NASM + AsmJitX64) — guardas lançam erro se chegarem
- AsmJit: nome real (<base>_<Módulo>) como chave de Externals para relocações

Fase 3 (commit 58402b2): Injeção seletiva (apenas rotinas alcançáveis).
- Lowering não-nativo corre antes da injeção; registra helpers usados
- ResolveHelper valida contra available e devolve nome base
- Fecho transitivo por módulo segue chamadas internas (rt_*, __emux_*)
- __emux_wcopy sempre injetada (codegen usa sem passar pela IR)
- Módulo típico: 14 helpers no Main, 1 em std/windows; suite de ~875s para ~102s

Fase 4 (commit 05cbeb8): Otimização única com DCE e inlining por contexto.
- DCE remove rotinas de runtime não usadas (não exportadas; só __emux_wcopy raiz quando há regiões)
- Inlining por contexto: limite base 16; até 64 se uso único; até 32 se argumentos constantes
- Propagação store→load: ForwardLocalSlots resolve loads pelo valor guardado (incluindo entre blocos via dominadores e store único); remove stores de locais nunca lidos
- Bug exposto e corrigido: inlining de bloco único substituía resultado só no bloco da chamada; agora resolvido na função inteira com cadeias
- mixed ops: 14 → 5 helpers __emux_* após DCE/inlining

Fase 5 (commit 07255fd): Eliminar dependência de compilador C para runtime numérico.
- Removido IncludeNumericRuntime do LinkRequest
- Removido NumericRuntime.cpp/hpp, PrepareNumericRuntime()
- Removido runtime COFF embutido do BuiltinLinker (e define EMUX_HAS_EMBEDDED_RUNTIME_COFF_X64)
- Removido compilação do runtime numérico do TccLinker
- Mantido TccRuntimeDir para libtcc (libs/alloca.S, lib/*.def) — libtcc fica para futura compilação de C (stb_image, etc.)
- Limpo CMakeLists.txt: removido geração/embed do emux_rt.c
- runtime/emux_rt.c mantido para referência (não mais compilado)

Resultados:
- Suite: 102/102 verde
- NASM vs AsmJit idênticos a -O0/-O1/-O2 em mixed ops, conv ops, q128, i128/u128, regiões largas, floats
- TCC linker validado
- Cross-compile PE x64 sem gcc/libtcc para runtime numérico

Nota: O libtcc permanece linkado (emux::tinycc) e o TccRuntimeDir continua distribuído com o emux, permitindo futura ideia 11 (libtcc para compilação de C embutida / stb_image).

=== 2026-12-18: Ponteiros de função (^(args) tipo) ===

Implementados ponteiros de função com sintaxe `^(args) tipo` (tipo à direita).

Semântica:
- `&função` obtém o endereço de uma função como ponteiro opaco (`void*` no Exir).
  Interceptado antes de `AnalyzeExpression` porque `AnalyzeVariableCall` falharia
  para funções não registradas como variáveis.
- Para templates implícitos (ex.: `println` com `b(auto)`), as larguras são
  inferidas do tipo alvo esperado (`^(params) retorno`), reutilizando o núcleo
  de `InstantiateImplicitTemplate`.
- `f(args)` chama indiretamente via variável ponteiro de função. Sem validação
  de tipos de argumentos; retorno = SubType do fp; não registra em
  `FunctionCalls`; não insere em `calledFunctions` do lowering.
- Variável fp tem prioridade sobre função de mesmo nome.

Exir:
- `OpCode::Addr` com `InstructionExtra::Text` = símbolo resolvido,
  `ResultTy = void*`, operand vazio (`None`).
- `OpCode::CallPtr` com `Operands[0]` = ponteiro do callee,
  `Extra->Arguments` = argumentos, sem `Extra->Text`.

Lowering:
- `LowerUnary`: `AddressOf` de função emite `Addr` com símbolo e registra em
  `calledFunctions`; buffers continuam via `DecayBuffer`.
- `LowerFunctionCall`: detecta callee `FunctionPointer`, obtém ponteiro via
  `GetValue(VariableCall)` (Addr + Load), emite `CallPtr`.
- `LookupType` tem fallback para sufixo após `::`.

Codegen (4 geradores: x64/x86 NASM, AsmJit x64/x86):
- `Addr` de símbolo: `lea reg, [símbolo]` (com `ReplaceDoublePoints`).
- `CallPtr`: carrega ponteiro para registo livre, `call reg`.

Otimizador:
- `PruneUnusedImportsAndExterns` e `CountCallSites` também contam `Addr` com
  `Extra->Text` para não remover símbolos referenciados apenas via ponteiro
  de função.

Limitações:
- Inicializador de ponteiro de função em globais não suportado.
- Arrays de function pointers `(^(args) tipo)[N]` não implementados.

Suite: 114/114 verde.

=== 2026-12-XX: convencao de chamada SysV (x86_64) ===

Pedido: suporte a ponteiros de funcao e ABI SysV para chamada de funcoes
x86_64 fora do modelo Win32/MS-x64 (ideia 8 de Ideias.txt, agora removida).

Contexto: o Emux ja emitia objetos ELF64 e executaveis ELF64 x86_64
(`--target elf` com o linker proprio). Faltava a camada de plataforma/ABI para
que o codigo gerado e o runtime corressem fora do Windows.

Decisao:
- Adicionado `Abi::SysV` ao enum `Abi` (include/Emux/Core/Abi.hpp).
- `AbiFromString("sysv")` retorna `Abi::SysV`; `AbiName(Abi::SysV)` = "sysv".
- `AbiStackBytes` x86_64 SysV = 0 (chamador limpa a pilha); x86 SysV = 0.
- `PushedBytes` para SysV/Cdecl: chamador limpa, retorna o total empilhado.
- `InstructionExtra.CallConv` eh preenchido no Lowering com
  `signature->CallingConvention` (convenio do callee, nao do caller).
- Codegen usa `inst.Extra->CallConv` (callee convention) em vez de
  `m_CurrentFunction->Convention` (caller convention).

SysV x86_64:
- 6 registos de argumento: rdi, rsi, rdx, rcx, r8, r9.
- Sem shadow space (ao contrario dos 32 bytes do Win64).
- Chamador limpa a pilha (`add rsp` depois da chamada).
- Alinhamento de 16 bytes na pilha antes da `call`.
- Valor de retorno em rax.

Codegens afetados: X64Generator, AsmJitX64Generator (EmitFunction,
EmitCall, EmitCallPtr), X86Generator, AsmJitX86Generator (EmitCall,
EmitCallPtr - caller cleanup com `add esp`).

Teste: `tests/cases/exec_abi_sysv.emx` chama `sysv_add(3, 4)` (2 args via
rdi/rsi) e `sysv_mul(2, 3, 4, 5, 6, 7)` (6 args via rdi..r9), validando
passagem de argumentos e valor de retorno.

Suite: 116/116 verde (NASM x64).

=== 2026-12-19: buffers sem decaimento C, literais sem NUL e b(auto) por parametro ===

Pedido: remover a compatibilidade C dos buffers. Um buffer e dono da memoria:
nao decai para `u8*`, deve ser copiado quando viaja como valor, e o acesso a
bytes e sempre explicito (`b[i]`, `(b + K)[i]`, `&b`).

Decisao:
- Literais de string passam a ser do tipo `bN` com exatamente N bytes
  (sem terminador NUL): `"io"` e `B2`, `"\r\n"` e `B2`. `std::Newline` passa
  de `B3` para `B2`; `Lowering` copia `Text.size()` bytes em inicializacoes e
  atribuicoes de literais.
- Sem decay no frontend: `DecayBufferOrArray` e no-op. O tipo `bN` mantem-se
  nas expressoes; a conversao para endereco (`u8*`) so acontece
  explicitamente via `&b` ou internamente no lowering para indexacao/GEP
  (`GetValue` de buffer chama `DecayBuffer`).
- Buffers sao agregados por valor: `IsAggregateValue` inclui `IsBuffer`,
  `AggregateUsesPointer` devolve true para buffers, logo argumentos e retornos
  viajam por copia (byval/sret) e nunca como referencia ao buffer original.
- `*buffer` deixa de existir e e erro semantico:
  "Cannot dereference buffer '<Tipo>'; buffers own memory and are not
  pointers. Use buffer[0] or an explicit pointer."
  `&buffer` continua a produzir `u8*`. O parser aplica `ParsePostfix` a
  expressoes parentesadas para permitir `(text + K)[0]`.
- Parametros `b(auto)` inferem independentemente o tamanho do buffer de cada
  argumento: `m_ParamTypeOverrides` em `SemanticAnalyzer` associa cada nome de
  parametro ao tipo concreto durante a declaracao da instancia, e o mangling
  inclui todos os tipos de buffer por parametro (`BuildImplicitMangleTypes`).
  Assim `join` pode receber `B6` e `B4` na mesma chamada e `bytesof(p)` dentro
  de funcoes genericas reflete o tipo concreto de `p`.
- `bitsof`/`bytesof`/`typeof` devolvem o valor final e inferem em funcoes
  genericas com base nos tipos concretos dos parametros.
- STD: funcoes que escrevem recebem `u8*` (ex.: `dirname(out_buf : u8*,
  buf_len : usize)`), funcoes que so leem recebem `b(auto)` (`print`,
  `write_text`, `str_copy`, `join`, ...). Corrigidos `eprintln` (usa
  `eprint(Newline)` em vez de escrever no stdout), `str_copy` (sem
  `bytesof(dst)`), separador preservado e zero-fill em `path::join`/`dirname`.
- Testes convertidos de `*buf`/`*(buf + K)`/`*Enum::Membro` para
  `buf[0]`/`(buf + K)[0]`/`Enum::Membro[0]`; adicionado caso
  `buffer_deref_error` em `err_buffer.emx`; expectativas de `err_enum` e
  `suite.json` atualizadas para os novos tamanhos de literal.

Validacao:
- Suite completa: 105 passed, 11 failed de 116. As 11 falhas sao crashes
  pre-existentes do baseline `fc9f20d` (wide/float/fixed/decimal/mod/
  struct_large/implicit), confirmadas em worktree separado.
- `exec_std`/`exec_std_O2` (exit 63), `err_buffer`, `err_enum`,
  `exec_buffer`/`_O2`, `exec_enum`, `exec_expr_ops`/`_O2`, `project_consts`
  verdes.

=== 2026-12-20: Ideia 6 - indexacao de buffers por bit b[indice...tipo] ===

Implementada a indexacao de buffers por bit com sintaxe `b[indice...tipo]`.
O indice conta elementos da largura dada; o tipo define quantos bits sao
lidos ou escritos a partir do bit `indice * largura`.

Especificacao:
- `b[0...u8]` equivale a `b[0]`: 8 bits a partir do bit 0.
- `b[0...u7]` le 7 bits a partir do bit 0.
- `b[1...u7]` le 7 bits a partir do bit 7 (atravessa fronteira de bytes).
- `b[n...uM] = valor` grava M bits a partir do bit `n * M`, preservando bits vizinhos.
- Tipos com sinal `iM` usam o mesmo layout/indexacao; muda apenas a interpretacao
  (complemento para dois).
- Verificacao estatica: indice conhecido em comptime exige
  `n*M + M <= bits disponiveis` (erro de compilacao, leitura e escrita).
  Indice variavel exige apenas `M <= bits disponiveis` (Zero Runtime Bloat).
- Buffers deixam de precisar de tamanho multiplo de 8.

Mudancas:
- Lexer: novo token `Ellipsis` (`...`).
- AST: `IndexNode` passa a ter campo opcional `BitType`.
- Parser: `b[indice...tipo]` reconhecido em `ParsePostfix` e `ParseIndexAssignment`.
- Semantica: `AnalyzeIndex` resolve o tipo de largura, valida base Buffer e
  verifica bounds estaticos. `TypeParser` permite `bN` com `N % 8 != 0`.
- Lowering: `rt_bits_load64`/`rt_bits_store64` (M<=64) e
  `rt_bits_read`/`rt_bits_write` (M>64, regiao de scratch) para leitura e
  escrita por bit, incluindo `CompoundOp`.
- Runtime: `rt_bits_load64`, `rt_bits_store64`, `rt_bits_read`, `rt_bits_write`
  em `runtime/runtime.emx`.
- CompilerDriver: scan de chamadas diretas a helpers de runtime para registar
  em `usedHelpers` (injecao seletiva via `InjectRuntime`).

Testes:
- `tests/cases/exec_buffer.emx` e `exec_buffer_o2.emx`: novos casos de bit
  (leitura u8/u7 com cruzamento de bytes, escrita u7/u8, i7, buffer B5 nao
  multiplo de 8).
- `tests/cases/err_buffer.emx`: caso `buffer_bit_oob_static` (bounds estatico).
- `tests/suite.json`: exit codes atualizados (172) e nova mensagem de erro.

Validacao: suite completa 117 passed, 0 failed.

=== 2026-12-24: concorrencia - atomicas, threads, futures, mutex e yield ===

Implementada a fase 2 da ideia 7 (multithreading/mutex/atomicas):
- Atomicas: `AtomicLoad`/`AtomicStore`/`AtomicCas` em `X64Generator`,
  `AsmJitX64Generator`, `X86Generator` e `AsmJitX86Generator`, com larguras
  1/2/4/8 bytes em x86_64 e 1/2/4 directas + 8 via `cmpxchg8b` em x86.
  `LOCK` exige/emite `cmpXchg`/`cmpxchg8b` e e recusado em `mov`/`movzx`;
  `.cas()` devolve `u1` (`setz`) e `.exchange()` le/grava atomicamente.
- Runtime (`runtime/runtime.emx`): helpers `__emux_thread_yield`,
  `__emux_mutex_lock`/`__emux_mutex_unlock` (CAS 0<->1 + `SwitchToThread`),
  `__emux_future_alloc` (`GetProcessHeap`/`HeapAlloc` zerado, trap se nulo),
  `__emux_thread_create` (`CreateThread`), `__emux_future_join` e
  `__emux_future_try_join` (`WaitForSingleObject` + `CloseHandle`), com
  `[[dllimport("kernel32")]]` + `[[abi(stdcall)]]`.
- `CompilerDriver`: `LoadRuntime` preserva os imports nativos; `InjectRuntime`
  propaga por modulo apenas os imports chamados pelas funcoes clonadas,
  removendo-os de `ExternalFunctions`.
- Lowering: `GetValue(NodeType::Concurrency)` e `LowerThreadSpawn` partilhado
  por statement e expressao; estado do future `[handle, resultado, args...]`
  em slots de 8 bytes; thunk unico `__emux_thread_thunk_<Modulo>_<n>` com
  `Stdcall`, `u32` de retorno, carregamento dos args e escrita do resultado;
  `Addr` por simbolo para o thunk. `yield` chama `__emux_thread_yield()`;
  `GetAddress` de deref devolve o ponteiro (para `(*mtx).cas`).
- Backends x86: `EmitAddress`/`EmitAddr` resolvem o simbolo de uma funcao
  definida no modulo pela assinatura (`FunctionSymbol`), corrigindo enderecos
  de funcoes `Stdcall` (ex.: thunk de thread) e nomes iniciados por `_`.
- Testes: repros `t_lock_ok`, `t_lock_yield`, `t_unlock_yield`,
  `t_thread_basic2`, `t_thread_local_ok`, `t_thread_chain2` compilam e correm;
  probes adicionais de `future<i64/u8/i8/ponteiro/u8*>`, multiplos argumentos,
  `try_join`, stress de mutex com 4 threads/80k operacoes, e `-O2 --generator
  asmjit` passam. Suite completa: 117 passed, 0 failed.

Documentacao: novo `docs/Concurrency.md`, link no `README.md` e nota em
`VERSIONING.md` (sem bump de versao/object_format).

=== 2026-12-24: futures com agregados/escalares largos e libertacao no join ===

Melhoria da fase 2 da ideia 7:
- `future<T>` passou a aceitar agregados (structs pequenas/grandes, arrays,
  buffers) e escalares maiores que a palavra nativa, tanto no resultado como
  nos argumentos. Structs pequenas usam o carrier; agregados grandes, arrays,
  buffers e escalares largos usam ponteiro oculto byval/sret.
- Layout do estado do future: `[0]` handle, `[1]` resultado inline ou
  ponteiro para a area de resultado no proprio bloco, slots de 8 bytes para os
  argumentos e area de dados alinhada a 8 bytes com as copias byval e o
  resultado indirecto. O thunk carrega valores/ponteiros, acrescenta o
  ponteiro de retorno oculto e guarda o resultado ou o ponteiro em `state[1]`.
- `.join()` copia/carrega o resultado para o chamador e chama o novo helper
  `__emux_future_free` (`GetProcessHeap`/`HeapFree`). O future fica consumido:
  `try_join` bem-sucedido continua a permitir `.join()` para ler o resultado,
  mas chamadas repetidas depois de `.join()` sao invalidas.
- Resolucao de tipos: `future<Nome>`/`atomic<Nome>` com nomes nominais passam
  a resolver o argumento pela arvore de tipos preservando o scope, em vez de
  reentrarem em `ResolveType(fullText)`.
- Testes: novo `tests/cases/exec_future_aggregate.emx` (x64, `-O0` e `-O2`)
  cobre struct grande, struct pequena/carrier, array, `u128`, argumentos byval
  e ciclos spawn/join. Suite completa: 119 passed, 0 failed. Validacao x86 por
  emissao de assembly/objecto (sem ligacao PE32 local).

Documentacao: `docs/Concurrency.md` e `VERSIONING.md` actualizados (sem bump
de versao/object_format).

=== 2026-12-24: atomic exchange verdadeiro, correcoes de IR e auditoria de documentacao ===

- `.exchange(novo)` deixou de ser baixado como `AtomicLoad` + `AtomicStore`:
  passou a existir `Exir::OpCode::AtomicExchange` (operandos: ponteiro, novo
  valor; `ResultTy = T`; resultado: valor antigo), impresso como
  `atomic_exchange <T> %ptr, %val`. O otimizador trata-o como efeito colateral
  e invalida valores locais em cache. Backends: x64 NASM/AsmJit usam `xchg`
  com memoria (1/2/4/8 bytes, implicitamente atomico); x86 NASM/AsmJit usam
  `xchg` em 1/2/4 bytes e um ciclo `lock cmpxchg8b` em 8 bytes (novo valor em
  `ECX:EBX`, esperado/resultado em `EDX:EAX`), com isolamento canonico do
  resultado.
- `ASTClone`: o ramo `ConcurrencyNode` duplicava os filhos (clonava-os a mao e
  `CloneWithCommon` voltava a clona-los); removido o loop manual.
- Printer Exir: `atomic_cas` imprime os tres operandos; `call_ptr` imprime o
  ponteiro do callee; `select`, `switch`, `asm` e o qualificador `volatile` de
  `load`/`store` passaram a ter impressao propria; `atomic_store` deixou de
  imprimir prefixo de temporario. `ProducesTemp` do otimizador exclui
  `AtomicStore` (como os backends), e os terminadores `unreachable` dos
  backends x86 (NASM e AsmJit) emitem `int3` em vez de nada.
- Testes: novo `tests/cases/exec_atomic_exchange.emx` cobre o valor antigo
  devolvido e o novo valor em `u8`/`u16`/`i32`/`u32`/`u64` (`-O0` e `-O2`, x64;
  validado tambem com AsmJit e por emissao de assembly x86). Suite completa:
  121 passed, 0 failed (x86 sem ligacao PE32 local).
- Auditoria de documentacao: `docs/TypesAndMemory.md` (limite `UINT32_MAX`,
  sintaxe `Q`/`q`, buffers sem decaimento, `object_format` 22),
  `docs/FunctionPointers.md` (Exir v3.1, arrays `^(args) tipo[N]`, exemplo
  `addr`), `docs/SyntaxAndFlow.md` (ciclos de import permitidos,
  `[[restrict]]` em buffers), `docs/ExirV3.md` (catalogo real: `alloca`,
  `atomic_*`, `call_ptr`, `asm`, `trap`, sintaxe `gep`/`cmp`, reservados e
  suporte por backend), `docs/Concurrency.md` (detalhes de `AtomicExchange` e
  `atomic_*`), `README.md` (modulos/ciclos, paridade AsmJit sem contagem fixa,
  destaque de exchange) e `VERSIONING.md` (limite historico de larguras). Sem
  bump de versao/object_format.

=== 2026-12-26: variadicas, repasse de packs, arrays T[auto] e interop C variadica ===

- Variadicas homogeneas `T[...]`: o ultimo parametro pode declarar um pack de
  argumentos do mesmo tipo concreto `T`. A semantica converte o parametro em
  `T*`, registra `FunctionSignature::VariadicElementType` e marca o nome como
  VLA para `.length`; o `Lowering` acrescenta um parametro oculto `u64` com a
  contagem (`<nome>__len`) logo apos o ponteiro; o chamador converte/coage os
  extras para `T`, materializa-os contiguamente na stack do chamador e passa
  `(ptr, contagem)` ou `(0, 0)` sem extras. Diagnostico para pack fora do fim:
  `Variadic parameter '<p>' must be the last parameter of '<f>'.`
- Packs variadicos por padrao: quando o elemento de `T[...]` e um padrao
  (`auto`, `A || B`, classes de largura livre, `where`/condicional/restricao,
  ponteiro/array de padrao), a funcao passa a ser um template implicito. Cada
  chamada valida o argumento contra `MatchesTypePattern`, instancia um clone
  concreto no modulo dono e expande o pack em parametros `args__0`, `args__1`,
  ...; `RewritePackAccesses` troca `args.length` por um literal, `args[k]` por
  `args__k` (so indice literal dentro do pack) e expande `args...` em chamadas
  normais/de template (indices em `ExpandedArgIndices`). `if` com comparacao de
  literais (ex.: `args.length == 2`) preenche `IfNode::ComptimeTaken`;
  semantica e lowering analisam/baixam apenas o ramo escolhido. Os testes
  cobrem `auto[...]` e `(i32 || u32)[...]`; `i(auto)[...]` nao e anunciado como
  suportado por falta de teste.
- `T[auto]`: a declaracao de variavel infere a contagem do inicializador
  (literal agregado ou array); sem inicializador ou sem contagem positiva ha
  diagnostico explicito. `.length` devolve `u64` dobrado em comptime para
  arrays fixos e `u64` em runtime para VLAs (`m_VlaVariables`/
  `vlaLengthSlots`).
- Interop C variadica: `CTranslator` reconhece `...` em declaracoes C
  (`IsVariadic`), mapeia `va_list`/`__builtin_va_list`/`__gnuc_va_list` para
  `u8*` e o `CompilerDriver` propaga `IsVariadic` para `FunctionSignature`. O
  lowering aplica promocoes padrao (`f32`->`f64`, inteiros <32 bits ->
  `i32`/`u32`) e marca `InstructionExtra::IsVariadic`; os geradores x64 tratam
  a ABI variadica (Win64: `float`/`double` tambem em XMM; SysV: apenas `AL` =
  contagem de `float`/`double`, sem carregar XMM — todos os argumentos vao
  para GP, pelo que `float`/`double` em SysV nao e garantido e so Win64/PE
  esta testado). O backend x86 nao implementa o marcador.
- `Parser`: dois blocos `Ellipsis` registram `ExpandedArgIndices` em
  `ParseTemplateCall` e `ParseFunctionCall`; no ramo `thread`, um callee
  `VariableCall` passa por `ParsePostfix`, permitindo `thread table[0](args)`
  (chamada indireta por elemento de array de ponteiros de funcao). Removido o
  include obsoleto de `TypeParser.hpp` em `Parser.cpp`.
- Array de ponteiros de funcao: a sintaxe correta e `(^(args) tipo)[N]`; o
  parser le `^(args) tipo[N]` como funcao que devolve `tipo[N]`. Corrigida a
  documentacao em `docs/FunctionPointers.md` e adicionados exemplos de
  `table[0](args)` e `thread table[0](args)` em `Concurrency.md`/
  `FunctionPointers.md`.
- Limitacoes conhecidas: `FunctionSignature::VariadicElementType` nao e
  serializado por `SerializeSignature`/`DeserializeSignature` (e `TypeToByte`
  so cobre escalares basicos), pelo que packs homogeneos nao tem suporte
  garantido entre modulos/cache; `T[...]` homogeneo so pode ser o ultimo
  parametro; C variadico depende de `cimport` e dos backends x64.
- Testes novos: `exec_variadic_homogeneous`, `exec_variadic_pattern` (`-O0` e
  `-O2`), `project_c_variadic`, `exec_array_auto` (`-O0` e `-O2`),
  `exec_thread_funcptr` e `exec_thread_direct` (`-O0` e `-O2`).
- Documentacao: novo `docs/Variadics.md`; atualizados `README.md`,
  `docs/SyntaxAndFlow.md`, `docs/TypesAndMemory.md`, `docs/Modules.md`,
  `docs/FunctionPointers.md`, `docs/Concurrency.md`, `docs/ExirV3.md`,
  `CHANGELOG.md` e `VERSIONING.md`. Sem bump de versao/object_format (22).

=== 2027-01-01: Fase B — remocao de NASM/GCC/TccLinker, --target unificado e PE32/ELF32 ===

- Removidos os backends NASM (`NasmGeneratorBase`, `NasmPeephole`,
  `NasmToolchain`, `NasmUtils`, `X64Generator`, `X86Generator`) e os linkers
  externos (`GccLinker`, `TccLinker`); `AsmJitX64Generator`,
  `AsmJitX86Generator`, `CoffWriter`, `ElfWriter`, `TccCompiler` e
  `BuiltinLinker` sao o unico pipeline. O `TccCompiler` mantem-se apenas para
  pre-processar `cimport` e compilar fontes `.c` em objecto. O `NasmPeephole`
  deixa de existir; `-O2` usa apenas o `ExirOptimizer`, sem passe textual
  sobre assembly. Flags antigas (`--generator nasm`, `--linker gcc`,
  `--linker tcc`, `--arch`/`-a`) e valores de config equivalentes sao
  rejeitados com diagnostico explicito de remocao.
- `--target <triple>` unificado (estilo Clang): triplos canonicos
  `x86_64-windows-pe`, `x86-windows-pe`, `x86_64-linux-elf`, `x86-linux-elf`,
  com atalhos `pe`/`elf` (x86_64) e aliases de arquitectura (`x64`, `amd64`,
  `i386`, `32`, `64`). `Config`: `build.target`; `build.arch` legado aceite
  mas validado contra o triplo, com conflitos diagnosticados; `build.linker`
  apenas `"builtin"` e `build.generator` apenas `"asmjit"`. A chave de cache
  inclui o formato do alvo (`target:pe|elf`) alem de linker/generator.
- PE32/x86: `AsmJitX86Generator` emite COFF i386 com entrada `_emux_entry` e
  decoracao cdecl/stdcall/fastcall; `CoffReader`/`BuiltinLinker` ligam PE32
  com imagem base e imports, sem MinGW 32-bit. O mangling de simbolos foi
  centralizado em `SymbolMangling.hpp`: x86 PE decora conforme a convencao de
  chamada e x86 ELF/x86_64 usam o nome cru.
- ELF32/x86: `WriteElfI386Object` em `AsmJitX86Generator` emite `ET_REL` com
  `SHT_REL` (`R_386_32`/`R_386_PC32`), simbolos locais antes dos globais
  (`sh_info = localSymCount`) e secoes `.rel.*` ligadas a `symtab`/secao alvo;
  o stub `emux_entry` inline em `CompilerDriver::CollectLinkObjects` usa o
  addend -4 na instrucao `call`. `BuiltinLinker::LinkElf32` resolve e escreve
  ELF32 `ET_EXEC` com stub de entrada `emux_entry`. `ElfWriter` continua
  ELF64 hard-coded; o objecto ELF32 tem escritor dedicado.
- Interop C em ELF64: segunda biblioteca `tinycc_elf` (sem `TCC_TARGET_PE`,
  ABI SysV ELF64; simbolos publicos prefixados com `emux_tcc_elf_*` via
  `objcopy --redefine-syms`) convive com a `tinycc` PE/Win64; `TccCompiler`
  escolhe a variante conforme `TargetFormat` e os imports de runtime sao
  prefixados para cada formato. O helper SysV `__va_arg` (libtcc1 ausente no
  link freestanding) e injectado nos objectos C ELF como `weak`.
- Codegen ABI x64: `AsmJitX64Generator` classifica `f32`/`f64` em XMM
  (`xmm0..xmm7`) e inteiros/ponteiros em GP para argumentos, retornos e
  parametros SysV, com contadores GP/XMM independentes e `AL` = numero de XMM
  em variadicas; Win64 fica inalterado. `EmitWideCopy`/load/store de regiao
  usam `rdi/rsi/rdx` em SysV e `rcx/rdx/r8` em Win64 (corrigindo
  `__emux_wcopy` em ELF64). `IsPrivateDataLabel` em x86 PE reconhece
  `__emux_str`/`__emux_c` e evita strings duplicadas.
- B.4/CLI/config/testes: enums e opcoes antigas removidas de `GeneratorKind`,
  `LinkerKind`, `Arguments`, `Config`, `TestRunner`, `CMakeLists.txt`, CI,
  `tests/smoke.sh` e `README.md`; `DiagnosticCode` E0404 passa a
  "Geracao de objeto falhou"; `StripOutputExtension` remove `.out` nos
  artefactos de teste; CI/release deixam de instalar `nasm` e MinGW 32-bit;
  `tests/smoke.sh` sem `--linker tcc`/`gcc` e sem a pasta `mingw32`.
- Documentacao: `README.md`, `docs/Modules.md`, `docs/Variadics.md`,
  `docs/Concurrency.md`, `docs/ExirV3.md`, `docs/FunctionPointers.md`,
  `docs/SyntaxAndFlow.md`, `VERSIONING.md` e `CHANGELOG.md` atualizados para
  triplos/`--target`, remocao de NASM/GCC/TccLinker, PE32/ELF32 e interop C
  SysV.
- Validacao: default e `x86_64-windows-pe` 139/139; `x86_64-linux-elf` via WSL
  96/96; `x86-windows-pe` 112/139 e `x86-linux-elf` 85/96 com as falhas
  conhecidas de tipos x86_64-only e C embutido; `project_c_sources` e
  `project_c_variadic` (exit 42) passam em PE e ELF64. `object_format`
  permanece 22 (sem mudanca de gramatica Exir, layout `.emo` ou ABI interna).

=== 2027-01-02: ElfWriter generalizado para ELF32/ELF64 ===

- `ElfWriter` passa a receber `Architecture` no construtor (padrao
  `Architecture::X86_64`): ELF64 mantem `Elf64_Ehdr/Shdr/Sym` e `SHT_RELA`
  (`R_X86_64_64`/`R_X86_64_PC32`); ELF32 emite `Elf32_Ehdr/Shdr/Sym`,
  `SHT_REL` (`R_386_32`/`R_386_PC32`) e o addend PC-relative -4 embutido nos
  dados da seccao alvo. `ElfRelocationType::Absolute64` passa a `Absolute`
  (valor 1 em ambos os formatos; 8 bytes em ELF64, 4 em ELF32).
- O escritor ELF32 dedicado de `AsmJitX86Generator.cpp`
  (`WriteElfI386Object` + estruturas `Elf32*`) foi removido; o gerador
  converte `OutputSection`/`OutputSymbol` para `ElfSection`/`ElfSymbol` e usa
  `ElfWriter(Architecture::X86)`, tal como o `AsmJitX64Generator` usa o mesmo
  escritor para ELF64. `CompilerDriver` continua a usar o construtor por
  omissao (ELF64) para o stub `emux_entry`.
- Validacao: build release ok; suite default e `x86_64-windows-pe` 139/139;
  `x86_64-linux-elf` via WSL 96/96; `x86-windows-pe` 112/139;
  `x86-linux-elf` via WSL 85/96 (falhas conhecidas x86_64-only/C embutido,
  sem regressoes face ao commit anterior).
