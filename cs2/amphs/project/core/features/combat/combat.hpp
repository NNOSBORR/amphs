#pragma once

#include <core/systems/systems.hpp>

namespace features::combat {

	class shared
	{
	public:
		class lagcomp
		{
		public:
			// Teto de records por alvo que o backtrack enxerga (get_valid_records).
			static constexpr auto k_max_records{ 16 };

			struct record
			{
				std::uintptr_t pawn{};
				std::uintptr_t game_scene_node{};
				std::uintptr_t bone_cache{};
				int bone_count{};
				int buffer_bone_count{};

				systems::bones::data bones[ 128 ]{};
				systems::bones::data bones_backup[ 128 ]{};

				math::vector3 origin{};
				math::vector3 rotation{};
				// m_angEyeAngles no momento do record (HvH: detectar jitter/flip
				// entre ticks vizinhos; o servidor restaura a pose exata do tick).
				float eye_pitch{};
				float eye_yaw{};

				float simulation_time{};
				int tick{};
				bool valid{};
				bool was_valid{};
				bool is_applied{};
				bool extrapolated{};
				// Onshot (reverie): a arma do alvo disparou entre o record anterior
				// e este. HvH: no tick do tiro o AA solta e a cabeca aparece.
				float shot_time{ -1.0f };
				bool shooting{};
				// Pose ATUAL de um alvo cujo m_flSimulationTime parou (bot_stop,
				// alvo sem comandos): o servidor so grava record quando o simtime
				// muda e poda os mais velhos que sv_maxunlag, entao ele NAO tem
				// historico desse alvo e atira na pose atual (sem rewind).
				bool current_pose{};
				// Render tick/fracao do frame input ring no frame da captura: o
				// tempo que o engine estava interpolando quando a pose (abs origin
				// do scene node) foi lida. Carimbar isso faz o servidor restaurar
				// render - (L+1) interpolando os records dele com a mesma fracao,
				// ou seja, a pose que o cliente desenhava (render_stamp_for).
				int render_tick{};
				float render_frac{};
				bool has_render{};

				// at_current_time: avalia o esqueleto no relogio atual (pose viva),
				// nao no simulation_time (que pode estar parado ha segundos).
				bool setup( std::uintptr_t pawn, bool at_current_time = false );
				[[nodiscard]] bool is_valid( ) const;

				void apply( );
				void restore( );
				[[nodiscard]] bool matches_bone_buffer( ) const;
			};

			struct visual_record
			{
				math::vector3 origin{};
				std::array<systems::bones::data, 27> bones{};
			};

			struct chams_record
			{
				math::vector3 origin{};
				std::array<systems::bones::data, 128> bones{};
				int bone_count{};
			};

			struct extrapolation_data
			{
				math::vector3 origin{};
				math::vector3 velocity{};
				math::vector3 obb_mins{};
				math::vector3 obb_maxs{};
				std::uint32_t flags{};
				float sim_time{};
				float direction{};
			};

			void run( );

			[[nodiscard]] record* get_oldest_was_valid( std::uintptr_t pawn );
			// max_ticks: so records ate N ticks atras do mais novo (janela do trigger); padrao = todos
			[[nodiscard]] std::optional<visual_record> get_oldest_was_valid_visual( std::uintptr_t pawn, int max_ticks = 0x7fffffff ) const;
			[[nodiscard]] std::vector<chams_record> get_chams_records( std::uintptr_t pawn, int count ) const;
			[[nodiscard]] std::vector<record*> get_valid_records( std::uintptr_t pawn );
			[[nodiscard]] std::array<systems::bones::data, 27> get_skeleton( const record& record ) const;

			[[nodiscard]] std::optional<record> extrapolate( std::uintptr_t pawn );
			// extrapolate() guardado ate o proximo run(): ponteiro estavel para
			// quem trabalha com record* (legit). nullptr = nada a prever.
			[[nodiscard]] record* predicted( std::uintptr_t pawn );

			// Janela de rewind do servidor no relogio dos records (RE 2026-10-08,
			// ida_work/cs2_20261008/shot_lagcomp_re.md): o servidor prende o
			// render tick em [now - sv_maxunlag, now] e SO DEPOIS volta
			// (L + 1) ticks (L = lerp do atirador em ticks). Um record e valido
			// se simulation_time >= floor(). `now` = tick do servidor que roda o
			// nosso comando (~ player tick do frame input ring), sem somar ping.
			struct unlag_window
			{
				float current_time{};   // `now` em segundos (tick do servidor do comando)
				float budget{};         // historico restauravel em segundos (ja com L+1 e folga)
				int now_tick{};
				int lerp_ticks{ 1 };    // L (round(lerp*64), igual ao servidor)
				float max_unlag{};      // segundos (min de sv_maxunlag / sv_maxunlag_player)
				float latency{};        // so diagnostico (net channel)
				bool from_ring{};       // now_tick veio do frame input ring (senao tickbase/curtime)
				[[nodiscard]] float floor( ) const { return current_time - budget; }
				// Primeiro tick de record que o servidor ainda restaura.
				[[nodiscard]] int floor_tick( ) const { return static_cast< int >( std::ceil( this->floor( ) / cstypes::tick_interval - 0.001f ) ); }
				// Record mais novo cujo render (tick + L + 1) ainda cabe em `now`,
				// com 1 tick de folga (o player tick pode estar 1 a frente do tick
				// do servidor: ele prende o player tick em [srv-3, srv+1]).
				[[nodiscard]] int ceil_tick( ) const { return now_tick - lerp_ticks - 2; }
			};
			[[nodiscard]] static std::optional<unlag_window> window( );

			// Carimbo do tiro para um record: render tick/fracao do ring na
			// captura (from_ring) quando render - (L+1) cai em [tick-2, tick+0.5];
			// senao (extrapolado, pose atual, ring fora) volta a tick + L + 1, 0.
			struct render_stamp
			{
				int tick{};
				float frac{};
				bool from_ring{};
			};
			[[nodiscard]] static render_stamp render_stamp_for( const record& rec );
			// Tick (fracionario) que o servidor restaura para este record com o
			// carimbo acima: render + frac - (L+1) do ring, senao o tick do simtime.
			// Validade e extrapolacao medem a partir daqui, nao do simtime (log HvH
			// 10-21: a pose desenhada fica ~2 ticks atras do simtime com ping 90).
			[[nodiscard]] static float restore_ticks( const record& rec, int lerp_ticks );

			// Ultimo tick de servidor recebido (net client). 0 = desconhecido.
			[[nodiscard]] static int server_tick( );

			// Calibracao do relogio: amostra (tick previsto - tick do snapshot) a
			// cada snapshot novo (chamado no run, stage 6) e devolve a folga do
			// piso da janela em ticks (0,5..2; 2 sem amostra suficiente).
			static void sample_clock( int now_tick );
			[[nodiscard]] static float clock_margin( );
			struct clock_stats
			{
				float mean{};   // tick previsto - tick do snapshot (ping + fila), ticks
				float dev{};    // desvio medio de `mean` (ticks); -1 = calibrando
				float margin{}; // folga em uso (ticks)
			};
			[[nodiscard]] static clock_stats clock( );
			// O servidor so tem historico de um alvo se o simtime dele andou
			// dentro de sv_maxunlag (RecordDataIntoTrack 0x180ED28B0 grava 1
			// record por simtime NOVO e poda os velhos). Simtime parado alem
			// disso = sem track no servidor = tiro na pose atual.
			[[nodiscard]] static bool server_has_track( std::uintptr_t pawn );
			// Record da pose atual (current_pose = true) para alvo sem track.
			[[nodiscard]] std::optional<record> current( std::uintptr_t pawn ) const;

			// Teto da previsao alem do ultimo record (~375 ms): cobre ping ate
			// ~sv_maxunlag + 375 ms; acima disso o chute vira loteria.
			static constexpr int k_max_predict_ticks = 24;

		private:
			void predict_movement( extrapolation_data& data, std::uintptr_t skip_entity ) const;

			std::unordered_map<std::uintptr_t, std::deque<record>> m_records{};
			mutable std::shared_mutex m_records_mtx{};
			std::unordered_map<std::uintptr_t, record> m_predicted{};
			// Pose atual dos alvos sem track no servidor (simtime parado),
			// recapturada no run( ) (stage 6, mesmo thread dos records).
			std::unordered_map<std::uintptr_t, record> m_current{};
		};

		class penetration
		{
		public:
			struct weapon_data
			{
				float damage;
				float penetration;
				float range_modifier;
				float range;
				float armor_ratio;
				float headshot_multiplier;
			};

			struct damage_scales
			{
				float ct_head;
				float t_head;
				float ct_body;
				float t_body;
			};

			struct run_context
			{
				std::uintptr_t target_pawn{};
				int target_armor{};
				int target_team{};
				bool has_helmet{};
				damage_scales scales{};
				float armor_ratio{};
				float headshot_multiplier{};
				systems::hitboxes::set hitboxes{};
				lagcomp::record* record{};
				// mp_damage_headshot_only: so cabeca da dano.
				bool head_only{};
			};

			struct result
			{
				float damage{};
				int hitbox{ -1 };
				int hitgroup{ -1 };
				bool penetrated{};
				// paredes atravessadas ate o alvo (penetration limit do legit)
				int walls{};
			};

			void prepare( std::uintptr_t weapon_vdata, std::uintptr_t weapon );

			[[nodiscard]] run_context prepare_target( std::uintptr_t target_pawn, lagcomp::record* record ) const;
			[[nodiscard]] bool run( const math::vector3& start, const math::vector3& end, const run_context& ctx, std::uintptr_t local_pawn, int local_team, result& out ) const;

		private:
			void scale_damage( int hitgroup, int armor, bool has_helmet, int team, float armor_ratio, float headshot_multiplier, const damage_scales& scales, float& damage ) const;
			weapon_data m_weapon_data{};
		};

		class shoot_history
		{
		public:
			struct ring_entry
			{
				int tick{};
				float fraction{};
				math::vector3 position{};
			};

			void snapshot( std::uintptr_t local_pawn, std::uintptr_t weapon_services );
			[[nodiscard]] int client_tick( ) const { return this->m_client_tick; }
			[[nodiscard]] int server_tick( ) const { return this->m_server_tick; }
			[[nodiscard]] int count( ) const { return this->m_count; }
			[[nodiscard]] int oldest_tick( ) const { return this->m_count > 0 ? this->m_entries[ 0 ].tick : -1; }
			[[nodiscard]] int newest_tick( ) const { return this->m_count > 0 ? this->m_entries[ this->m_count - 1 ].tick : -1; }

		private:
			ring_entry m_entries[ 32 ]{};
			int m_count{};
			int m_client_tick{};
			int m_server_tick{};
		};

		struct context
		{
			std::uintptr_t weapon{};
			std::uintptr_t weapon_services{};
			std::uintptr_t weapon_vdata{};
			std::uint32_t weapon_type{};
			std::uint16_t item_def_idx{};
			int num_bullets{};
			float recoil_index{};
			int current_tick{};
			int ticks_since_land{};
			float current_time{};
			float weapon_max_speed{};
			float range{};
			bool is_scoped{};
			bool valid{};

			float inaccuracy{};
			float spread{};
		};

		void update( );
		void invalidate_if_needed( );

		[[nodiscard]] context& ctx( ) { return this->m_ctx; }
		[[nodiscard]] penetration& pen( ) { return this->m_pen; }
		[[nodiscard]] lagcomp& lc( ) { return this->m_lc; }
		[[nodiscard]] shoot_history& sh( ) { return this->m_sh; }

		[[nodiscard]] bool autowalling( ) const { return this->m_autowalling.get( ); }
		[[nodiscard]] lagcomp::record* current_autowall_record( ) const { return this->m_current_autowall_record.get( ); }

		[[nodiscard]] int& last_shoot_tick( ) { return this->m_last_shoot_tick; }

		[[nodiscard]] std::uint32_t get_spread_seed( const math::vector3& angles, int tick ) const;
		[[nodiscard]] math::vector2 calculate_spread( int seed, float accuracy, float spread, float recoil_index, int item_def_idx, int num_bullets ) const;
		// todos os projeteis (escopeta): escreve ate max_out, devolve quantos
		int calculate_spread_pellets( int seed, float accuracy, float spread, float recoil_index, int item_def_idx, int num_bullets, math::vector2* out, int max_out ) const;
		[[nodiscard]] math::vector3 get_aim_punch( std::uintptr_t local_pawn ) const;
		[[nodiscard]] float calculate_hitchance( const math::vector3& shoot_position, const math::vector3& aim_angle, const systems::hitboxes::entry& hitbox, const systems::bones::data& bone, float inaccuracy, float spread, int samples = 256 ) const;
		// Conta como acerto qualquer hitbox do mesmo grupo de dano do
		// alvo (mirou no estomago e a bala pegou peito/pelvis = acertou). Cabeca
		// e membros continuam exigindo a propria hitbox.
		// required > 0: para assim que nem acertando todas as amostras restantes
		// chega la e devolve esse teto (< required). Quem passa sai exato.
		[[nodiscard]] float calculate_hitchance_group( const math::vector3& shoot_position, const math::vector3& aim_angle, const lagcomp::record& record, const systems::hitboxes::set& hitboxes, int aimed_hitbox, float inaccuracy, float spread, int samples = 256, float required = -1.0f ) const;
		// Tronco: outra hitbox do tronco conta se o dano dela >= o da mirada.
		[[nodiscard]] static bool hitbox_accepts( int aimed, int index );
		[[nodiscard]] math::vector3 get_shoot_position( ) const;
		[[nodiscard]] math::vector3 get_interpolated_shoot_position( std::uintptr_t local_pawn, bool newest = false ) const;
		[[nodiscard]] float get_spread( ) const;
		[[nodiscard]] float get_inaccuracy( bool update_accuracy_penalty ) const;
		[[nodiscard]] float get_inaccuracy_at_velocity( std::uintptr_t local_pawn, const math::vector3& velocity ) const;
		// GetInaccuracy com velocidade E chao trocados (m_hGroundEntity = -1 no ar).
		[[nodiscard]] float get_inaccuracy_at_state( std::uintptr_t local_pawn, const math::vector3& velocity, bool on_ground ) const;

		// Inaccuracy que o SERVIDOR vai usar no tiro deste comando (RE
		// 2026-10-08: OnPawnProcessCommand 0x180C741B0 roda DoMovement e so
		// DEPOIS o PostThink -> CSBaseGunFire 0x1809F1FE0 -> GetInaccuracy).
		// Ou seja: estado POS-movimento do proprio tick (pulo deste tick ja
		// conta). `deterministic` = da para reproduzir exato (no chao, sem
		// pular, devagar) -> no spread pode confiar.
		struct shot_inaccuracy
		{
			float value{};          // max( pre, pos ) — usar no hitchance
			float pre{};            // estado atual (fim do tick anterior)
			float post{};           // estimativa pos-movimento
			bool jump{};            // este comando pula (chao -> ar)
			bool on_ground_post{};
			bool deterministic{};
			// Pouso neste tick ou no proximo (2026-10-21): o servidor pode rodar
			// o tiro com a inaccuracy de chao em vez da de ar (0,6 x 0,2 com
			// deagle). No spread / refine dependem do valor exato -> o log local
			// tinha sdev 5-30 graus so nesses ticks (no chao sdev 0,00-0,03).
			bool unstable{};
		};
		[[nodiscard]] shot_inaccuracy predict_shot_inaccuracy( systems::input::usercmd* cmd, std::uintptr_t local_pawn ) const;
		[[nodiscard]] bool can_shoot( systems::input::usercmd* cmd, std::uintptr_t local_controller, bool check_next_attack = true ) const;
		[[nodiscard]] bool is_max_accuracy( float inaccuracy ) const;

		bool ray_vs_capsule( const math::vector3& ray_origin, const math::vector3& ray_dir, const math::vector3& capsule_a, const math::vector3& capsule_b, float radius, float& out_fraction ) const;

	private:
		// Seeds de spread do engine, cacheados por worker (tls). Devolve a
		// tabela e quantas entradas dela valem para `samples`.
		[[nodiscard]] const math::vector2* spread_table( float inaccuracy, float spread, int samples, int& out_cached ) const;

		context m_ctx{};
		penetration m_pen{};
		lagcomp m_lc{};
		shoot_history m_sh{};

		// Parallel scan workers must not overwrite each other's trace record.
		// tls_var em vez de thread_local: TLS estatico quebra em manual map
		// (ver utilities/tls.hpp).
		inline static utilities::tls_var< bool > m_autowalling{};
		inline static utilities::tls_var< lagcomp::record* > m_current_autowall_record{};

		int m_last_shoot_tick{};
	};

	class misc
	{
	private:
		class autostop
		{
		public:
			void on_create_move( systems::input::usercmd* cmd );

		private:
			[[nodiscard]] float get_effective_accel_base( std::uintptr_t local_pawn, std::uintptr_t movement_services, std::uint32_t flags, float max_weapon_speed ) const;
		};

		autostop m_autostop{};

	public:
		[[nodiscard]] autostop& autostop( ) { return this->m_autostop; }
	};

	class legit
	{
	public:
		void on_create_move( systems::input::usercmd* cmd );
		void on_render( xdraw::draw_list& draw_list );
		void invalidate_if_needed( );

		[[nodiscard]] bool has_target( ) const noexcept { return this->m_target.has_target( ); }
		// Janela (ticks) do skeleton do backtrack do trigger pro overlay do ESP:
		// 0 = nao desenha (trigger backtrack ou o checkbox skeleton desligados no
		// grupo da arma atual). Publicado no create_move, lido na thread de render.
		[[nodiscard]] int trigger_backtrack_visual_ticks( ) const noexcept { return this->m_trigger_bt_visual_ticks.load( std::memory_order_relaxed ); }
		// trigger auto stop: setado no create_move do legit e consumido pelo
		// autostop no comando SEGUINTE (autostop roda antes do legit)
		[[nodiscard]] bool should_stop( ) const noexcept { return this->m_should_stop; }

	private:
		struct scan_point
		{
			math::vector3 position{};
			float damage{};
			float fov{};
			int hitgroup{};
			std::size_t cfg_index{};
			int bone_index{};
			systems::hitboxes::entry hitbox{};
			bool visible{};
			bool is_center{};
			bool valid{};
		};

		struct target_result
		{
			std::uintptr_t pawn{};
			scan_point best_point{};
			math::vector3 aim_angle{};
			float hitchance{};
			float score{};
			float fov{};
			int health{};
			shared::lagcomp::record* record{};

			[[nodiscard]] bool has_target( ) const noexcept { return this->best_point.valid; }
		};

		[[nodiscard]] target_result find_target( const math::vector3& shoot_position, const math::vector3& view_angles, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local ) const;
		[[nodiscard]] scan_point scan_player( std::uintptr_t pawn, shared::lagcomp::record* record, const math::vector3& shoot_position, const math::vector3& view_angles, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local, int health ) const;
		[[nodiscard]] static std::array<shared::lagcomp::record*, 3> select_records( const std::vector<shared::lagcomp::record*>& records, const settings::combat::legitbot::weapon_group& config );
		// Backtrack do trigger (janela em ms + "stop after N shots"); separado do do aim.
		[[nodiscard]] static int trigger_backtrack_ticks( const settings::combat::legitbot::weapon_group& config );
		[[nodiscard]] static std::array<shared::lagcomp::record*, 3> select_trigger_records( const std::vector<shared::lagcomp::record*>& records, const settings::combat::legitbot::weapon_group& config, bool stop_backtrack );
		[[nodiscard]] bool trigger_backtrack_stopped( std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config, float now ) const;
		void stamp_record( systems::input::usercmd* cmd, shared::lagcomp::record* record ) const;
		// Backtrack do tiro do proprio jogador: record (de qualquer inimigo, na
		// janela do backtrack) que o raio da bala (view + punch) atravessa
		// primeiro. Independe do aimbot/FOV; nullptr = raio nao pega ninguem.
		[[nodiscard]] shared::lagcomp::record* crosshair_record( const math::vector3& shoot_position, const math::vector3& bullet_angles, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local ) const;

		void apply_aimbot( systems::input::usercmd* cmd, const target_result& tgt, const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local, float assist = 1.0f );
		// fire = false so planeja (delays/filtros correm, nada e carimbado);
		// retorno = o trigger atiraria neste comando
		bool apply_triggerbot( systems::input::usercmd* cmd, const math::vector3& shoot_position, const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local, bool fire = true );
		// R8: o tiro so sai com o gatilho puxado ~0,2 s; engatilha com inimigo
		// perto da mira e so atira no tick em que o cao fica pronto
		void revolver_trigger( systems::input::usercmd* cmd, int cock_ticks, const math::vector3& shoot_position, const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local );
		// segura o IN_ATTACK do tiro anterior (hold + burst); true = ainda segurando
		bool hold_trigger( systems::input::usercmd* cmd, const settings::combat::legitbot::weapon_group& config );
		// "visivel desde" por pawn para o trigger visible delay
		void update_trigger_visibility( const math::vector3& shoot_position, const math::vector3& predicted_position, const math::vector3& view_angles, const systems::local::snapshot& local );
		[[nodiscard]] float trigger_visible_for( std::uintptr_t pawn ) const;
		// inimigo visivel (ou visivel daqui a poucos ticks pela predicao) a ate
		// max_fov graus da mira: dispara auto stop / auto scope antes do alvo
		// cair exatamente no crosshair
		[[nodiscard]] bool trigger_enemy_near( float max_fov ) const;
		// inimigo (visivel ou nao) a ate max_fov graus da mira: R8 engatilha p/ wallbang
		// wall_damage >= 0: so conta se a bala atravessa ate o peito com esse
		// dano (limitado pela vida) - nao freia/engatilha atras de parede grossa
		[[nodiscard]] bool enemy_near_through_walls( const math::vector3& shoot_position, const math::vector3& view_angles, float max_fov, const systems::local::snapshot& local, float wall_damage = -1.0f ) const;
		// dano minimo do wallbang do trigger (override ou min damage do autowall do trigger)
		[[nodiscard]] static float trigger_wall_damage( const settings::combat::legitbot::weapon_group& config );
		void trigger_press_scope( systems::input::usercmd* cmd );
		void trigger_accuracy_duck( const settings::combat::legitbot::weapon_group& config );
		void trigger_debug( int reason, float a = 0.0f, float b = 0.0f );
		// log do aimbot (amphs_init.log), 1x/s por motivo; const p/ scan_player
		void aim_debug( int reason, float a = 0.0f, float b = 0.0f, float c = 0.0f ) const;
		// 0..1: inaccuracy atual vs a de parado em pe do modo de tiro atual
		[[nodiscard]] static float weapon_accuracy( float inaccuracy );
		void apply_rcs( math::vector3& aim_angle, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, const systems::local::snapshot& local );

		void update_standalone_rcs( const math::vector3& view_angles, const math::vector3& aim_punch, const settings::combat::legitbot::weapon_group& config, bool apply, const systems::local::snapshot& local );
		[[nodiscard]] float compute_rcs_factor( int rand_min, int rand_max ) const;

		void draw_fov( xdraw::draw_list& draw_list, const math::vector3& view_angles, const math::vector3& aim_punch, float fov_degrees, const config::col& color, bool rcs_active ) const;
		// visualize hitboxes: mancha de calor nas capsulas das hitboxes marcadas
		void draw_hitbox_heat( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const;
		void draw_pawn_heat( xdraw::draw_list& draw_list, xdraw::draw_list& glow, std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config, float intensity ) const;

		[[nodiscard]] static int hitgroup_to_cfg( int hitgroup );

		// humanizacao
		[[nodiscard]] bool is_flashed( const systems::local::snapshot& local ) const;
		void collect_smokes( );
		[[nodiscard]] bool line_through_smoke( const math::vector3& from, const math::vector3& to ) const;
		void update_mouse_override( const math::vector3& view_angles, const settings::combat::legitbot::weapon_group& config );
		// flick guard do trigger: graus/tick que o MOUSE DO USUARIO girou neste
		// tick (o delta que o nosso aimbot injetou e descontado); -1 = sem amostra
		void update_flick_speed( const math::vector3& view_angles );
		// activation assisted: cos entre a ultima direcao do mouse do usuario e
		// o alvo (0..1); -1 = mouse parado ha mais de 1 s
		[[nodiscard]] float assist_factor( const math::vector3& view_angles, const math::vector3& aim_angle ) const;

		// filtros da neverwin (RE 10-29)
		// randomize do legit: +-10% (low) / +-25% (high) no valor, 0 = intacto
		[[nodiscard]] float randomize( float value ) const;
		// cegueira 0..1 (m_flFlashScreenshotAlpha; fallback no is_flashed)
		[[nodiscard]] float flash_amount( const systems::local::snapshot& local ) const;
		// densidade 0..1 da smoke mais densa no segmento (crescimento/fade pela idade)
		[[nodiscard]] float smoke_density( const math::vector3& from, const math::vector3& to ) const;
		// min damage do autowall do aim: 0 auto, 1..100, 101..130 HP+N, 131 sync (trigger)
		[[nodiscard]] float aim_min_damage( const settings::combat::legitbot::weapon_group& config, int health ) const;
		// reaction time: marca o pawn como visto agora e diz se ainda falta tempo
		[[nodiscard]] bool reaction_blocks( std::uintptr_t pawn, int reaction_ms ) const;
		[[nodiscard]] float seen_for( std::uintptr_t pawn ) const;
		[[nodiscard]] float seen_jitter( std::uintptr_t pawn ) const;
		// fov do aim em graus ou em unidades (distancia do ponto ao raio da mira)
		[[nodiscard]] bool in_fov( const math::vector3& eye, const math::vector3& view_angles, const math::vector3& point, float angle_fov, const settings::combat::legitbot::weapon_group& config ) const;
		[[nodiscard]] static float ray_distance( const math::vector3& eye, const math::vector3& view_angles, const math::vector3& point );
		// visualize da neverwin
		void draw_fov_world( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const;
		void draw_target_marker( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const;
		void draw_recoil_trails( xdraw::draw_list& draw_list, const settings::combat::legitbot::weapon_group& config ) const;
		void draw_pawn_points( xdraw::draw_list& draw_list, xdraw::draw_list& glow, std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config, float intensity ) const;
		// inimigo mais perto da mira (peito) p/ o visualize; 0 = nenhum
		// eye != nullptr: so inimigo VISIVEL desse olho (trace; so na thread do jogo)
		[[nodiscard]] std::uintptr_t vis_closest_enemy( const settings::combat::legitbot::weapon_group& config, bool limit_fov, math::vector3* chest = nullptr, const math::vector3* eye = nullptr ) const;
		void apply_automatic_weapons( systems::input::usercmd* cmd, const systems::local::snapshot& local );
		// SmoothDamp do punch (dampening do rcs); damp_ms < 0 devolve o punch cru
		math::vector3 damp_punch( const math::vector3& punch, int damp_ms, math::vector3& pos, math::vector3& vel ) const;
		[[nodiscard]] bool switch_delay_blocks( std::uintptr_t pawn, const settings::combat::legitbot::weapon_group& config );

		using hclock = std::chrono::steady_clock;

		static constexpr auto k_max_smokes{ 16 };
		std::array<math::vector3, k_max_smokes> m_smokes{};
		std::array<float, k_max_smokes> m_smoke_age{};
		int m_smoke_count{};
		// densidade acima disso corta (smoke threshold; 0 = qualquer smoke)
		float m_smoke_limit{};

		math::vector3 m_mo_prev_view{};
		float m_mo_prev_pending_x{};
		float m_mo_prev_pending_y{};
		bool m_mo_have_prev{};
		int m_mo_prev_tick{};
		hclock::time_point m_mo_until{};

		math::vector3 m_flick_prev_view{};
		float m_flick_prev_pending_x{};
		float m_flick_prev_pending_y{};
		int m_flick_prev_tick{};
		bool m_flick_have_prev{};
		float m_flick_speed{ -1.0f };

		// assisted: direcao unitaria (pitch, yaw) do ultimo movimento do mouse do usuario
		float m_assist_dir_x{};
		float m_assist_dir_y{};
		hclock::time_point m_assist_dir_time{};

		// reaction time / quick stop: quando cada inimigo virou alvo valido
		struct seen_entry
		{
			std::uintptr_t pawn{};
			float first{};
			float last{};
			// randomize sorteado 1x por aparicao (reaction/quick stop): sortear
			// todo tick fazia o atraso cair sempre no minimo da faixa
			float jitter{ 1.0f };
		};
		mutable std::array<seen_entry, 64> m_seen{};
		mutable std::uintptr_t m_quick_stop_pawn{};
		mutable float m_quick_stop_fov{};

		// automatic weapons: ultimo aperto sintetico (curtime), -1 = solto
		float m_auto_last_press{ -1.0f };
		// o aperto sintetico ainda esta segurado: precisa de 1 tick solto antes do
		// proximo (semi-auto so atira de novo com o gatilho solto)
		bool m_auto_held{};

		// rcs: estado do SmoothDamp e do randomize por spray (aim e standalone)
		math::vector3 m_rcs_damp_pos{};
		math::vector3 m_rcs_damp_vel{};
		math::vector2 m_rcs_rand{ 1.0f, 1.0f };
		math::vector3 m_srcs_damp_pos{};
		math::vector3 m_srcs_damp_vel{};
		math::vector2 m_srcs_rand{ 1.0f, 1.0f };

		std::uintptr_t m_last_aim_pawn{};
		std::uintptr_t m_switch_pending_pawn{};
		hclock::time_point m_switch_start{};
		float m_switch_jitter{ 1.0f };
		hclock::time_point m_last_aim_time{};
		float m_curve_side{ 1.0f };

		target_result m_target{};
		math::vector3 m_old_punch{};
		mutable float m_last_significant_punch_time{};

		float m_remainder_x{};
		float m_remainder_y{};

		float m_trigger_delay_start{};
		float m_trigger_release_time{};
		std::uintptr_t m_trigger_pending_pawn{};

		bool m_should_stop{};
		// auto scope: hora do ultimo IN_ATTACK2 e borda de soltura pendente
		float m_trigger_scope_time{};
		bool m_trigger_scope_pressed{};
		float m_trigger_last_found{};
		// inaccuracy prevista do tiro deste comando (seed usa .post e so confia
		// cega no seed com .deterministic; fora dele exige folga de inaccuracy)
		shared::shot_inaccuracy m_trigger_shot{};
		// a previsao da inaccuracy chuta de verdade (ar / pulo / andando rapido)
		bool m_trigger_shot_unpredictable{};
		// no ar: inaccuracy do tiro tirada de 1 tick do movimento do proprio
		// jogo (simulate_chain) em vez do modelo de gravidade
		bool m_trigger_shot_simulated{};
		// R8: ticks seguidos com o gatilho puxado pelo trigger (0 = solto)
		int m_trigger_cock_ticks{};
		// m_nPostponeFireReadyTicks lido no topo do comando (0 = sem campo/arma)
		int m_trigger_r8_ready_tick{};
		// backtrack do trigger: tiros seguidos no mesmo alvo (stop after N shots)
		std::uintptr_t m_trigger_bt_pawn{};
		int m_trigger_bt_shots{};
		float m_trigger_bt_last_shot{};
		std::atomic<int> m_trigger_bt_visual_ticks{};
		// m_iClip1 agora e no inicio do ciclo de engatilhar: caiu = a bala saiu
		int m_trigger_r8_clip{ -1 };
		int m_trigger_r8_clip_start{ -1 };
		// accuracy crouch: pedido do comando atual, agachado por nos no anterior
		// e ate quando manter depois do tiro (soltar no tick do tiro faria o
		// UpdateAccuracyPenalty do servidor subir a penalidade p/ o piso de pe)
		bool m_trigger_duck_want{};
		bool m_trigger_duck_held{};
		float m_trigger_duck_until{};
		// log do trigger (amphs_init.log): cada motivo no maximo 1x por segundo
		std::array<float, 16> m_trigger_debug_time{};
		mutable std::array<float, 8> m_aim_debug_time{};

		// visible delay / auto stop / auto scope: tabela fixa (sem alocacao por
		// frame), uma entrada por inimigo visivel agora OU pela predicao; some
		// quando nenhum dos dois vale ou ele morre
		struct visibility_entry
		{
			std::uintptr_t pawn{};
			float since{ -1.0f }; // < 0: ainda nao visivel agora (so pela predicao)
			float fov{ 180.0f };  // menor distancia (graus) de um osso visivel ate a mira
		};
		static constexpr auto k_max_visibility{ 64 };
		std::array<visibility_entry, k_max_visibility> m_visibility{};
		int m_visibility_tick{};

		math::vector3 m_cached_view_angles{};
		math::vector3 m_cached_aim_punch{};

		// alvo do aim publicado no create_move pro visualize hitboxes (render)
		mutable std::mutex m_vis_mutex{};
		std::uintptr_t m_vis_pawn{};
		math::vector3 m_vis_point{};
		// centro do circulo do visualize fov: alvo/inimigo VISIVEL (trace no
		// create_move); zero = nenhum, o render nao desenha no player
		math::vector3 m_vis_fov_center{};

		// visualize (neverwin), tudo sob m_vis_mutex: ultima vez que cada inimigo foi
		// alvo valido, alvo novo travado (marcador de 1 s) e os tiros do spray
		struct vis_seen
		{
			std::uintptr_t pawn{};
			hclock::time_point last{};
		};
		std::array<vis_seen, 64> m_vis_seen{};
		std::uintptr_t m_vis_lock_pawn{};
		hclock::time_point m_vis_lock_time{};
		struct recoil_mark
		{
			math::vector3 original{};    // inicio do spray + punch (sem compensar)
			math::vector3 compensated{}; // view + punch (para onde a bala foi)
			hclock::time_point time{};
			int shot{};
		};
		std::array<recoil_mark, 64> m_vis_recoil{};
		int m_vis_recoil_next{};
		int m_recoil_prev_shots{};
		math::vector3 m_recoil_spray_start{};
		// raio do circulo de fov suavizado na thread de render; alpha/ultimo ponto =
		// fade de entrada/saida quando o alvo aparece/some
		mutable float m_vis_fov_radius{ -1.0f };
		mutable float m_vis_fov_alpha{};
		mutable math::vector3 m_vis_fov_last{};
		mutable hclock::time_point m_vis_fov_time{};
	};

	// Diag (servidor local): posicao de um osso e origem no pawn do SERVIDOR
	// (mesmo indice de entidade). false = sem listen server / schema / osso.
	[[nodiscard]] bool debug_server_bone( std::uint32_t client_pawn_handle, int bone, math::vector3& out_bone, math::vector3& out_origin );

} // namespace features::combat
