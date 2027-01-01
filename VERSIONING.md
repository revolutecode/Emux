# Política de versionamento da Emux

Este documento é normativo. Ele define o que cada número de versão significa,
quando ele muda, como as tags são criadas e como as versões são propagadas entre
o repositório, o CMake, o código C++ e o GitHub.

## 1. Princípio: uma única fonte de verdade

- [`version.json`](version.json) é a **única** fonte de verdade.
- O CMake lê esse ficheiro em [`cmake/Version.cmake`](cmake/Version.cmake) e gera
  [`Version.hpp`](cmake/Version.hpp.in) no diretório de build. O cabeçalho
  `include/Emux/Core/Version.hpp` **não é versionado** e não deve ser recriado à mão.
- A tag git `vX.Y.Z` tem de coincidir exatamente com o campo `compiler` de
  `version.json`. A verificação é feita por `tools/version.py` e pela CI.
- Nenhum número de versão deve ser duplicado em `CMakeLists.txt`, no README ou
  em código. Todos derivam de `version.json`.

## 2. Os números e os contratos que eles protegem

| Número | Campo | Onde aparece | Contrato |
| --- | --- | --- | --- |
| Versão do compilador | `compiler` | `version.json`, tag `vX.Y.Z`, `project(VERSION)`, `kEmuxVersion`, `emux --version` | SemVer do compilador |
| Formato de objeto | `object_format` | `version.json`, `kObjectFormatVersion`, chave de cache | Exir + `.emo` + ABI gerada |
| Versão da linguagem | derivada | documentação | enquanto 0.x, é `major.minor` do compilador |

Enquanto a Emux estiver em `0.y`, a linguagem acompanha a versão do compilador:
a Emux 0.2 implementa a linguagem Emux 0.2. A partir de 1.0, uma mudança
incompatível na linguagem exige `major` (ou uma edição, se um dia existir
convivência entre versões da linguagem).

## 3. Versão do compilador (SemVer)

### 3.1 Antes de 1.0 (estado atual)

Não há promessa de compatibilidade. Ainda assim, o número tem significado:

- **`patch` (`0.y.Z`)**: correções que não alteram sintaxe, semântica, CLI,
  `project.json`, formato Exir, layout do `.emo` nem ABI gerada. Inclui
  diagnósticos, mensagens e correções internas sem mudança de contrato.
- **`minor` (`0.Y.0`)**: qualquer mudança incompatível ou que possa quebrar
  código, scripts ou cache existentes. Exemplos: nova palavra reservada,
  sintaxe ou atributo, mudança de semântica, mudança de IR/ABI, remoção ou
  alteração de flags da CLI, mudança em campos de `project.json`.
- **`major` (`1.0.0`)**: primeira versão estável.

`0.0.z` não é usado para releases; o primeiro número minor planeado é `0.2`.

### 3.2 A partir de 1.0

Passa a valer SemVer clássico:

- **major**: quebra de compatibilidade de código-fonte, CLI, `project.json` ou
  contrato de linking.
- **minor**: funcionalidade nova compatível com código existente. Uma palavra
  reservada nova que invalide identificadores existentes conta como major.
- **patch**: correções compatíveis.

### 3.3 O que conta como API pública

1. Sintaxe, semântica e atributos da linguagem.
2. Flags, variáveis de ambiente e códigos de saída da CLI.
3. Esquema de `project.json`.
4. ABI e símbolos gerados (`[[export]]`, `[[import]]`, convenções de chamada).
5. Formatos `.exir` e `.emo`.
6. O SDK em `.sdk`.

O texto exato de um diagnóstico não é API estável; pode mudar num `patch`.

### 3.4 Pré-releases

- Tags de candidato: `vX.Y.Z-rc.N` (ex.: `v0.3.0-rc.1`).
- Pré-releases servem para estabilizar; não introduzem funcionalidades novas.
- Um `-rc.N` pode ser sucedido por `-rc.N+1`; um número de `rc` nunca é
  reutilizado.
- A versão estável é tagada depois de o candidato ser validado.
- Metadados de build (`+alguma-coisa`) não entram em tags. O CMake usa apenas
  a parte numérica `X.Y.Z` em `project(VERSION)`.

## 4. `object_format`

`kObjectFormatVersion` identifica o contrato dos artefactos em cache. Ele muda
**+1** sempre que qualquer um destes contratos mudar:

- gramática, tokens, diretivas ou semântica das instruções Exir;
- layout do `.emo`: magic, cabeçalho, campos JSON, algoritmo de hash do código;
- ABI gerada: convenções de chamada, decoração de símbolos, layout de frames
  assumido pelos objetos em cache;
- composição da chave de cache (o que entra nela);
- mudança no passe de otimização (`ExirOptimizer`) que altere a IR emitida.

Regras:

- O bump acontece **no mesmo commit/PR** que introduz a mudança de contrato.
- Não se faz bump por refactor interno com o mesmo formato e a mesma ABI, por
  mudanças de mensagens, documentação ou performance.
- O número nunca desce nem é reutilizado.
- Consumidores devem rejeitar versões desconhecidas. O `.emo` já faz isso em
  [`src/Core/ObjectFile.cpp`](src/Core/ObjectFile.cpp).
- Como a chave de cache inclui a versão do compilador, o `object_format`, a
  arquitetura, os caminhos de include e o timestamp do próprio executável, um
  bump invalida os módulos em cache de forma conservadora.

Histórico:

| Versão | Significado |
| --- | --- |
| 1 | IR antiga, próxima de instruções de máquina |
| 2 | Exir v2 tipada e independente da arquitetura (2026-10-30) |
| 3 | Exir com a instrução `copy` para blocos `b` (2026-10-31) |
| 4 | Globais `[[const]]` com bytes iniciais em `.rdata` (2026-10-31) |
| 5 | Inteiros multi-limb acima de 64 bits na Exir e na ABI gerada (2026-11-01) |
| 6 | Instrução Exir `trunc`, tipo `q<bits>.<scale>` e larguras inteiras arbitrárias (limite inicial 1..65536; actual UINT32_MAX) (2026-11-01) |
| 7 | Instrução Exir `bitcast` e codegen de float/ponto fixo sobre o runtime C (2026-11-01) |
| 8 | Nivel de otimizacao (`-O`/`--opt` e `build.optimize`) na composicao da chave de cache; `Exir::Optimize` roda DCE/peephole antes da geracao (2026-11-03) |
| 9 | Comparacoes (`eq/ne/lt/gt/le/ge`) e instrucoes de salto (`label`/`jump`/`branch`/`branchnot`) na gramatica da Exir; base do `if`/`else`/`while`/`for` (2026-11-04) |
| 10 | Blocos `b` como memoria crua, com views/slices e indice por byte (2026-11-05) |
| 11 | Diretiva `local` que declara os slots do corpo na frame (2026-11-07) |
| 12 | Instrucao `zero` e blocos locais dentro da frame; views de bloco verificadas (2026-11-08) |
| 13 | Instrucao `cmpmem` (comparacao byte a byte de dois blocos) na gramatica da Exir (2026-11-09) |
| 14 | Mig para a Exir v3 em memoria (IR tipada como objetos, nao texto) e expansao da STL (2026-11-09) |
| 15 | Constantes float/fixed codificadas no builder, instrucao `conv` e `Function::Convention` propagada; muda a ABI gerada (`ret N`, decoracao fastcall) (2026-11-13) |
| 16 | Structs por valor em parametros/retornos: carrier inteiro na ABI gerada, em vez de ponteiro (2026-11-16) |
| 17 | Instrucao `gep`, diretiva `extern` e globais `@external_N` na gramatica e texto da Exir (2026-11-21) |
| 18 | Mudanca no otimizador: `AstOptimizer` substitui o `IROptimizer` e altera a IR emitida em `-O1+` (2026-11-22) |
| 19 | Mudanca no otimizador: `ExirOptimizer` substitui o `AstOptimizer` e altera a IR emitida em `-O1+` (2026-11-29) |
| 20 | Composicao da chave de cache: `linker:` e `generator:` passam a entrar na chave (2026-12-02) |
| 21 | Agregados por valor de qualquer tamanho: structs acima da palavra nativa e arrays tipados usam ponteiro oculto byval/sret na ABI gerada (2026-12-08) |
| 22 | Escalares largos (>64 bits) em parâmetros/retornos de funções internas usam ponteiro oculto byval/sret; comparação larga com sinal respeita o bit de sinal na ABI gerada (2026-12-11) |

O bump de `1` para `2` foi feito precisamente porque a Exir v2 mudou a
gramática e a semântica da IR guardada nos `.emo`; sem o bump, a cache poderia
reutilizar IR antiga com o backend novo. O bump de `2` para `3` acompanha a
nova instrução Exir `copy <dest>, <origem>, <bytes>`, sem a qual objetos em
cache não conseguem exprimir a cópia de strings para blocos `b`. O bump de `3`
para `4` acompanha a forma `global <nome> : <tipo> const <bytes>`, que marca um
global imutável e o coloca em `.rdata`. O bump de `4` para `5` acompanha a nova
semântica de tipos com mais de 64 bits: `const`, `load`, `store`, `cast` e as
operações binárias passaram a operar sobre `n` bytes contíguos (`n = bits/8`),
com slots de frame dimensionados pelo tipo e helpers multi-limb na ABI gerada;
IR antiga guardada em cache assumia um único slot de 8 bytes para qualquer
inteiro e não pode ser reaproveitada. O bump de `5` para `6` acompanha duas
mudanças de gramática: a instrução `trunc <tipo> <valor>`, que normaliza um
inteiro à sua largura (máscara dos bits acima de `Bits` e extensão de sinal no
slot), e o token de tipo `q<bits>.<scale>` do ponto fixo. A partir do formato 6,
qualquer largura inteira é válida (o limite inicial era 65536; actualmente é
`UINT32_MAX`); larguras que não coincidem
com a do slot (`u3`, `i7`, `u24`, `u40`, `u65`, `i100`, `i129`) dependem de
`trunc` para que a semântica de largura fixa se mantenha, por isso a IR antiga
não é equivalente. O bump de `6` para `7` acompanha a instrução
`bitcast <tipo> <valor>`, usada pelo `reinterpret_cast` entre tipos do mesmo
tamanho, e o codegen de float/ponto fixo: a IR passou a conter chamadas ao
runtime C (`__emux_f_*`, `__emux_q_*`, `__emux_wsrem`) com codificações
empacotadas de largura/escala e a ABI gerada passou a passar valores float e de
ponto fixo de até 64 bits em registos inteiros nas funções Emux. IR antiga não
tem essas instruções nem essa convenção, por isso não pode ser reutilizada. O
bump de `7` para `8` acompanha a mudança da composição da chave de cache: o nível
de otimização (`-O`/`--opt` e `build.optimize`) passou a entrar nela, porque
`Exir::Optimize` (dead code elimination em `-O1`, mais o peephole de casts
identidade em `-O2`) altera o IR e o código gerado para a mesma fonte. A gramática
Exir e o layout do `.emo` mantêm-se; um objeto em cache do formato 7 não pode ser
reaproveitado por uma build `-O1`/`-O2`, e vice-versa, por isso a invalidação é
conservadora.

O bump de `8` para `9` acompanha uma mudança real da gramática da Exir: os
opcodes de comparação `eq/ne/lt/gt/le/ge` e os kinds de instrução
`label <nome>`, `jump <nome>` e `branch`/`branchnot <tipo> <c>, <alvo>`, que
sustentam o `if`/`else`/`while`/`for`. Em `-O0`, e para todos os programas sem
controlo de fluxo, o código gerado continua byte a byte idêntico; mas um `.emo`
ou `.exir` gravado por esta build e que contenha comparações ou saltos não é
interpretável por um parser anterior. Como o compilador se mantém em `0.5.0`
(sem bump de versão, porque não foi pedido corte de release), o `object_format`
é o único mecanismo que invalida a cache antiga.

O bump de `14` para `15` acompanha duas mudanças de semântica da Exir v3 que
alteram o código gerado para a mesma fonte. Primeiro, os literais `float`/
`fixed` passam a chegar ao IR já codificados no padrão de bits do destino
(`store f32 1092616192` é `10.0f`, não o inteiro `10`), e as mudanças de classe
numérica ou de escala passam a ser uma instrução `conv` explícita em vez de uma
reatribuição de tipo. Segundo, `Exir::Function::Convention` é agora preenchida
pelo builder a partir de `[[stdcall]]`/`[[fastcall]]`, pelo que o gerador emite
`ret N` e decora os símbolos (`@nome@N`) em conformidade. Um `.emo` gravado
pelo formato 14 contém IR que o backend de hoje interpreta com os valores
errados, por isso a cache tem de ser invalidada.

O bump de `19` para `20` não altera a gramática da Exir, o layout do `.emo`
nem a ABI gerada: acompanha a composição da chave de cache, que passou a
incluir o linker (fase 1 da ideia 9) e o generator (fase 2). Como o NASM emite
`elf64` no caminho `tcc` e `win64` no caminho `gcc`, e o AsmJit emite COFF
próprio, um objeto do formato 19 não pode ser reaproveitado entre
configurações. O bump devia ter entrado nos commits das fases; foi corrigido
num commit posterior.

O bump de `20` para `21` acompanha uma mudança da ABI gerada, não da gramática
da Exir nem do layout do `.emo`: structs com mais bytes que a palavra nativa e
arrays tipados `T[N]` deixam de ser rejeitados/decair para ponteiro e passam a
viajar por um ponteiro oculto. Nos parâmetros o chamador passa uma cópia própria
(*byval*); no retorno o chamador fornece a região de destino (*sret*) e a
assinatura IR do callee devolve `void`. Um objeto em cache do formato 20 contém
código gerado para a convenção antiga (carrier ou ponteiro decaído) e não pode
ser ligado a chamadores do formato 21, por isso a cache é invalidada.

O bump de `21` para `22` acompanha outra mudança da ABI gerada: escalares com
mais bytes que a palavra nativa (inteiros, float e ponto fixo) deixam de ser
recusados em parâmetros e retornos de funções internas e passam a usar o mesmo
ponteiro oculto dos agregados grandes (*byval* nos parâmetros, *sret* no
retorno). O chamador materializa o argumento na largura declarada antes de
tirar o endereço e, no retorno, converte o valor para o tipo declarado antes do
`memcpy`. Além disso, o helper de comparação larga passa a respeitar o bit de
sinal, o que muda o código gerado para `iN < 0` e afins. Funções com parâmetros
ou retorno largos têm agora assinatura IR diferente (parâmetro `u8*` e retorno
`void`), pelo que um objeto do formato 21 não pode ser ligado a chamadores do
formato 22.

## 5. Tags e releases

### 5.1 Formato

- `vX.Y.Z` para estáveis e `vX.Y.Z-rc.N` para candidatos.
- Tag **anotada**, com mensagem `Emux X.Y.Z`.
- A tag aponta para o commit de release já presente em `main`.

### 5.2 Regras

- Só se cria tag a partir de `main` (com exceção explícita para um ramo de
  release, usando `--allow-branch`).
- A árvore de trabalho tem de estar limpa.
- `version.json` tem de coincidir com a tag.
- A CI de versões tem de estar verde e os testes locais (`tests/smoke.sh`) têm
  de passar.
- Tags são imutáveis: nunca se move, apaga, reescreve ou reutiliza. Se uma
  release saiu errada, publica-se a release seguinte (`patch` ou `rc`).
- O push é um passo manual e explícito; `tools/version.py tag` cria a tag
  apenas localmente e mostra o comando de push.

### 5.3 Fluxo de release

1. Se o PR alterou o contrato Exir/`.emo`/ABI, corre
   `python tools/version.py bump object` nesse mesmo PR.
2. No corte da release, com `main` limpa, corre
   `python tools/version.py bump minor` (ou `patch`/`major`).
3. Atualiza a documentação visível ao utilizador (README, Ideias.txt, SDK).
4. Corre os testes e `python tools/version.py check`.
5. Faz commit de release (ex.: `chore: release 0.3.0`).
6. Cria a tag com `python tools/version.py tag`.
7. Publica primeiro os commits e depois a tag:
   `git push origin main` e `git push origin v0.3.0`.
8. O push da tag dispara a release: a CI compila, testa e publica os
   binários pré-compilados (ver 5.4).

Não se faz bump de `compiler` em cada mudança: o número é decidido no corte da
release. A exceção é `object_format`, que é um invariante do formato e sobe no
PR que o altera.

Não há cadência fixa: uma release é cortada quando existe um conjunto coerente
de mudanças e a CI está verde. Mudanças apenas de documentação, CI ou
formatação não justificam uma release.

**Marco `0.8.0` (decisão de 2026-11-29):** o `0.8.0` fecha o marco das structs
(ideia 3, incluindo replacement, literais agregados, visibilidade, passagem por
valor e `[[restrict]]`) e as ideias que lhe estavam associadas (conversão
struct→buffer, propriedades de secção). As restantes ideias de `Ideias.txt`
(diagnósticos configuráveis/`[[control]]`, indexação por bit, lacunas de
linguagem e backend ELF) transitam para versões seguintes em vez de bloquear o
`0.8.0`; a decisão anterior (2026-11-15), que reservava o `0.8.0` para todas as
ideias pendentes, fica substituída. Este gate é apenas sobre o `compiler`: o
`object_format` continua a subir `+1` no PR que altera o contrato
Exir/`.emo`/ABI, independentemente do corte de release.

### 5.4 Artefactos de release

A release é produzida por [`.github/workflows/release.yml`](.github/workflows/release.yml),
disparada por um push de tag `v*`:

1. valida a tag contra `version.json`;
2. configura e compila com `CMAKE_BUILD_TYPE=Release`;
3. corre `tests/smoke.sh` contra o binário Release;
4. empacota `emux-X.Y.Z-windows-x86_64.zip` com `emux.exe`, as DLLs de runtime
   do MinGW usadas pelo binário (libstdc++, libgcc, libwinpthread), `std/`,
   `libs/tcc/`, `README.md` e `VERSIONING.md`;
5. gera `SHA256SUMS.txt` e anexa ambos à GitHub Release, marcando `-rc.N` como
   pré-release.

O pacote usa o ambiente MSYS2 UCRT64. O compilador pré-compilado gera e liga
objetos COFF/ELF diretamente: não invoca `nasm`, `gcc` nem `ld`, e a produção
de executáveis x86 (PE32/ELF32) não exige o MinGW 32-bit. O `libs/tcc/`
acompanha os headers e as tabelas `.def` usadas pelo `libtcc` para C embutido e
pelo linker próprio nos alvos PE.

O workflow usa os pacotes nativos `mingw-w64-ucrt-x86_64-cmake` e
`mingw-w64-ucrt-x86_64-ninja`, não as variantes MSYS de `cmake`/`ninja`: a
variante MSYS ficou presa no probe de flags do asmjit em runners alojados. Cada
passo tem `timeout-minutes`, para que uma configuração presa falhe em vez de
ficar indefinidamente em execução.

Os binários são artefactos derivados da tag; nunca são o que define a versão.
Uma release malsucedida não se corrige movendo a tag: publica-se a release
seguinte.

## 6. Proibições

- Fazer bump de versão (`compiler` ou `object_format`) com a suite incompleta
  ou vermelha: qualquer bump exige `tests/suite.json` completamente verde.
- Editar ou voltar a versionar `include/Emux/Core/Version.hpp`.
- Escrever a versão à mão em `CMakeLists.txt` ou duplicá-la noutro ficheiro.
- Criar tag com a árvore suja, fora de `main` ou sem CI verde.
- Reutilizar, mover ou apagar tags.
- Fazer bump de `object_format` sem mudança de contrato (invalida cache sem
  motivo) ou mudar o contrato sem bump (cache com código antigo).
- Fazer `git push --force` de tags ou de `main`.

## 7. Ferramentas

Fonte única: [`version.json`](version.json).

```bash
python tools/version.py show                  # mostra versões e tag esperada
python tools/version.py check                 # valida JSON, CMake e cabeçalho gerado
python tools/version.py check --tag v0.3.0    # valida uma tag de release
python tools/version.py bump patch            # 0.2.0 -> 0.2.1
python tools/version.py bump minor            # 0.2.0 -> 0.3.0
python tools/version.py bump major            # 0.2.0 -> 1.0.0
python tools/version.py bump object           # 3 -> 4 (mudança de contrato)
python tools/version.py set 0.3.0-rc.1        # define a versão (ex.: candidato)
python tools/version.py tag                   # cria a tag anotada vX.Y.Z (sem push)
```

A CI em [`.github/workflows/version.yml`](.github/workflows/version.yml) corre
`check` em pushes e pull requests para `main` e valida a igualdade entre a tag e
`version.json` quando uma tag `v*` é publicada. A CI em
[`.github/workflows/release.yml`](.github/workflows/release.yml) compila, testa
e publica os binários da tag.

## 8. Estado atual

- Compilador: `0.9.0` (corte de 2026-12-03), que fecha as fases 0–5 da ideia
  9 (pipeline de link, TinyCC, AsmJit x64/x86, objetos ELF e linkers próprios
  PE/ELF).
- Formato de objeto: `22` (escalares largos em parâmetros/retornos de funções
  internas usam ponteiro oculto *byval*/*sret* e a comparação larga com sinal
  passou a respeitar o bit de sinal). A gramática da Exir e o layout do `.emo`
  não mudaram.
  O formato `20` tinha introduzido `linker:` e `generator:` na chave de cache.
- Tags publicadas: `v0.2.0` até `v0.9.0`. A `v0.2.1` não tem release: o job de
  CI ficou preso no configure e não publicou artefactos. A `v0.2.2` contém o
  mesmo código e é a primeira release com binários pré-compilados, conforme a
  regra de release falhada em 5.4.
- A migração para a Exir v3 em memória entrou no `object_format` `14`; a
  correção de tipos numéricos no builder e a propagação da convenção de
  chamada entraram no `object_format` `15`.
- Marco `0.9.0`: concluído (fases 0-5 da ideia 9). A ideia 5 (diagnósticos
  configuráveis e `[[control]]`) foi adiada em 2026-12-03 e continua em
  `Ideias.txt`.
- Concorrência (fase 2 da ideia 7): codegen de `atomic<T>` (`.cas()`/`.exchange()`
  em x86_64 e x86; `.exchange()` usa `AtomicExchange`, uma RMW real via
  `xchg`/`cmpxchg8b`, sem `AtomicLoad`+`AtomicStore` separados) e helpers de
  runtime para `thread`/`future<T>`, `lock`/`unlock`
  e `yield`, com propagação de imports `kernel32` por módulo. `future<T>` aceita
  agregados (structs, arrays, buffers) e escalares largos em resultados e
  argumentos via ponteiro oculto byval/sret (structs pequenas mantêm o carrier),
  e `.join()` liberta o estado com `__emux_future_free`/`HeapFree` depois de
  copiar/carregar o resultado. Entrou na árvore de trabalho sobre `0.9.0` sem
  bump de versão nem de `object_format` (22): a gramática da Exir, o layout
  `.emo` e a ABI das funções Emux não mudaram.
- Variádicas e arrays (sobre `0.9.0`, sem bump): packs homogéneos `T[...]`
  (ABI interna `(T*, u64)`), packs por padrão (`auto[...]`,
  `(i32 || u32)[...]`) com repasse `args...`, `T[auto]` com `.length`,
  `.length` em VLAs e interop C variádica via `cimport` em x64. Entrou na
  árvore de trabalho sem bump de versão nem de `object_format` (22): não há
  alteração da gramática Exir, do layout `.emo` nem da ABI das funções Emux
  existentes; `version.json` mantém `compiler: 0.9.0` e `object_format: 22`.
  Limitação conhecida: `FunctionSignature::VariadicElementType` não é
  serializado por `SerializeSignature`/`DeserializeSignature`, pelo que packs
  homogéneos não têm suporte garantido entre módulos/cache.
