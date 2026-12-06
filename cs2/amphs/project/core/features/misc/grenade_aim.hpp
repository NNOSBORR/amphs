#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>

#include <core/systems/systems.hpp>
#include <core/features/misc/misc.hpp>
#include <core/features/movement/blockbot_prediction.hpp>

namespace features::misc {

	// Grenade aim (misc > grenades > "grenade aim", pedido do Discord: "auto grenade
	// ... 100% chance of hitting the enemy").
	//
	// Segurando uma granada com o recurso ativo (checkbox e/ou tecla), escolhe o
	// inimigo vivo mais perto da mira (fov + distancia maxima), preve onde ele vai
	// estar quando a granada detonar (historico + previsao do blockbot) e procura
	// o pitch/yaw do comando que leva a MESMA simulacao do projectile trajectory
	// (colisao, quique, fuse) a terminar em cima dele. No tick em que o ataque e
	// solto, carimba esse angulo no comando (base + input history) ate a granada
	// sair da mao. Sem solucao boa nao mexe em nada: arremesso normal.
	//
	// Forca: a carga do arremesso (m_flThrowStrength) sobe/desce com o tempo de
	// botao segurado - nao da pra trocar no tick da soltura. O solver usa a carga
	// real do momento (e refina com a carga exata quando m_fThrowTime ja esta
	// armado), entao left/right/os dois funcionam, cada um com sua solucao.
	// RETIRADO 2026-10-07 a pedido do usuario: menu e chamadas desligados,
	// codigo mantido. Pra reativar: false.
	inline constexpr bool k_grenade_aim_retired = true;

	class grenade_aim
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		void on_render( xdraw::draw_list& draw_list );
		void reset( );

		// true quando o recurso vai mandar (ou ja mandou) no angulo do arremesso:
		// o straight throw do projectile trajectory sai da frente.
		[[nodiscard]] bool owns_input( ) const noexcept { return this->m_owns_input.load( std::memory_order_relaxed ); }

	private:
		enum class nade_kind : std::uint8_t { none, he, molotov, flash, smoke, decoy };
		enum class stage : std::uint8_t { idle, aiming, released };

		// tudo que o arremesso precisa alem do angulo (lido uma vez por tick)
		struct throw_input
		{
			math::vector3 eye{};
			math::vector3 player_velocity{};
			std::uintptr_t pawn{};
			std::uintptr_t weapon_hash{};
			float strength{ 1.0f };
			float throw_velocity{};
			float detonate_time{ 1.5f };
			float velocity_threshold{ 0.1f };
			float gravity{ 800.0f };
			float molotov_slope_z{ 0.0f };
			nade_kind kind{ nade_kind::none };
		};

		struct target_info
		{
			std::uintptr_t controller{};
			std::uintptr_t pawn{};
			std::uint32_t handle{};
			math::vector3 origin{};
			math::vector3 velocity{};
			std::uint32_t flags{};
			float simulation_time{};
			int health{};
			int armor{};
			char name[ 64 ]{};
		};

		struct candidate
		{
			float pitch{};
			float yaw{};
			float cost{ 1.0e9f };
			bool good{};
			bool valid{};
			int damage{};
			math::vector3 aim_point{};   // posicao prevista do alvo usada nessa avaliacao
			projectile_trajectory::trajectory traj{};
		};

		// estado publicado pro render (create_move escreve)
		struct view_state
		{
			bool active{};
			bool has_target{};
			bool good{};
			bool locked{};
			int damage{};
			bool lethal{};
			nade_kind kind{ nade_kind::none };
			std::uintptr_t weapon_hash{};
			math::vector3 target_pos{};
			projectile_trajectory::trajectory traj{};
			char name[ 64 ]{};
		};

		[[nodiscard]] bool pick_target( const systems::local::snapshot& local, const math::vector3& eye, float view_pitch, float view_yaw, target_info& out );
		[[nodiscard]] math::vector3 predict_target( float seconds ) const;
		[[nodiscard]] bool simulate( const throw_input& in, float pitch, float yaw, projectile_trajectory::trajectory& out ) const;
		void evaluate( const throw_input& in, candidate& c );
		void solve( const throw_input& in, std::chrono::steady_clock::time_point deadline, int max_sims );
		void seed_search( const throw_input& in );
		void stamp_angles( systems::input::usercmd* cmd, float pitch, float yaw, bool silent ) const;
		void publish( bool active );

		// --- create_move thread ---
		stage m_stage{ stage::idle };
		target_info m_target{};
		bool m_has_target{};
		movement::detail::blockbot_history m_history{};
		float m_time_offset{};          // atraso ate a granada sair (fuse comeca ali) + lead da rede
		std::uintptr_t m_weapon_vdata{};
		std::uintptr_t m_weapon_hash{};
		nade_kind m_kind{ nade_kind::none };
		float m_throw_velocity{};

		// busca: varredura grossa de pitch -> compass search (pitch/yaw) -> rastreio
		enum class search_phase : std::uint8_t { sweep, refine, track };
		search_phase m_phase{ search_phase::sweep };
		std::vector<float> m_sweep{};
		std::size_t m_sweep_index{};
		float m_yaw_seed{};
		float m_step_pitch{};
		float m_step_yaw{};
		int m_track_ticks{};
		float m_seed_strength{ -1.0f };   // carga usada na ultima varredura
		candidate m_best{};
		candidate m_scratch{};

		bool m_prev_attack{};
		bool m_refined_exact{};
		int m_release_ticks{};
		float m_locked_pitch{};
		float m_locked_yaw{};
		std::uintptr_t m_locked_weapon{};

		std::atomic<bool> m_owns_input{};

		// --- render ---
		mutable std::mutex m_view_mutex{};
		view_state m_view{};
	};

} // namespace features::misc
