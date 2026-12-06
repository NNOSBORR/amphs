#pragma once

#include <string>

// Codigo custom na tela da C4 (misc do changer, aba C4 do modal de skins).
// Gera um atlas de digitos novo (bomb_code_atlas.hpp) e troca o data do binding
// da textura stock pelo da copia: vale pra C4 na mao, no viewmodel, no chao e
// plantada, com a animacao de digitacao do proprio jogo.
namespace features::changer::bomb_code {

	// thread do jogo (FSN): le settings, dispara o worker, precache e troca
	void on_game_frame( );
	// level shutdown: devolve a textura stock antes do mapa descarregar
	void release( );
	// unload da DLL
	void shutdown( );
	// texto curto pra UI ("applied", "generating...", erro)
	[[nodiscard]] std::string status( );

} // namespace features::changer::bomb_code
