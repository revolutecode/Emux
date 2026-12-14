#pragma once

#include <string>
#include <unordered_set>

#include "Emux/Exir/Exir.hpp"

namespace Emux::Exir
{

// Nomes base das rotinas do runtime (ex.: "__emux_wadd"), sem o sufixo privado
// que cada modulo recebe na injecao.
using HelperSet = std::unordered_set<std::string>;

// Reescreve as operacoes cujo tipo nao e nativo no alvo em chamadas as rotinas
// __emux_* do runtime escrito em Emux.
//
// "Nativo" aqui e o que o gerador sabe baixar sem o runtime:
//   - inteiros e ponteiros ate 64 bits (i1..i64, u1..u64);
//   - ponto fixo escalar em add/sub/comparacao;
//   - nada mais: >64 bits, qN.S em mul/div/resto e todos os floats passam a
//     ser chamadas, incluindo f32/f64 (o lowering para SSE/x87 fica para uma
//     fase propria).
//
// O passo corre antes da injecao do runtime: os nomes emitidos sao os nomes
// base do helper e a injecao acrescenta depois a copia privada do modulo
// (__emux_wadd_<Modulo>). 'available' sao as rotinas que o runtime carregado
// oferece (uma operacao so e reescrita se o helper respetivo existir) e 'used'
// recebe os nomes base efetivamente chamados, para a injecao seletiva poder
// levar apenas essas rotinas e as suas dependencias transitivas.
//
// A reescrita corre antes do ExirOptimizer, para que o otimizador veja as
// chamadas e possa inlinar os helpers pequenos.
//
// Cada reescrita usa apenas opcodes que os geradores ja suportam:
//
//   %pd = addr u8* %scratch
//   %pa = addr u8* %scratchA        ; regioes: addr direto do temporario
//   %pc = addr u8* %scratchC        ; escalares: guardados antes num rascunho
//   store u64 %c, %pc
//   call void @__emux_wadd(%pd, %pa, %pb, 16)
//   %dst = load u128, %pd
//
// Nada e enderecado por um temporario escalar: o otimizador substitui esses
// temporarios por constantes (propagacao) ou por valores do corpo ao inlinar
// chamadas, e um 'addr' de uma constante nao tem storage. Constantes e
// escalares passam por um 'local' privado, cujo endereco vai para a chamada
// (o que tambem impede o otimizador de o eliminar ou propagar).
void RewriteNonNativeOps(Ir& ir, const HelperSet& available, HelperSet& used);

} // namespace Emux::Exir
