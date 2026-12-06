#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include <core/systems/systems.hpp>

namespace features::misc {

	// Grenade helper (misc > grenades).
	//
	// Fontes de lineup, todas no formato KV3 do "map guide" do CS2 (annotations):
	//  - builtin: pacote embutido, gerado do GRENADE_DB do cs2_grenade_helper.lua
	//    (tools/grenade_pack/grenade_db.lua) por gen_pack.py --lua -> impl/grenade_pack.inc
	//  - game:    game/csgo/annotations/** (guias salvos no proprio jogo) e qualquer
	//             .txt solto em %APPDATA%\amphs.club\grenades\ (importar = copiar pra la)
	//  - custom:  os seus (gravados ou baixados da aba public), em
	//             %APPDATA%\amphs.club\grenades\amphs_<mapa>.txt. Mesmo formato do
	//             jogo + chaves Amphs* (forca, agachado, ticks de corrida, queda).
	//
	// Gravacao automatica: com "record my throws" ligado, cada arremesso seu vira um
	// lineup em "recent throws" (posicao, mira, pulo/agachado/forca/corrida e o ponto
	// onde a granada parou). Salvar manda pro custom; a aba public publica/baixa
	// (utilities/grenade_cloud).
	//
	// Auto throw: segurando a tecla perto de um spot, anda ate a posicao, interpola a
	// mira e arremessa com a tecnica do lineup. So puxa o pino depois de posicionado e
	// mirado; dai em diante o arremesso vai ate o fim mesmo soltando a tecla (soltar
	// com o pino puxado jogaria a granada pra qualquer lado).
	class grenade_helper
	{
	public:
		enum class nade : std::uint8_t { smoke, flash, he, molotov, decoy, count };
		enum class source : std::uint8_t { builtin, game, custom };
		// left click = 1.0, middle (os dois botoes) = 0.5, right click = 0.0
		enum class strength : std::uint8_t { left, middle, right };

		struct lineup
		{
			std::string name{};
			std::string desc{};
			std::string id{};
			math::vector3 stand{};
			math::vector3 land{};
			float pitch{};
			float yaw{};
			nade type{};
			source origin{};
			strength power{};        // qual(is) botao(oes) segurar (left/middle/right)
			float power_fraction{ -1.0f };   // carga exata (0..1) a reproduzir; -1 = usa strength (pacotes sem gravacao fina)
			bool jump{};
			int jump_delay_ticks{}; // commands between takeoff and release; 0 = simultaneous
			bool crouch{};
			bool manual{};
			bool has_land{};
			int run_ticks{};
			int strafe{};   // ticks de corrida > 0 apenas: -1 = forward+left, 0 = so forward, 1 = forward+right
		};

		struct summary
		{
			std::string map{};
			int builtin{};
			int game{};
			int custom{};
			std::string status{};
			std::chrono::steady_clock::time_point status_time{};   // o menu so mostra o status por alguns segundos
		};

		static constexpr const char* k_type_names[ ]{ "smoke", "flash", "he grenade", "molotov", "decoy" };

		void on_create_move( systems::input::usercmd* cmd );
		void on_render( xdraw::draw_list& draw_list );
		void on_level_change( );

		// true enquanto o auto throw controla botoes/mira (projectile trajectory sai da frente)
		[[nodiscard]] bool owns_input( ) const noexcept { return this->m_owns_input.load( std::memory_order_relaxed ); }

		// --- menu (thread do render). Pedidos sao processados no create_move. ---
		[[nodiscard]] summary info( ) const
		{
			std::scoped_lock lock( this->m_ui_mutex );
			return this->m_summary;
		}

		[[nodiscard]] std::vector<lineup> recent( ) const
		{
			std::scoped_lock lock( this->m_mutex );
			return this->m_recent;
		}

		[[nodiscard]] std::vector<lineup> custom( ) const
		{
			std::scoped_lock lock( this->m_mutex );
			std::vector<lineup> out{};
			for ( const auto& l : this->m_lineups )
			{
				if ( l.origin == source::custom ) out.push_back( l );
			}
			return out;
		}

		void request_reload( ) { this->m_reload_request.store( true ); }
		void request_save_recent( std::string id, std::string name ) { this->push_request( { request_kind::save_recent, std::move( id ), std::move( name ), {} } ); }
		void request_discard_recent( std::string id ) { this->push_request( { request_kind::discard_recent, std::move( id ), {}, {} } ); }
		void request_delete_custom( std::string id ) { this->push_request( { request_kind::delete_custom, std::move( id ), {}, {} } ); }
		void request_rename_custom( std::string id, std::string name ) { this->push_request( { request_kind::rename_custom, std::move( id ), std::move( name ), {} } ); }
		// lineup baixado da aba public -> vira custom local
		void request_import( lineup l, std::string map ) { this->push_request( { request_kind::import, {}, std::move( map ), std::move( l ) } ); }

	private:
		enum class phase : std::uint8_t { idle, approach, pull, run, jump, release, follow };
		enum class request_kind : std::uint8_t { save_recent, discard_recent, delete_custom, rename_custom, import };

		struct request
		{
			request_kind kind{};
			std::string id{};
			std::string name{};
			lineup data{};
		};

		struct spot
		{
			math::vector3 pos{};
			std::vector<int> lineups{};
		};

		// uma tick do jogador (gravador)
		struct tick_snap
		{
			math::vector3 origin{};
			float pitch{};
			float yaw{};
			float speed{};
			float forward{};
			float left{};
			std::uint64_t buttons{};
			int held{ -1 };
			bool on_ground{};
			float throw_strength{};   // m_flThrowStrength no instante (0..1), pro power_fraction exato
		};

		// granada gravada voando: segue a entidade ate parar/sumir pra achar a queda
		struct landing_track
		{
			std::string lineup_id{};
			std::uintptr_t entity{};
			math::vector3 last{};
			int still_ticks{};
			int ticks{};
			bool active{};
		};

		void push_request( request r )
		{
			std::scoped_lock lock( this->m_ui_mutex );
			if ( this->m_requests.size( ) < 32 ) this->m_requests.push_back( std::move( r ) );
		}

		void ensure_map( );
		void load_map( const std::string& map );
		void rebuild_spots_locked( );
		void process_requests( );
		bool save_custom_locked( ) const;
		void set_status( std::string text );
		void finish_recent_locked( const std::string& id );

		void record_tick( systems::input::usercmd* cmd, const systems::local::snapshot& local, std::uintptr_t weapon, int held );
		void track_landing( const systems::local::snapshot& local );

		[[nodiscard]] bool type_visible( nade type, nade held, bool holding ) const;
		// for_auto: respeita "auto preset grenades" (sem ele, so lineups gravados)
		[[nodiscard]] int pick_target( const math::vector3& origin, const math::vector3& view, nade held, bool for_auto = false ) const;
		void abort_execution( );

		void drive_movement( systems::input::usercmd* cmd, const lineup& target, const math::vector3& origin, const math::vector3& velocity, float yaw );
		void hold_still( systems::input::usercmd* cmd );
		void apply_angles( systems::input::usercmd* cmd, float pitch, float yaw );

		// guardado pelo m_mutex (create_move escreve, render/menu leem)
		mutable std::mutex m_mutex{};
		std::string m_map{};
		std::vector<lineup> m_lineups{};
		std::vector<lineup> m_recent{};
		std::vector<spot> m_spots{};
		int m_target{ -1 };
		phase m_phase{ phase::idle };

		// UI
		mutable std::mutex m_ui_mutex{};
		summary m_summary{};
		std::vector<request> m_requests{};
		std::atomic<bool> m_reload_request{};

		// gravador (so a thread do create_move)
		static constexpr int k_history{ 160 };
		std::array<tick_snap, k_history> m_history{};
		int m_history_head{};
		int m_history_count{};
		float m_last_throw_time{};
		std::uintptr_t m_last_weapon{};
		std::unordered_set<std::uintptr_t> m_known_projectiles{};
		landing_track m_track{};
		int m_record_counter{};

		// estado do auto throw (so a thread do create_move)
		std::atomic<bool> m_owns_input{};
		std::atomic<int> m_held{ -1 };
		bool m_key_latched{};
		bool m_input_initialized{};
		std::uint64_t m_previous_buttons{};
		float m_aim_start_pitch{};
		float m_aim_start_yaw{};
		float m_aim_progress{};
		float m_last_power{ -1.0f };   // forca do tick anterior na fase pull (detecta cruzar o alvo)
		int m_stable_ticks{};
		int m_phase_ticks{};
		int m_total_ticks{};
		std::chrono::steady_clock::time_point m_map_probe{};
	};

} // namespace features::misc
