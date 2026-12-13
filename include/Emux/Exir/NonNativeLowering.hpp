#pragma once

#include "Emux/Exir/Exir.hpp"

namespace Emux::Exir
{

// Reescreve as operacoes cujo tipo nao e nativo no alvo em chamadas as rotinas
// __emux_* do runtime escrito em Emux, que ja foi injetado no modulo.
//
// "Nativo" aqui e o que o gerador sabe baixar sem o runtime:
//   - inteiros e ponteiros ate 64 bits (i1..i64, u1..u64);
//   - ponto fixo escalar em add/sub/comparacao;
//   - nada mais: >64 bits, qN.S em mul/div/resto e todos os floats passam a
//     ser chamadas, incluindo f32/f64 (o lowering para SSE/x87 fica para uma
//     fase propria).
//
// O passo corre depois da injecao do runtime e antes do ExirOptimizer, para
// que o otimizador veja as chamadas e possa inlinar os helpers pequenos.
//
// Cada reescrita usa apenas opcodes que os geradores ja suportam:
//
//   %pd = addr u8* %scratch
//   %pa = addr u8* %scratchA        ; regioes: addr direto do temporario
//   %pc = addr u8* %scratchC        ; escalares: guardados antes num rascunho
//   store u64 %c, %pc
//   call void @__emux_wadd_<Modulo>(%pd, %pa, %pb, 16)
//   %dst = load u128, %pd
//
// Nada e enderecado por um temporario escalar: o otimizador substitui esses
// temporarios por constantes (propagacao) ou por valores do corpo ao inlinar
// chamadas, e um 'addr' de uma constante nao tem storage. Constantes e
// escalares passam por um 'local' privado, cujo endereco vai para a chamada
// (o que tambem impede o otimizador de o eliminar ou propagar).
void RewriteNonNativeOps(Ir& ir);

} // namespace Emux::Exir
