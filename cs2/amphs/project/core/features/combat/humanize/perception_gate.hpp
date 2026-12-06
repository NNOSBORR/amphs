#pragma once

// Fila de percepcao: todo estimulo que o cheat "sabe" antes do humano agora
// passa por um atraso log-normal, calibrado pelo session_state. O trigger e o
// legit aim consomem *estimulos ja percebidos*, nao o estado atual do jogo.
//
// Submit vem do pass de visibilidade/eventos; drain_ready vem da feature na
// pipeline de create_move. is_perceived e consulta nao-destrutiva (p/ o
// trigger decidir "esse alvo ja esta percebido?").

namespace features::combat::humanize::perception {

	enum class stimulus_kind : uint8_t
	{
		enemy_visible = 0,     // inimigo entrou em LOS
		enemy_fired,            // tiro inimigo audivel
		damage_taken,
		flash_recovery,
		peek_commit,            // nos comecamos a peek
		player_death,
		kind_count,
	};

	struct event
	{
		stimulus_kind kind;
		int           entity_index;   // -1 = global/sem alvo
		int           source_tick;    // tick em que o cheat soube
		int           release_tick;   // tick em que vira "percebido"
		float         fov_angle_deg;  // 0 = centro, 90 = periferia
	};

	// Submete um estimulo. Calcula o release_tick (fov + flash + context +
	// session RT). Se ja existe o mesmo (entity, kind) na fila, NAO re-enfileira
	// (nao resetar o "esquecer" humano). Chamado pelo pass de visibilidade.
	void submit( stimulus_kind kind, int entity_index, int current_tick, float fov_angle_deg,
	             float flash_amount_0_1 = 0.0f, bool holding_angle = false );

	// Chamado 1x no begin_cmd: expira estimulos velhos (>2s de latencia) e
	// move estimulos release_tick <= current_tick pra zona "percebida".
	void expire_and_promote( int current_tick );

	// A feature consome a lista de estimulos recem-percebidos neste tick
	// (clear-on-read). Chamar 1x por create_move.
	[[nodiscard]] std::span< const event > drain_ready( int current_tick );

	// Consulta nao-destrutiva. true = ja foi percebido (saiu da fila).
	// Chamado pelo trigger pra decidir se ja "viu" o alvo o suficiente.
	[[nodiscard]] bool is_perceived( stimulus_kind kind, int entity_index );

	// Flush total (nova rodada, map change, settings toggle). Sem flush o
	// estimulo velho vazaria pra feature como se fosse novo.
	void flush( );

	// Capacidade total do pool interno (usada pelo config limiter)
	constexpr int k_queue_capacity = 128;

} // namespace features::combat::humanize::perception
