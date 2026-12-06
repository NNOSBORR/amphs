#pragma once
#include <cstdint>

// World > weather: "snow cover" e "puddles" no MUNDO DE VERDADE (2026-10-06).
//
// Substitui os passes de tela antigos (postfx_ps_snow / postfx_ps_puddles, que
// compunham no Present a partir do depth capturado e por isso pintavam por cima
// de smoke/molotov/particulas, sumiam perto da camera e brigavam com a HUD).
//
// Agora o MATERIAL do chao e trocado no proprio draw do scenesystem (mesmos
// hooks DrawArray do world chams, restaurados pelo primitive_scope logo depois
// do draw): a geometria do mapa e desenhada com um clone do material original,
// no MESMO shader (layout de vertice, lightmap, sombras e combos estaticos
// iguais), so com as texturas/constantes trocadas:
//   - neve: texturas do proprio jogo (materials/ground/snow01*: color/ao,
//     normal+roughness e height), tint = cor escolhida, sparkle = roughness;
//   - molhado: albedo escurecido + roughness baixa (env: constantes de runtime
//     g_fTextureRoughness*; legacy/complex: normal+roughness plana e lisa do
//     jogo), reflexo vem dos cubemaps do mapa. Sem SSR.
// Como e material de verdade, profundidade/ordem com fumaca, fogo e particulas
// sai certa sozinha e nada depende de camera ou HUD.
//
// Por que NAO e por pixel (topo das superficies): os shaders do CS2 tem
// "blend by facing direction" (csgo_environment_blend, F_BLEND_BY_FACING_
// DIRECTION_2/3) e wetness/puddles (F_WETNESS), mas o disassembly do PS mostra
// que os dois MULTIPLICAM a pintura de vertice (TEXCOORD14 = VertexPaintBlend
// Params): facing so reduz a camada 2 onde o artista pintou, e a poca exige
// v0.z > 0. Em superficie nao pintada (quase o mapa todo) nao aparece nada.
// csgo_simple_2way_blend (o caixote com neve da dust) idem, conferido 10-07 nas
// 48 variantes do VS: TEXCOORD14 = TEXCOORD4 (pintura) repassado cru, e o PS
// faz smoothstep(pintura - mascara). A neve do caixote e pintura no modelo.
// "neve so no topo" de prop sem pintura NAO existe nos shaders do jogo.
// Entao a decisao de "chao" e por material (nome + flags + familia do shader),
// com 3 niveis de cobertura, mais um veredito POR SCENE OBJECT (primitiva
// +0x18): ceu aberto (traces pra cima do topo da caixa) e forma (laje
// vertical / plano). Interno nunca recebe neve/molhado; material sem nome de
// piso so entra em objeto plano ao ar livre (ver surface_weather.cpp).
//
// Ponteiros de material morrem com o mapa: tudo e zerado em on_level_shutdown.
namespace features::world::surface_weather {

	// Thread do jogo (frame stage 7, em jogo): precache das texturas do jogo e
	// criacao dos clones pedidos pelo draw, com orcamento por frame.
	void on_frame_stage( );

	// Qualquer thread: so leitura de settings. Liga o primitive_scope dos hooks.
	[[nodiscard]] bool active( );

	// Threads de render: troca material das primitivas de chao. Chamar DENTRO
	// do primitive_scope (que restaura +0x20/+0x28 depois do draw).
	void on_draw( std::uintptr_t batch, int batch_count );

	// Teardown do mapa: esquece vereditos, slots e materiais criados.
	void on_level_shutdown( );

} // namespace features::world::surface_weather
