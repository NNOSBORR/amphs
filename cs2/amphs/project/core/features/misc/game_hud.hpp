#pragma once

// Custom game HUD (misc > hud > custom game hud): estiliza os paineis REAIS da
// HUD do CS2 via Panorama — cor, rainbow, glow, escala e layout classico
// (vida/colete no canto esquerdo, municao no direito). Paineis:
// jsHudHealthArmorAmmoMore + HudMoney.
namespace features::misc::game_hud {
// Main thread (frame stage 7): aplica/restaura via RunScript no contexto da HUD.
void on_main_thread();
// level_initialization: a HUD Panorama e recriada; segura o RunScript um tempo.
void on_level_change();
}
