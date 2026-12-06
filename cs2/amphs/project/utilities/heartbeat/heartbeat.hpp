#pragma once

// Sinal de vida pro site (2026-10-14): enquanto o cheat roda, POST
// /api/menu_event {kind:"heartbeat"} a cada 5 min com o Bearer da sessao.
// O servidor usa isso pra fechar a sessao de uso (Admin > Security > Sessions)
// quando o sinal para — e so assim da pra saber quando o user parou de usar.
// Best-effort: thread solta, sem retry agressivo, nunca mexe no jogo.
namespace heartbeat {

	// Idempotente. Espera a session ficar pronta (ate 60 s) e comeca a bater.
	void start( );

}
