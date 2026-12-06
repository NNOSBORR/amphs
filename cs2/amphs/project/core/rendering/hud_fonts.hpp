#pragma once

#include <core/rendering/rendering.hpp>

namespace rendering {

	// Inter do HUD (watermark, logs, indicadores, render.text do Lua), nos mesmos
	// 12/15/18 px de sempre. O menu passou pra Plus Jakarta Sans e ficou com os
	// nomes antigos (g_fonts.inter_medium / inter_bold / nav_* / menu_heading),
	// porque sao os que os arquivos do menu ja referenciam; tudo que desenha FORA
	// do menu usa estes dois. Carregados em fonts::initialize( ).
	struct hud_fonts
	{
		fonts::family_t medium{};
		fonts::family_t bold{};
	};

	inline hud_fonts g_hud_fonts{};

} // namespace rendering
