#pragma once

// LED do teclado da C4 na cor da bomb light (world > bomb & other > bomb light).
// O ponto aceso e self-illum do weapon_c4.vmat com a cor vinda do albedo
// (bomb_led_texture.hpp): gera uma copia da textura de cor com o LED recolorido e
// troca o data do binding stock pelo da copia (mesma tecnica do bomb code). Vale
// pra C4 na mao, nas costas, no chao e plantada.
namespace features::world::bomb_led {

	// thread do jogo (FSN): le settings, dispara o worker, precache e troca
	void on_game_frame( );
	// level shutdown: devolve a textura stock antes do mapa descarregar
	void release( );
	// unload da DLL
	void shutdown( );

} // namespace features::world::bomb_led
