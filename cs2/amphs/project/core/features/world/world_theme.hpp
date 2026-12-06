#pragma once
#include <cstdint>
#include "world_theme_table.hpp"

// World > scene: "world theme" (2026-10-14). Retextura o MAPA inteiro (chao,
// paredes e, opcional, props) com um tema da tabela world_theme_table.hpp
// (texturas do proprio pak01, geradas por tools/world_themes/gen_themes.py).
//
// Mesmo pipeline do snow cover (surface_weather.hpp): no DrawArray do
// scenesystem o material da primitiva (+0x20/+0x28) e trocado por um CLONE no
// mesmo shader do original (layout de vertice, lightmap, sombras e combos
// iguais) so com cor + normal/roughness do tema; o primitive_scope do hook
// restaura depois do draw. Chao/parede sai do nome do material (floor_tier do
// material_clone.hpp); props = materiais em models/.
//
// Ordem no hook: DEPOIS do surface_weather — chao que ganhou neve/molhado ja
// chega com o clone dele (materials/amphs_world/...) e fica com a neve.
//
// Ponteiros de material morrem com o mapa: tudo e zerado em on_level_shutdown.
namespace features::world::world_theme {

	// Thread do jogo (frame stage 7, em jogo): precache das texturas do tema,
	// classificacao dos materiais vistos e criacao dos clones, com orcamento.
	void on_frame_stage( );

	// Qualquer thread: so leitura de settings. Liga o primitive_scope dos hooks.
	[[nodiscard]] bool active( );

	// Threads de render: troca o material das primitivas do mapa. Chamar DENTRO
	// do primitive_scope.
	void on_draw( std::uintptr_t batch, int batch_count );

	// Teardown do mapa: esquece vereditos, slots e clones.
	void on_level_shutdown( );

	struct status_info
	{
		std::uint32_t surfaces{};   // materiais do mapa que o tema cobre
		std::uint32_t ready{};      // ja com o clone do tema atual
		bool loading{};             // texturas do tema ainda no precache
	};
	// Pro menu (qualquer thread, valores aproximados).
	[[nodiscard]] status_info status( );

} // namespace features::world::world_theme
