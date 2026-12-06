#pragma once

namespace xdraw { struct draw_list; }

// Indicador do damage override do legit embaixo da mira (sugestao do Discord
// 2026-10-08, "bind min dmg in aimbot and trigger"). So aparece com o override
// ativo (tecla segurada/ligada): retícula + "dmg" + o numero, que rola ate o
// valor quando aparece ou muda. Com aim e trigger ativos em valores diferentes
// vira "aim N  trig N". Estado montado em hud.cpp (e no AmphsPreview); aqui so
// o desenho, sem nada do jogo.
namespace features::misc::damage_indicator {

	struct state
	{
		bool demo{};		// menu aberto sem override ativo: placeholder pra arrastar
		bool aim{};
		bool trig{};
		int aim_value{};
		int trig_value{};
	};

	void draw( xdraw::draw_list& dl, const state& st );

} // namespace features::misc::damage_indicator
