#pragma once
#include <core/features/movement/movement_events.hpp>
#include <core/features/movement/pixel_surf_feedback.hpp>

#include <limits>
#include <mutex>

#include <core/systems/systems.hpp>
#include <core/features/misc/kill_effects.hpp>

namespace features::misc {

	// Chat print do cheat (prefixo "amphs.club »" branco + roxo). Definido em impacts.cpp.
	// require_alive = false e pros prints que precisam sair com o local morto: um
	// kick vote costuma rolar com meio servidor no chao, e o gate de vivo engolia
	// a linha inteira.
	namespace detail
	{
		void chat_print_vixy( const char* msg, bool require_alive = true );
	}

	class projectile_trajectory
	{
		// grenade aim reusa simulate()/render_trajectory() (com m_flight_mutex) em
		// vez de ter uma segunda fisica de granada.
		friend class grenade_aim;

	public:
		struct trajectory
		{
			std::vector<math::vector3> points{};
			std::vector<math::vector3> bounces{};
			math::vector3 end_pos{};
			// velocidade na ultima batida (vies do fogo previsto)
			math::vector3 end_velocity{};
			float duration{};
			int end_tick{ -1 };
			bool valid{};
			// estourou encostado numa superficie (molotov: senao foi no ar)
			bool on_surface{};
			// precise: molotov que acaba dentro de smoke aberta (sem fogo)
			bool extinguished{};
		};

		struct in_flight_grenade
		{
			std::uintptr_t entity{};
			std::uintptr_t weapon_hash{};
			std::uint32_t thrower_handle{};
			bool is_enemy{};
			trajectory traj{};
			std::chrono::steady_clock::time_point throw_time{};
			std::chrono::steady_clock::time_point last_seen{};
			std::chrono::steady_clock::time_point detonate_time{};
			bool corrected{};
			bool detonated{};
		};

		struct damage_info
		{
			int damage{};
			bool is_lethal{};
			math::vector3 position{};
			bool is_self{};
		};

		[[nodiscard]] std::vector<damage_info> estimate_he_damage( const math::vector3& endpoint ) const;

		void on_render( xdraw::draw_list& draw_list );
		void on_create_move( systems::input::usercmd* cmd );

		[[nodiscard]] bool should_stop( ) const { return this->m_needs_air_stop; }
		[[nodiscard]] std::vector<in_flight_grenade> in_flight( ) const { std::scoped_lock lock( this->m_flight_mutex ); return this->m_in_flight; }
		// linha da granada na mao do ultimo frame (fogo previsto do molotov na mao)
		struct held_preview
		{
			trajectory traj{};
			std::uintptr_t weapon_hash{};
		};
		[[nodiscard]] std::optional<held_preview> held( ) const
		{
			std::scoped_lock lock( this->m_flight_mutex );
			if ( !this->m_held.traj.valid || std::chrono::steady_clock::now( ) - this->m_held_time > std::chrono::milliseconds( 100 ) )
				return std::nullopt;
			return this->m_held;
		}

		/// Skip collision with thrower only for opening sim ticks so the nade clears the hand/body.
		static constexpr int k_thrower_collision_skip_ticks{ 18 };

	private:
		static constexpr auto k_gravity_scale{ 0.4f };
		static constexpr auto k_elasticity{ 0.45f };
		static constexpr auto k_hull_size{ 2.0f };
		static constexpr auto k_forward_offset{ 22.0f };
		static constexpr auto k_pull_back{ 6.0f };
		static constexpr auto k_velocity_inherit{ 1.25f };
		static constexpr auto k_stop_speed_sq{ 400.0f };
		static constexpr auto k_steep_bounce_speed_sq{ 96000.0f };
		static constexpr auto k_steep_bounce_normal_z{ 0.7f };
		static constexpr auto k_max_ticks{ 4096 };
		static constexpr auto k_ticks_per_point{ 2 };
		static constexpr auto k_max_bounces{ 20 };
		static constexpr auto k_max_delay_ticks{ 32 };
		static constexpr auto k_throw_cooldown{ 0.75f };
		static constexpr auto k_missing_grace{ 0.1f };
		static constexpr auto k_fade_duration{ 0.75f };
		static constexpr auto k_player_hit_fraction_threshold{ 0.7f };
		static constexpr auto k_player_dampen_dot_threshold{ 0.5f };


		void setup_throw( std::uintptr_t local_pawn, std::uintptr_t weapon, math::vector3& origin, math::vector3& velocity );
		void simulate( const math::vector3& start, const math::vector3& velocity, std::uintptr_t thrower_pawn, trajectory& out );
		void step_simulation( math::vector3& pos, math::vector3& vel, std::uintptr_t thrower_pawn, int sim_tick, bool& hit, bool& detonated );
		void resolve_collision( const systems::tracing::result& trace, math::vector3& pos, math::vector3& vel, std::uintptr_t thrower_pawn, int sim_tick, bool& detonated ) const;
		void set_simulation_params( std::uintptr_t weapon_hash );
		[[nodiscard]] bool should_detonate( const math::vector3& vel, int tick ) const;
		[[nodiscard]] static math::vector3 clip_velocity( const math::vector3& velocity, const math::vector3& normal, float overbounce );

		void update_weapon_properties( std::uintptr_t weapon, std::uintptr_t weapon_vdata );
		void update_in_flight( const systems::local::snapshot& local );
		[[nodiscard]] std::uintptr_t get_other_name( std::uint32_t schema_hash );

		void correct_throw_angles( systems::input::usercmd* cmd, const systems::local::snapshot& local, std::uintptr_t weapon );
		void compute_desired_direction( math::vector3& desired_forward ) const;

		void compute_damage_at_endpoint( const trajectory& traj, std::vector<damage_info>& damages, const systems::local::snapshot& local, bool include_self = false ) const;

		void render_preview( xdraw::draw_list& draw_list, const systems::local::snapshot& local );
		void render_trajectory( xdraw::draw_list& draw_list, const trajectory& traj, float alpha, bool is_thrown, const systems::local::snapshot& local, bool is_local_thrower = true, bool is_enemy = true ) const;

		std::uintptr_t m_weapon_vdata{};
		std::uintptr_t m_weapon_hash{};
		float m_throw_velocity{};
		float m_detonate_time{ 1.5f };
		float m_velocity_threshold{ 0.1f };

		float m_sv_gravity{};
		float m_molotov_max_slope_z{};

		mutable std::mutex m_flight_mutex{};
		std::vector<in_flight_grenade> m_in_flight{};
		held_preview m_held{};
		std::chrono::steady_clock::time_point m_held_time{};

		// batida do ultimo step_simulation (resolve_collision)
		math::vector3 m_hit_velocity{};
		// regras exatas do servidor no fim (precise trajectory / granada em voo):
		// smoke estoura ao tocar fogo; molotov que acaba em smoke apaga
		bool m_precise{};
		std::vector<math::vector3> m_precise_fires{};
		std::vector<std::uintptr_t> m_precise_smokes{};
		void collect_precise_context( );
		[[nodiscard]] bool touches_fire( const math::vector3& pos ) const;
		[[nodiscard]] bool inside_smoke( const math::vector3& pos ) const;
		// HE na mao que pega em alguem do time (cor team damage)
		[[nodiscard]] bool hits_teammate( const math::vector3& endpoint, const systems::local::snapshot& local ) const;

		std::chrono::steady_clock::time_point m_last_throw_time{};
		bool m_was_holding{};
		bool m_should_preview{};

		bool m_was_forward_only{};
		bool m_delay_release{};
		bool m_delayed_attack2{};
		bool m_needs_air_stop{};
		bool m_throw_stopping{};
		float m_delayed_strength{ 1.0f };
		int m_delay_ticks{};
	};

	class impacts
	{
	public:
		void on_render_early( xdraw::draw_list& draw_list );
		void on_frame_stage_notify( );
		void on_level_change( );
		void on_level_shutdown( );
		void on_render( xdraw::draw_list& draw_list );
		void on_movement_command(systems::input::usercmd* cmd);
		// Local movement events for the PX/JB/EB HUD, independent of the event logs.
		// Seconds since each event (-1: never); pixel_active while a pixel surf lasts.
		struct movement_indicator_state { float since_pixel{-1.f}, since_edge{-1.f}, since_jump{-1.f}; bool pixel_active{}; };
		[[nodiscard]] movement_indicator_state movement_indicators() const;
		void on_report_hit( std::uintptr_t msg );
		void on_player_hurt( std::uintptr_t event );
		void on_bullet_impact( std::uintptr_t event );
		void on_base_fire_guns_get_inaccuracy( std::uintptr_t weapon, float inaccuracy );
		// Contexto de lag comp de um tiro do trigger (legit.cpp) para classificar
		// o miss e escrever a linha "[trigger miss]".
		struct shot_diag
		{
			math::vector3 aim_point{};
			int record_tick{};
			int record_age{};      // now_tick - record_tick
			int edge_ticks{};      // record_tick - primeiro tick restauravel (0 = na borda)
			int render_tick{};
			float render_frac{};
			bool render_from_ring{}; // carimbo = ring da captura do record (senao tick + L + 1)
			int player_tick{};
			int now_tick{};
			int tick_base{};
			int lerp_ticks{};
			float latency{};
			bool extrapolated{};
			bool from_ring{};
			bool valid{};
			// Gate do tiro: seed mode (no spread) ou hit chance.
			bool no_spread{};      // no spread ligado no grupo
			bool ns_exact{};       // correcao exata aplicada (senao: gate de hitchance)
			float needed_hc{};     // hitchance exigido (0..1)
			float inaccuracy{};    // inaccuracy prevista DO TIRO (pos-movimento)
			float inaccuracy_pre{};// inaccuracy do estado atual (antes do movimento)
			bool jump{};           // o comando do tiro pula (bala sai com inaccuracy de pulo)
			bool penetrated{};     // o ponto escolhido atravessava parede (autowall)
			bool current_pose{};   // alvo sem track no servidor (simtime parado)
			int weapon_def{};
		};
		void on_boom( std::uintptr_t victim_pawn, int hitgroup, float damage, float hitchance, float inaccuracy, float spread, const math::vector3& aim_angle, const math::vector3& shoot_position, int tick, const std::array<systems::bones::data, 27>& skeleton, const shot_diag* shot_info = nullptr );

		[[nodiscard]] static std::vector<std::string> list_custom_sounds( );
		[[nodiscard]] static std::string custom_sounds_directory_narrow( );
		void play_custom_sound( std::string_view filename, float volume ) const;

	private:
		struct shot_record
		{
			std::uintptr_t victim_pawn{};
			int hitgroup{};
			float damage{};
			float hitchance{};
			float predicted_inaccuracy{};
			float predicted_spread{};
			float server_inaccuracy{};
			math::vector3 aim_angle{};
			math::vector3 shoot_position{};
			math::vector3 impact_position{};
			float best_impact_dist_sq{ FLT_MAX };
			int tick{};
			float time{};
			float impact_time{};
			std::array<systems::bones::data, 27> skeleton{};
			bool resolved{};
			bool server_confirmed{};
			bool impact_confirmed{};
			math::vector3 target_velocity{};
			std::uint32_t weapon_type{};
			shot_diag diag{};
		};

		// Resultado da analise de um tiro sem dano (ou com hitgroup errado).
		struct shot_analysis
		{
			const char* reason{ "unknown" };
			float deviation_deg{};     // angulo entre a mira e o impacto
			float cone_deg{};          // cone de spread previsto
			float impact_dist{};
			float target_dist{};
			bool through_record{};     // o raio do impacto passa pelas hitboxes do record
			bool ideal_through{};      // o raio ideal (mira) passa pelas hitboxes do record
			bool aimed_through{};      // o raio do impacto passa pela hitbox MIRADA do record
			bool ideal_blocked{};      // o raio ideal bate em algo antes do alvo (trace de mundo)
			float seed_dev{ -1.0f };   // refinado: angulo entre a bala prevista e a real (-1 = n/a)
		};

		struct hit_data
		{
			std::uintptr_t victim{};
			std::uintptr_t victim_pawn{};
			int damage{};
			int health{};
			int hitgroup{};
			int expected_hitgroup{};
			bool was_aimbot{};
			std::string mismatch_reason{};
			std::uint32_t weapon_type{};
			float expected_damage{};
		};

		struct hitmarker
		{
			math::vector3 position{};
			float time{};
			int damage{};
			bool headshot{};
			std::uintptr_t victim{};
		};

		struct log
		{
			std::string name{};
			std::string hitgroup{};
			std::string reason{};
			int damage{};
			int health{};
			float time{};
			float duration{};
			animation::spring offset{};
			animation::fade alpha{};
			bool snapped{};
			bool is_miss{};
			std::uint32_t weapon_type{};
			float y_s{ -1.0f }; // y suavizado na pilha do hit log (-1 = ainda nao desenhado)
		};

		struct pending_hit
		{
			math::vector3 position{};
			float time{};
		};

		struct bullet_impact
		{
			math::vector3 position{};
			float time{};
		};

		[[nodiscard]] const char* classify_shot_deviation( const shot_record& shot ) const;
		// registered_hit: o servidor deu dano (hitgroup diferente do mirado).
		[[nodiscard]] shot_analysis analyze_shot( const shot_record& shot, bool registered_hit = false ) const;
		// Linha compacta "[trigger miss]" / "[trigger hit]" (console se console_log,
		// sempre no amphs_init.log).
		void write_shot_diag( const shot_record& shot, const shot_analysis& analysis, const char* kind, std::string_view name, int dealt_hitgroup ) const;
		[[nodiscard]] hit_data parse_event( std::uintptr_t event );
		[[nodiscard]] std::string get_player_name( std::uintptr_t controller );
		[[nodiscard]] std::string get_player_name_from_pawn( std::uintptr_t pawn );
		[[nodiscard]] float distance_to_nearest_hitbox( const shot_record& shot ) const;
		// hitgroup >= 0: so hitboxes desse hitgroup (o mirado).
		[[nodiscard]] float ray_distance_to_nearest_hitbox( const shot_record& shot, const math::vector3& direction, int hitgroup = -1 ) const;

		void add_hit_log( const hit_data& data );
		void add_miss_log( const shot_record& shot, const char* reason );
		void check_misses( );
		// Angulo entre a bala prevista pelo seed (no spread exato) e a real (-1 = sem dado).
		[[nodiscard]] float seed_deviation( const shot_record& shot ) const;

		void render_hit_markers( xdraw::draw_list& draw_list, float time );
		void render_logs( xdraw::draw_list& draw_list, float time );
		void flush_movement_events();
		// Efeito de tela do evento (postfx screen_fx). slot: 0 pixel, 1 edge, 2 jump.
		void trigger_movement_visual(int slot);
		features::movement::detail::movement_event_tracker m_movement_tracker{};
        features::movement::detail::pixel_feedback_observer m_pixel_feedback{};
		std::vector<features::movement::detail::movement_event> m_movement_events{};
		// Screen feed (bottom-left): "amphs - edge bug - 401 u/s". Fed by
		// flush_movement_events (frame stage), drawn on Present under m_mtx.
		struct movement_feed_entry
		{
			char text[ 48 ]{};      // "edge bug - 401 u/s" (without the brand)
			double born{};          // steady seconds
			float y_s{ -1.0f };     // smoothed stack y (-1 = not drawn yet)
			float fade_out_at{ -1.0f };
		};
		std::vector<movement_feed_entry> m_movement_feed{};
		void push_movement_feed( const char* text );
		void render_movement_feed( xdraw::draw_list& draw_list );
		std::array<std::atomic<long long>,3> m_indicator_ms{};   // pixel start, edge, jump (steady ms)
		std::atomic<bool> m_indicator_pixel_active{};

		void render_bullet_impact_overlays( xdraw::draw_list& draw_list, float time );

		void play_sound( settings::misc::impacts::sound_type type, float volume, std::string_view custom_file = {} );
		void play_hit_effect( );
		void play_kill_effect( std::uintptr_t victim_pawn, bool track_bound = false );
		void prune_kill_effects( );
		void release_kill_effects( );
		void play_bullet_impact_effect( const math::vector3& position );
		void play_bullet_tracer( const math::vector3& position );
		void flush_buffered_impacts( );

		std::vector<hitmarker> m_hitmarkers{};
		std::vector<log> m_logs{};
		std::vector<pending_hit> m_pending_hits{};
		std::vector<shot_record> m_pending_shots{};
		std::vector<bullet_impact> m_bullet_impacts{};
		mutable std::mutex m_mtx{};

		// amphs port: kill effects. Tracked spawns are destroyed 800ms after birth
		// and on level change/shutdown — lightning-style particles AV the engine
		// if they survive into the soundsystem teardown.
		struct tracked_kill_effect
		{
			std::uint32_t effect_index{};
			std::uint64_t spawn_tick{};
			std::uint32_t lifetime_ms{ 800 }; // motion effects: ghost life + 1.3 s
		};

		std::vector<tracked_kill_effect> m_kill_effects_tracked{};
		std::array<bool, killfx::k_effect_count> m_kill_effect_loaded{};
		std::uint64_t m_kill_effect_last_spawn{};
		std::array<std::uint64_t, 3> m_kill_effect_recent{};
		std::size_t m_kill_effect_recent_idx{};

		bool m_bullet_impact_effect_loaded{};
		std::uint32_t m_bullet_tracers_loaded{}; // bit por estilo ja precacheado

		std::vector<math::vector3> m_buffered_impacts{};
		math::vector3 m_buffered_eye_position{};
		float m_buffered_impact_time{ -1.0f };
	};

	class removals
	{
	public:
		void on_prepare_scene_material( std::uintptr_t material ) const;
		void on_override_view( std::uintptr_t view_setup ) const;
		void on_frame_stage_notify( );
		bool should_hide_viewmodel( std::uintptr_t entity, std::uint32_t type ) const;
		void restore_decals( ) { this->apply_decals( false ); }

	private:
		void apply_decals( bool want );
		void apply_fullbright( bool want );

		struct saved_decal_cvar
		{
			c_convar* cvar{};
			bool original{};
		};
		std::array<saved_decal_cvar, 2> m_decal_saved{};

		// Fullbright: batch-toggles the client shadow convars. We save each cvar's
		// original int value the first time we set it to 0, so a toggle-off restores
		// exactly what the user (or the game) had before, no matter which convars
		// resolved on this build.
		struct saved_cvar
		{
			c_convar* cvar{};
			int original{};
		};
		static constexpr std::size_t k_max_shadow_cvars{ 256 };
		std::array<saved_cvar, k_max_shadow_cvars> m_shadow_saved{};
		std::size_t m_shadow_saved_count{};
		bool m_fullbright_active{};

		// Snapshot dos toggles de cena que o fullbright força pra "lavar" o baked
		// lightmap visualmente (convar não apaga baked). Quando destogla, restaura.
		struct scene_boost_snapshot
		{
			bool world_setting{};
			std::uint32_t world_color{};
			bool lighting{};
			std::uint32_t lighting_color{};
			float lighting_intensity{};
			bool gamma{};
			float gamma_value{};
			bool taken{};
		};
		scene_boost_snapshot m_scene_boost_saved{};
	};

	class camera
	{
	public:
		void on_override_view( std::uintptr_t view_setup );
		void update_fov_sensitivity( std::uintptr_t player_pawn ) const;
		// freecam ativo: segura o player parado, sem atirar, mirando no angulo
		// de quando o freecam ligou
		void on_create_move( systems::input::usercmd* cmd ) const;
		// mouse do freecam: antes do original prende a mira numa referencia, depois
		// le o delta (mouse puro), soma no angulo da camera e devolve o do corpo.
		// Nao depende da view do engine (morto, ela segue o alvo espectado).
		[[nodiscard]] bool freecam_active( ) const noexcept { return this->m_freecam_active; }
		void freecam_input_pre( std::uintptr_t csgo_input );
		void freecam_input_post( std::uintptr_t csgo_input );
		// tecla que o freecam usa: o wndproc engole o keydown (morto, o espectador
		// andava/trocava de modo junto com a camera)
		[[nodiscard]] bool freecam_owns_key( int vk ) const noexcept;

	private:
		// true = freecam dono da camera neste frame
		bool do_freecam( std::uintptr_t view_setup );
		void stop_freecam( );
		void do_thirdperson( std::uintptr_t view_setup, std::uintptr_t local_pawn ) const;
		void do_fov_change( std::uintptr_t view_setup, std::uintptr_t local_pawn ) const;
		void do_aspect_ratio_change( std::uintptr_t view_setup );

		mutable float m_cached_fov_sensitivity{ -1.0f };
		mutable bool m_cached_scoped{};
		mutable float m_cached_target_fov{};
		mutable bool m_fov_was_on{};

		bool m_freecam_active{};
		math::vector3 m_freecam_origin{};
		math::vector3 m_freecam_body_angles{};
		math::vector3 m_freecam_angles{};
		bool m_freecam_pinned{};
		std::chrono::steady_clock::time_point m_freecam_last{};
	};

	class hud
	{
	public:
		void on_render( xdraw::draw_list& draw_list );

	private:
		void do_crosshair( xdraw::draw_list& draw_list, float cx, float cy ) const;
		void do_scope( xdraw::draw_list& draw_list, float cx, float cy, float screen_h, std::uintptr_t local_pawn );
		void do_scope_classic( xdraw::draw_list& draw_list, float cx, float cy, float screen_h ) const;
		void do_hat( xdraw::draw_list& draw_list, std::uintptr_t local_pawn ) const;
		void do_velocity( xdraw::draw_list& draw_list, float cx, float screen_h, std::uintptr_t local_pawn );

		static constexpr std::size_t k_velocity_history{ 120 };

		float m_scope_anim{};
		float m_spread_smooth{};
		std::uint32_t m_last_weapon{};
		float m_cached_spread_pixels{};
		int m_scope_update_frame{};
		std::array<float, k_velocity_history> m_velocity_history{};
		std::size_t m_velocity_history_count{};
		std::size_t m_velocity_history_head{};
		float m_velocity_smoothed{};
		float m_velocity_scale{};
		float m_velocity_sample_elapsed{};
		std::uintptr_t m_velocity_pawn{};
	};

	class dlight
	{
	public:
		void on_present( );
		void on_frame_stage_notify( );
		void on_level_shutdown( );
		void apply_scene_color( std::uintptr_t object ) const;
		// Entradas do gerenciador do motor seguras agora (thread do jogo). O night
		// lights (world/night_lights) divide as mesmas 32 entradas.
		[[nodiscard]] int active_entries( ) const;

		// slot 0 = self, slots 1..k_slot_count-1 = remote pawns.
		static constexpr std::size_t k_slot_count = 16;

	private:
		// Per-source config snapshot, published from on_present under the mutex so
		// the game thread reads a coherent set for one frame.
		struct group_snapshot
		{
			bool enabled{};
			std::uint32_t packed_color{};
			float radius{ 300.0f };
			float z_offset{ 2.0f };
		};

		struct config_snapshot
		{
			group_snapshot self{};
			group_snapshot enemies{};
			group_snapshot teammates{};
		};

		// Each slot owns a unique keyed entry in the engine's light manager. Keys
		// are k_key_base | slot_index (VLI\0..VLI\x0F), independent of pawn ptr,
		// so retiring one pawn's light never touches another's.
		struct slot
		{
			std::uintptr_t pawn{};
			std::uintptr_t entry{};
			std::atomic<std::uintptr_t> scene_object{};
			std::atomic<std::uint32_t> packed_color{};
			std::atomic<float> scale{};
			bool used_this_frame{};
			bool logged_submission{};
			bool logged_scene{};
		};

		void retire_slot( std::size_t slot_idx );
		void retire_all_slots( );
		void reset_slot_state( std::size_t slot_idx );
		[[nodiscard]] std::size_t acquire_remote_slot( std::uintptr_t pawn );
		[[nodiscard]] bool submit_slot(
			std::size_t slot_idx,
			std::uintptr_t pawn,
			const math::vector3& origin,
			const group_snapshot& cfg,
			std::uintptr_t alloc_light,
			float curtime );

		std::mutex m_mutex{};
		config_snapshot m_config{};
		std::uintptr_t m_manager{};
		std::array<slot, k_slot_count> m_slots{};
	};

	// Team damage: soma o dano que o local causou em aliados na partida e avisa
	// antes do servidor chutar. Limites tirados do server.dll (2026-09-26):
	//   mp_td_dmgtokick 300        -> kick quando o total da partida passa de 300
	//   mp_td_dmgtowarn 200        -> o servidor avisa acima de 200
	//   mp_td_spawndmgthreshold 50 -> kick com mais de 50 de dano em aliado...
	//   mp_spawnprotectiontime 5   -> ...nos primeiros 5 s do round
	// O servidor soma CTakeDamageResult::m_flDamageDealt (nao limitado pela vida
	// que o aliado tinha), o mesmo valor que chega em dmg_health do player_hurt.
	// Esses convars so existem no server.dll: em servidor oficial o cliente nao
	// ve o valor real, entao os defaults acima valem; em listen server local o
	// CONVAR acha o valor de verdade.
	class team_damage
	{
	public:
		static constexpr int k_default_kick{ 300 };
		static constexpr int k_default_warn{ 200 };
		static constexpr int k_default_spawn_threshold{ 50 };
		static constexpr float k_default_spawn_window{ 5.0f };
		// limite de TK: valor conhecido do MM (nao achei o check no server.dll —
		// o total de dano ja inclui o dano das kills, que e o que o servidor mede)
		static constexpr int k_tk_limit{ 3 };

		struct victim
		{
			std::string name{};
			int damage{};
			int kills{};
		};

		struct snapshot
		{
			std::vector<victim> victims{};
			int total{};
			int kills{};
			int round_damage{};      // dano em aliado neste round (janela de spawn usa ele)
			float round_start{ -1.0f }; // C_CSGameRules::m_fRoundStartTime (fim do freeze)
			float last_hit_time{ -1.0f };
			int last_hit_damage{};
			int kick_limit{ k_default_kick };
			int warn_limit{ k_default_warn };
			int spawn_threshold{ k_default_spawn_threshold };
			float spawn_window{ k_default_spawn_window };
		};

		void on_player_hurt( std::uintptr_t event );
		void on_player_death( std::uintptr_t event );
		void on_round_start( );
		void reset( );

		[[nodiscard]] snapshot get( ) const
		{
			std::scoped_lock lock( this->m_mtx );
			return this->m_state;
		}

	private:
		void refresh_limits( );
		victim& find_victim( const std::string& name );

		mutable std::mutex m_mtx{};
		snapshot m_state{};
		// qual aviso de chat ja saiu nesta partida (0 = nenhum, 1 = warn, 2 = perto do kick)
		int m_chat_stage{};
		bool m_spawn_warned{};
	};

	// Porte do PluginSense: envia comando "say" no chat automatico em duas ocasioes.
	// kill say -> ao matar alguem; chat spammer -> a cada N segundos in-game.
	class chat
	{
	public:
		void on_player_death( std::uintptr_t event );
		void on_frame_stage_notify( );
		void on_round_start( );

	private:
		void send( std::string_view msg );
		void exec( const char* command ) const;
		void do_chat_spam( );
		void do_voice_spam( );

		std::chrono::steady_clock::time_point m_last_spam{};
		std::chrono::steady_clock::time_point m_last_voice_spam{};
		// cursor do modo random, pra nao repetir a mesma fala duas vezes seguidas.
		int m_last_voice_line{ -1 };
	};

	// reveal votes: painel de quem votou o que. O CS2 nao networka mais o voto
	// por jogador, entao a lista nasce do evento vote_cast (game thread) e o
	// ciclo de vida da votacao vem do C_VoteController (lido no render).
	class votes
	{
	public:
		using clock = std::chrono::steady_clock;

		struct voter
		{
			std::string name{};
			std::uint64_t steam_id{};
			std::uintptr_t controller{};
			int option{};   // 0 = yes, 1 = no (yes/no vote); outros = opcao N+1
			int team{};
			bool local{};
			clock::time_point when{};
		};

		struct snapshot
		{
			std::vector<voter> voters{};
			int yes{};
			int no{};
			int potential{};
			// 0..1: some devagar depois que a votacao acaba
			float alpha{};
		};

		void on_vote_cast( std::uintptr_t event );
		void reset( );

		// Render thread: le o C_VoteController, fecha a votacao e devolve a copia.
		[[nodiscard]] snapshot poll( );

	private:
		mutable std::mutex m_mtx{};
		std::vector<voter> m_voters{};
		int m_yes{}, m_no{}, m_potential{};
		bool m_active{};
		// o C_VoteController mostrou esta votacao (issue/placar): ele decide o fim
		bool m_ctrl_live{};
		int m_ctrl_total{};
		// ultimo m_iActiveIssueIndex visto; so a subida -1 -> >= 0 abre o painel
		int m_last_issue{};
		clock::time_point m_session_start{};
		clock::time_point m_ended{};
		clock::time_point m_last_cast{};
	};

	class other
	{
	public:
		void on_round_start( );
		void on_frame_stage_notify( );
		void do_kill_feed_preservation( );
		// Reset do timeout do CCSGO_HudDeathNotice no level shutdown, senao o
		// Panorama killfeed HUD itera entries com IGameEvent* recycled (AV do CS2).
		void on_level_shutdown( );

		[[nodiscard]] bool is_alpha_changed( ) const { return this->m_is_alpha_changed; }

		// Um nick da partida, pronto pro menu: o name changer copia isso pro campo
		// de nome. Serve tanto pra aliado quanto pra inimigo, dai o is_enemy.
		struct match_player
		{
			std::string name{};
			bool is_enemy{};
		};

		[[nodiscard]] static std::vector<match_player> list_match_players( );

		static inline std::string s_display_name{};
		static inline bool s_name_change_pending{};
		void update_vote_name( ); // Game thread, including death/spectating/map gaps.
		// Game thread SEM gate de local: o popup de partida aparece no menu principal.
		void do_auto_accept( );
		// Tambem sem gate: desligar no menu principal (sem pawn) tem que devolver
		// os cvars / soltar a tecla na hora, nao so na proxima partida.
		void do_viewmodel_adjust( );
		void restore_viewmodel_cvars( );
		// Override modifiers (porte da neverwin): roda DEPOIS do calc do viewmodel do
		// C_CS2HudModelArms e tira/soma a fracao de cada parcela (bob, rotation sway,
		// velocity sway, in air, lower weapon, ladder bob) lida do estado do arms.
		void apply_viewmodel_modifiers( std::uintptr_t arms, float* origin, float* angles );
		void do_anti_afk( );
		void release_anti_afk( );
		// Listen server local (partida privada/bots): "sv_cheats 1" uma vez por mapa.
		void do_auto_sv_cheats( );

	private:
		bool m_vote_name_hold{};
        bool m_name_settings_seen{},m_seen_name_enabled{},m_seen_clantag_enabled{};
        std::string m_seen_manual_name{},m_vote_diagnostic{};
		void do_autobuy( ) const;
		void tick_autobuy( );
		// round_start chega antes do cliente ver o respawn: o `buy` local era
		// recusado (pawn morto/fora da buyzone). Arma aqui e dispara no frame.
		std::atomic<bool> m_autobuy_pending{};
		std::chrono::steady_clock::time_point m_autobuy_deadline{};
		void do_player_alpha_changing( );
		void do_reveal_radar( ) const;
		void do_name_changing( );
		void do_ragdoll_gravity( );
		void do_spectator( );

		// original guardado na primeira ativacao para poder devolver no desligar
		float m_ragdoll_gravity_original{ std::numeric_limits<float>::quiet_NaN( ) };
		bool m_ragdoll_gravity_applied{};

		// auto accept: reserva global resolvida do corpo do SetLocalPlayerReady
		std::uintptr_t m_accept_reserva{};
		bool m_accept_resolved{};
		bool m_accept_was_waiting{};
		bool m_accept_done{};
		int m_accept_attempts{};
		std::uint64_t m_accept_found_tick{};
		std::uint64_t m_accept_last_try{};
		std::uint64_t m_cancel_btn_last_try{};
		bool m_cancel_btn_run_failed{};
		int m_cancel_probe_count{};

		void do_accept_cancel_button( );

		// spectate enemies
		bool m_spec_active{};
		int m_spec_idx{};
		bool m_spec_prev_lmb{};
		bool m_spec_prev_rmb{};
		int m_saved_forcecam{ -1 };
		bool m_is_alpha_changed{};
		bool m_name_changer_active{};
		std::uintptr_t m_name_changer_controller{};
		std::string m_original_name{};
		std::string m_last_sent_name{};
		float m_last_spawntime{};
		// viewmodel_offset_x/y/z + viewmodel_fov de antes de ligar o "viewmodel
		// adjust": sao cvars salvos na config do CS2, entao desligar devolve o
		// valor do jogador em vez de deixar o nosso gravado.
		std::array<float, 4> m_vm_original{};
		bool m_vm_applied{};
		// parcela de bob suavizada igual ao engine (o lag do 0x1364 mistura bob e
		// velocity sway; o que nao e bob e sway)
		std::array<float, 3> m_vm_bob{};
		std::uintptr_t m_vm_bob_arms{};
		std::chrono::steady_clock::time_point m_vm_bob_time{};

		// anti afk: cvars +forward/+back pulsados quando nao ha input real
		std::uint64_t m_afk_last_pulse{};
		std::uint64_t m_afk_release_at{};
		bool m_afk_back{};
	};

	// this is so ghetto but fuck it for now it works


	struct c_panel_2d {

	};

	struct c_top_level_window_source_2 {

	};

	class c_ui_panel {
	public:
		void* m_vtable; //0x0000
		c_panel_2d* m_panel; //0x0008
		char* m_panel_name; //0x0010
		c_ui_panel* m_parent_panel; //0x0018
		c_top_level_window_source_2* m_ui_window; //0x0020
		int32_t m_child_ui_panel_count; //0x0028
		std::uint8_t pad_0000 [0x4]; //0x002C
		c_ui_panel** m_children_ui_panel_array; //0x0030
		std::uint8_t pad_0001 [0x18]; //0x0038
		float m_width; //0x0050
		float m_height; //0x0054
		std::uint8_t pad_0002 [0x270]; //0x0058
	};

	//class c_ui_engine {
	//public:
	//	void run_script (c_ui_panel* panel, const char* script) {
	//		const auto vmt = *reinterpret_cast<std::uintptr_t*>(this);
	//		const auto fn = *reinterpret_cast<std::uintptr_t*>(vmt + 77 * sizeof (std::uintptr_t));

	//		using fn_t = void (__thiscall*)(c_ui_engine*, c_ui_panel*, const char*, const char*, std::uint64_t);
	//		reinterpret_cast<fn_t>(fn)(this, panel, script, nullptr, 0);
	//	}
	//};

	struct panel_data_t {
		std::uint8_t pad_0000 [8];
		uint32_t m_flags;
		uint32_t m_visible;
		c_ui_panel* m_panel;
		uint32_t m_panel_id;
		std::uint8_t pad_0001 [4];
	};

	class c_ui_engine {
	public:
		void* m_vtable; //0x0000
		std::uint8_t pad_0000 [0x220]; //0x002C
		panel_data_t* m_panels_array; //0x0228
		int32_t m_panel_count; //0x0230
		std::uint8_t pad_0001 [0x3CC]; //0x002C
		void* m_isolate; //0x0600
		std::uint8_t pad_0002 [0x2E0]; //0x002C

		void* m_panel_stack [63]; //0x08E8
		int32_t m_panel_stack_depth; //0x0AE0
		std::uint8_t pad_0003 [0x8C]; //0x002C
		void* m_script_cache; //0x0B70
		std::uint8_t pad_0004 [0x10]; //0x002C

		void run_script (c_ui_panel* panel, const char* script);

	};

	class c_panorama_ui_engine {
	private:
		std::uint8_t pad_0001 [40]; //0x002C
		c_ui_engine* m_ui_engine; //0x0028
	public:
		c_ui_engine* get_ui_engine ();
	};

	// Log de compra estilo "<nick> bought [icones]": item_purchase agrupado por
	// jogador (uma linha por round), some depois de alguns segundos sem compra.
	class buy_log
	{
	public:
		void on_item_purchase( std::uintptr_t event );
		void on_round_start( );
		void reset( );
		void on_render( xdraw::draw_list& draw_list );

	private:
		struct item
		{
			std::string name{};
			std::chrono::steady_clock::time_point added{};
		};

		struct line
		{
			std::uintptr_t controller{};
			std::string name{};
			int team{};
			std::vector<item> items{};
			std::chrono::steady_clock::time_point born{};
			std::chrono::steady_clock::time_point last{};
			float y{ -1.0f }; // posicao animada da linha (sobe suave quando uma de cima sai)
			float w{};        // largura animada da pilula (cresce quando entra icone)
		};

		std::mutex m_mtx{};
		std::vector<line> m_lines{};
		std::chrono::steady_clock::time_point m_last_frame{};
	};

	class scoreboard_weapons {
	public:
		void on_frame_stage_notify ();
		void on_level_change ();

	private:
		struct weapon_entry {
			std::string name {};
			int         type {};

			bool operator==(const weapon_entry& o) const {
				return name == o.name && type == o.type;
			}
		};

		struct player_weapon_state {
			std::vector<weapon_entry> weapons {};
			std::string               active_name {};

			bool operator==(const player_weapon_state& o) const {
				return weapons == o.weapons && active_name == o.active_name;
			}
		};

		void try_initialize ();
		[[nodiscard]] c_ui_panel* find_hud_panel () const;
		[[nodiscard]] bool run_script (const std::string& script);
		// Ao inves de rodar 1 script por jogador (18 evals V8/frame em fim de round
		// com 18 players — cada eval e uma chance de bater o teardown do panorama),
		// cada player agora APPENDA seu snippet no batch e o frame roda 1 script so.
		struct pending_update {
			std::uint64_t steamid {};
			player_weapon_state state {};
		};
		void collect_player_weapons (
			std::uintptr_t controller,
			std::span<const systems::entities::cached> items,
			std::string& batch,
			std::vector<pending_update>& commits);
		void clear_all ();

		bool                                                 m_script_injected {};
		bool                                                 m_scoreboard_open {};
		std::unordered_map<std::uint64_t, player_weapon_state> m_cache {};
		int                                                  m_throttle {};
		int                                                  m_init_throttle {};
		// Debounce: bloqueia run_script por N ms apos level change enquanto a
		// panorama HUD faz teardown/rebuild. Sem isso, o FindChildrenWithClass
		// -Traverse itera filhos ja freed e o client.dll null-derefa (crash
		// AV em client.dll+0x988751, ver dump 2026-08-11).
		std::uint64_t                                        m_level_change_tick {};

		// The persistent HUD panel hosts scripts; the scoreboard itself is rebuilt
		// whenever it is opened and is resolved from JavaScript at update time.
		c_ui_engine* m_ui_engine {};
		c_ui_panel* m_script_panel {};
	};

	class server_lagger
	{
	public:
		void on_frame_stage_notify( );

	private:
		struct lagger_profile { std::uint32_t msgs; int max_dgrams; std::size_t pkt_off; };
		static constexpr lagger_profile k_profiles[] = { { 65, 14, 1475 }, { 6, 119, 16320 } };
		static constexpr int k_max_amount = 14;

		struct bf_read
		{
			const void* data; std::int32_t data_bytes, data_bits, cur_bit;
			std::uint32_t reserved; const char* name;
			bool overflow, init, dword_safe; std::uint8_t pad[ 5 ];
		};

		struct voice_pkt
		{
			std::array<std::uint8_t, 10 + 16320 + 9 + 5> buf{};
			std::size_t len{};
		};

		static void varint_encode( std::uint32_t v, std::vector<std::uint8_t>& out );
		[[nodiscard]] voice_pkt build_payload( const lagger_profile& p, std::uint64_t xuid, std::uint32_t tick );
		static void destroy_msg( void* m );
		[[nodiscard]] void* craft_voice( void* nm, const voice_pkt& vd );
		void flood( void* ch, void* nm, const voice_pkt& vd, const lagger_profile& p, std::uint32_t cnt );

		std::mt19937_64 m_rng{ std::random_device{}() };
		void* m_prev_cl{};
		int m_prev_tick{ -1 };
	};

} // namespace features::misc
