#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>

#include <core/systems/systems.hpp>

namespace features::misc {

	// Flash warning + flash dodge (world > grenades > flash).
	//
	// Detecao: consome o simulador compartilhado (g_projectile_trajectory.in_flight)
	// so pra LER o ponto de queda; o instante vem do engine (m_flSpawnTime da
	// granada, ou m_flDetonateTime quando o cliente recebe) contra o curtime previsto.
	//
	// Risco 0..1 = visibilidade (trace olho->flash, + 4 pontos a 50u como o
	// PercentageOfFlashForPlayer do servidor) * distancia * fator do angulo entre a
	// mira e a flash (de frente = 1, de costas ~0.15, degraus suavizados do
	// RadiusFlash: dot 0.6 / 0.3 / -0.2).
	//
	// Dodge: virada humana (mesma injecao de mouse do legitbot, quantizada na
	// sensibilidade) por quadro, no process_input_event, pra deixar a flash a mais
	// de N graus do centro. Nunca enquanto atira, nunca brigando com o mouse do
	// jogador (mexeu forte = cancela) e opcionalmente volta pra mira depois.
	class flash_guard
	{
	public:
		struct threat
		{
			std::uintptr_t entity{};
			math::vector3 position{};   // ponto previsto da detonacao
			math::vector3 direction{};  // olho previsto -> flash (normalizado)
			float time_left{};          // s ate estourar, relogio previsto do comando
			float risk{};               // 0..1 com a mira atual
			float exposure{};           // 0..1 se estivesse de frente
			float facing{};             // dot mira x direcao da flash
			bool own{};
		};

		void on_create_move( systems::input::usercmd* cmd );
		// chamado no hook de process_input_event ANTES do legit_input aplicar o delta
		void on_process_input( std::uintptr_t csgo_input, int slot );
		void on_render( xdraw::draw_list& draw_list );
		void reset( );

		// Puras (sem engine) — usadas pelo create_move e faceis de testar.
		[[nodiscard]] static float facing_factor( float dot );
		[[nodiscard]] static float distance_factor( float distance );
		// Menor mudanca de mira (pitch, yaw) que deixa `dir` a >= away_deg do centro.
		// side_hint (-1/0/+1) mantem o lado escolhido no inicio da virada.
		[[nodiscard]] static bool away_angles( const math::vector3& view, const math::vector3& dir, float away_deg, int side_hint, math::vector3& out, int& out_side );

	private:
		enum class phase : std::uint8_t { idle, turning, holding, waiting_return, returning };

		[[nodiscard]] bool dodge_allowed( ) const;
		void set_phase( phase p );

		mutable std::mutex m_mtx{};

		// publicado pro render
		std::vector<threat> m_threats{};
		std::chrono::steady_clock::time_point m_stamp{};
		std::array<std::uintptr_t, 8> m_sounded{};

		// dodge
		phase m_phase{ phase::idle };
		std::uintptr_t m_dodge_entity{};
		std::uintptr_t m_blocked_entity{};  // jogador assumiu o mouse nessa flash: nao insiste
		math::vector3 m_origin_view{};    // mira antes da virada (return to aim)
		math::vector3 m_target{};         // pitch/yaw alvo
		float m_total{};                  // distancia angular no inicio do trecho
		int m_side{};
		float m_curve_side{ 1.0f };
		float m_angle_jitter{};
		float m_start_jitter{};
		std::chrono::steady_clock::time_point m_return_at{};
		bool m_attacking{};
		float m_deg_per_count{};          // sensibilidade * m_yaw * fov adjust

		// leitura do mouse do jogador (process_input)
		bool m_have_prev{};
		float m_prev_pitch{}, m_prev_yaw{};
		float m_prev_inject_pitch{}, m_prev_inject_yaw{};
		float m_user_speed{};             // graus/s suavizado
		float m_speed_jitter{ 1.0f };
		float m_remainder_pitch{}, m_remainder_yaw{};
		std::chrono::steady_clock::time_point m_last_input{};
		std::chrono::steady_clock::time_point m_jitter_at{};

		// render
		float m_alpha{};
		threat m_shown{};
		bool m_shown_dodging{};
	};

	inline flash_guard g_flash_guard{};

} // namespace features::misc
