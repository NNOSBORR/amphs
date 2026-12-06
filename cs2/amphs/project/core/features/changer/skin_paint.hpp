#pragma once

// ─── desenho do usuario por cima da pintura (paint kit) ──────────────────────
// Uma camada RGBA por (arma, paint kit), desenhada no editor do menu
// (rendering/impl/menu/paint_editor.hpp) e guardada em
// %APPDATA%\amphs.club\paints\p<def>_<kit>.apnt.
//
// Como chega na arma: a camada vive no espaco da textura de PATTERN do kit
// (custom paint / gunsmith / patina — a mesma que o custom colors recolore). O
// paintkit_colors, ao montar o composite, ve a revisao da camada, gera o vtex
// do pattern com o desenho misturado (blend_onto, no worker) e injeta como
// loose var g_tPattern — o caminho inteiro do recolor, sem hook novo.
// Vale com ou sem o Colors ligado (sem ele o pattern vai com as cores
// originais) e so existe pra kit que tem pattern proprio.
//
// So a maquina local ve: a camada nao entra no sync.
//
// Sem engine e sem excecao C++: entra tambem no AmphsPreview.

#include <cstdint>

#include <core/features/changer/paintkit_recolor.hpp>

namespace features::changer::skin_paint {

	// lado da camada. RGBA "reto" (cor nao multiplicada), alpha = cobertura.
	constexpr int k_size{ 1024 };

	// 0 = sem desenho. Qualquer thread (o build do composite chama).
	[[nodiscard]] std::uint32_t revision( std::int16_t def, int paint_kit );

	// Camada salva (k_size x k_size). false = sem desenho ou arquivo invalido.
	[[nodiscard]] bool load( std::int16_t def, int paint_kit, recolor::image& out );

	// Grava e publica a revisao nova. Camada toda transparente = remove o arquivo.
	bool save( std::int16_t def, int paint_kit, const recolor::image& layer );

	bool remove( std::int16_t def, int paint_kit );

	// Sobe a cada save/remove de qualquer arma com esse kit: quem montou o material
	// com o kit (guns/knives) compara pra saber se precisa remontar.
	[[nodiscard]] std::uint32_t kit_stamp( int paint_kit );

	// Worker do gerador de textura: mistura a camada (escalada pro tamanho de
	// img) no RGB de img. O alpha de img (mascara do shader do kit) fica intacto.
	bool blend_onto( std::int16_t def, int paint_kit, recolor::image& img );

} // namespace features::changer::skin_paint
