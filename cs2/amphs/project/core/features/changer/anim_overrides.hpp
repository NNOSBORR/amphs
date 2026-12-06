#pragma once

// ─── Anim override (EXPERIMENTAL, 2026-10-11) ────────────────────────────────
// Animacao de primeira pessoa no AG2: o grafo raiz animation/graphs/viewmodel/
// viewmodel.vnmgraph escolhe a variacao da arma (viewmodel_gun.vnmgraph+<x>)
// e cada variacao toca .vnmclip de animation/anims/viewmodel/<cat>/<arma>/.
// Cada clip anima o esqueleto dos bracos (characters/viewmodel.vnmskel) + uma
// trilha secundaria com o esqueleto da arma (weapons/<x>.vnmskel).
//
// Teste: troca o ponteiro de DADO do binding de um recurso stock pelo de outro
// (ex.: reload_ak <- reload_negev). Se o grafo le o dado pelo binding na hora
// de ativar o no do clip, a troca vale no proximo reload sem compilar grafo.
//
// Pares em %APPDATA%\amphs.club\anim_overrides.txt, um por linha:
//   animation/anims/viewmodel/rifle/rifle_ak/reload_ak.vnmclip = animation/anims/viewmodel/rifle/rifle_negev/reload_negev.vnmclip
// '#' comenta. Relido quando o arquivo muda (desfaz tudo e aplica de novo).
// Restaura no level shutdown: o recurso de destino morre com o mapa e o
// binding stock nao pode ficar apontando pro dado dele.
// ─────────────────────────────────────────────────────────────────────────────

namespace features::changer::anim_overrides {

	void on_frame_stage_notify( );
	void on_level_shutdown( );

} // namespace features::changer::anim_overrides
