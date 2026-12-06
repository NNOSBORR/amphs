#pragma once

// Maquina de estados da sessao. Fonte unica de verdade pros outros modulos:
// RT medio, sigma, variancia do aim, agressao, overshoot.
//
// Rotacao de fases ao longo da sessao, com transicoes guiadas por tempo e
// eventos (deaths/kills). Dentro de cada fase, parametros sofrem wobble lento
// (noise 1D) pra nao serem constantes.
//
// Fases:
//   WARMUP  (minuto 0-5)           : lento, variance alta, HS% baixa
//   PEAK    (minuto 5-30)          : normal
//   FATIGUE (minuto 30+)           : variance sobe, HS% cai
//   TILT    (3+ deaths em <90s)   : overcorrection, mais spraying
//   FLOW    (5% chance / round)   : melhor por 2-3 rounds

namespace features::combat::humanize::session {

	enum class phase : uint8_t
	{
		warmup = 0,
		peak,
		fatigue,
		tilt,
		flow,
	};

	struct params
	{
		float rt_mean_ms{ 220.0f };    // base pro perception_gate (log-normal mean)
		float rt_sigma{ 0.30f };       // 0.22..0.55 (desvio log-normal)
		float aim_variance_mul{ 1.0f };// multiplica sigma dos ruidos de aim
		float hs_target{ 0.55f };      // 0.30..0.70 (nao e consumido ainda; log)
		float aggression{ 0.5f };      // 0..1 (nao consumido ainda; log)
		float miss_bias{ 0.0f };       // 0..0.15 (chance de miss humano no legit)
		float overshoot_mul{ 1.0f };   // 1.0..1.5 (aim_physics)
	};

	// Chamado 1x por create_move (via humanize::begin_cmd). Faz transicao de
	// fase se necessario e aplica wobble nos parametros.
	void tick( int current_tick, float current_time_s );

	// Fase e params atuais.
	[[nodiscard]] phase current_phase( );
	[[nodiscard]] const params& current_params( );

	// Eventos que afetam a maquina (chamados pelos consumidores).
	void on_player_death( );   // ← conta p/ tilt
	void on_player_kill( );    // ← sai de tilt mais cedo
	void on_round_end( );      // ← chance de entrar/sair de flow

	// Reset total (map change, reconnect). Volta pra WARMUP com relogio zerado.
	void reset( );

	// Diagnostico (menu/log): nome legivel da fase atual.
	[[nodiscard]] const char* phase_name( );

	// Tempo decorrido na sessao atual, em segundos.
	[[nodiscard]] float session_elapsed_s( );

} // namespace features::combat::humanize::session
