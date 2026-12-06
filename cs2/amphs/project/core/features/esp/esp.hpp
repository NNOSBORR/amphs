#pragma once
#include "ammo_bar.hpp"
#include "player_flags.hpp"
#include "readiness_bar.hpp"
#include "item_tags.hpp"
#include "esp_layout.hpp"
#include <utilities/steam/avatar_cache.hpp>
#include "fire_contour.hpp"
#include "sound_esp.hpp"
#include "footprints.hpp"

namespace features::esp {

	namespace player {

		class sound
		{
		public:
			void install_hook();
			void shutdown_hook();
			void on_native_step(std::uintptr_t pawn, sound_detail::point position);
			void update();
			void on_footstep(std::uintptr_t event);
			void on_death(std::uintptr_t event);
			void on_render(xdraw::draw_list& draw_list);
			void clear();
			// Botao "test" do menu (thread do Present): so pede; o update() le a
			// posicao de quem a camera segue na thread do jogo e solta uma aterrissagem.
			void preview() { m_preview.store(true,std::memory_order_release); }
		private:
			std::mutex m_mutex{};
			sound_detail::history m_history{};
			sound_detail::motion_steps m_motion{};
			sound_detail::jump_tracker m_jumps{}; // jump / land (sob m_mutex, como m_motion)
			std::vector<sound_detail::mark> m_pending{};
			std::atomic_bool m_preview{};
			std::uint32_t m_seed{}; // so update()
			std::atomic_uint m_native_steps{}, m_event_steps{}, m_accepted_steps{}, m_floor_fallbacks{};
			std::atomic_uint m_queued_events{}, m_invalid_events{}, m_filtered_steps{}, m_expired_steps{}, m_rendered_steps{};
			std::atomic_uint m_motion_steps{}, m_enemy_samples{};
			sound_detail::clock::time_point m_log_time{};
		};

		// Pegadas dos inimigos no chao (ver footprints.hpp).
		class footprints
		{
		public:
			void update();
			void on_death(std::uintptr_t event);
			void on_render(xdraw::draw_list& draw_list);
			void clear();
		private:
			std::mutex m_mutex{};
			footprint_detail::tracker m_tracker{};
		};

		class chams
		{
		public:
			bool on_generate_primitives( std::uintptr_t owner_entity, std::uint32_t owner_hash, std::uintptr_t scene_object, std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_view );
			void on_sort_primitives( std::uintptr_t entries, std::uint32_t count );
			// Render through walls (chams no mapa todo): o bit 3 de scene_object+0x78
			// e' o PVS cull. O amphs ja o limpa REATIVO no generate_primitives, que
			// so roda quando o motor ja ia renderizar o pawn — pawn cortado pelo
			// PVS nunca entra la (catch-22). force_pvs_render (porte do
			// sub_1803C2230 da neverwin) roda todo frame no FSN e limpa o bit nos
			// scene objects do render component de cada pawn, inclusive nunca visto.
			// record_pvs guarda o scene object real do generate_primitives: valida
			// a navegacao do render component e serve de fallback se ela falhar.
			void record_pvs( std::uintptr_t pawn, std::uintptr_t scene_object );
			void force_pvs_render( );
			void clear_pvs( );
            void clear_viewmodel_state();
			// Movement Record ghost scene object: only the chosen chams layer, never its base pass.
			void draw_ghost( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, settings::esp::cham_ids material )
			{
				this->apply_layer( primitive_buffer, original_fn, a1, scene_object, scene_view, color, material );
			}

			// Liga o chams no modelo do preview do menu (aba Visuals). subtab 0 =
			// enemies, 1 = allies, -1 = desligado. O menu chama isto todo frame
			// enquanto o painel esta na tela.
			//
			// Existe porque o preview e um C_CSGO_PreviewPlayer, que nao passa pelo
			// caminho normal de jogador — e porque o CS2 usa a MESMA classe no
			// personagem do menu principal dele. Pintar aquele apareceria na tela,
			// por isso o ramo tambem casa por ponteiro.
			static void set_preview_subtab( int subtab );
			// Editor de presets (visuals > materials): -1 = desligado; senao o id
			// (visivel) do preset que o modelo do preview mostra, com o lado
			// "invisible" usando o gemeo ignorez. k_preview_plain = aba aberta sem
			// preset: modelo original nos dois lados. Nao pode ser -1: o painel
			// duplo so publica depois que o chams "pega" o modelo compartilhado
			// (comparison_scene_object), e com -1 ninguem pegava — o preview ficava
			// reconstruindo a cada 8 s ate o usuario passar pela aba Players.
			static constexpr int k_preview_plain{ -2 };
			static void set_preview_material( int cham_id, std::uint32_t rgba = 0xFFFFFFFFu );

			class backtrack
			{
			public:
				void update( );
				void shutdown( );

				[[nodiscard]] bool is_active( std::uintptr_t scene_object ) const;

				struct object {
					std::uintptr_t scene_object {};
					std::uintptr_t pawn {};
					bool active {};
					float spawn_time {};

					// `origin` places the object (and its culling bounds) elsewhere than the pawn.
					void create (std::uintptr_t pawn, const math::vector3* origin = nullptr);
					void destroy ();
					void setup_bones (systems::bones::data* bones, int count) const;
				};
				[[nodiscard]] const std::vector<object>* get_objects( std::uintptr_t pawn ) const;

			private:

				std::unordered_map<std::uintptr_t, std::vector<object>> m_objects{};
			};

			class onshot {
			public:
				void push (std::uintptr_t pawn);
				void update ();
				void shutdown ();

				[[nodiscard]] bool has_active (std::uintptr_t pawn) const;
				[[nodiscard]] bool is_active (std::uintptr_t scene_object) const;
				[[nodiscard]] std::uintptr_t get_scene_object (std::uintptr_t pawn) const;
				[[nodiscard]] float get_alpha (std::uintptr_t pawn) const;

			private:
				// 2026-08-05 — buffer precisa cobrir a POSE COMPLETA do modelo, nao so os
				// 27 hitboxes: modelo do player tem ~180 bones (dedos, cloth, arma). Copiar
				// so 27 deixava ~150 bones em (0,0,0) → triangulos estirando pra fora =
				// "explosao de cristal" azul. Cap 128 alinha com combat::lagcomp::record
				// (shared.cpp:392: `bone_count = min(bone_count, 128)`) — mesma origem
				// dos dados, mesmo limite.
				struct pending_entry {
					std::array<systems::bones::data, 128> bones {};
					int bone_count {};
				};

				// Scene objects must be created from the frame-stage callback, not CreateMove.
				// push() is called from the game-event dispatch,
				// update() drains from frame stage — the queues need their own lock.
				std::mutex m_pending_mtx {};
				std::unordered_map<std::uintptr_t, pending_entry> m_pending {};
				std::unordered_map<std::uintptr_t, backtrack::object> m_entries {};
			};

			[[nodiscard]] onshot& os () { return this->m_onshot; }
			[[nodiscard]] backtrack& bt( ) { return this->m_backtrack; }

			// Dissolve on death (2026-10-01): ragdolls em desintegracao. Tabela fixa
			// (k_max) pawn → instante da morte, alimentada pelo player_death (instante
			// exato, mesmo fora da tela) e, como reserva, pelo primeiro frame em que
			// o generate_primitives ve o pawn morto (ragdoll que ja estava la quando a
			// opcao ligou). Mutex: generate_primitives roda em varios workers do
			// render e o evento vem da thread do jogo. Entrada que o render nao ve ha
			// 10 s e varrida; tabela cheia recicla a morte mais antiga.
			class dissolve
			{
			public:
				static constexpr std::size_t k_max = 32;
				using clock = std::chrono::steady_clock;

				void on_death( std::uintptr_t event );
				// Progresso 0..1 (>= 1 = terminou). Registra o pawn se ainda nao estava.
				[[nodiscard]] float progress( std::uintptr_t pawn, float duration );
				// Pawn visto vivo de novo (respawn/reciclagem): proxima morte comeca do zero.
				void forget( std::uintptr_t pawn );
				void clear( );
				[[nodiscard]] bool empty( ) const { return this->m_count.load( std::memory_order_acquire ) == 0; }

			private:
				struct entry
				{
					std::uintptr_t pawn{};
					clock::time_point start{};
					clock::time_point seen{};
				};
				// sob m_mutex. add=false: so procura (varre as velhas no caminho).
				entry* find_or_add( std::uintptr_t pawn, clock::time_point now, bool add );

				std::mutex m_mutex{};
				std::array<entry, k_max> m_entries{};
				std::atomic<std::uint32_t> m_count{ 0 };
			};
			[[nodiscard]] dissolve& ds( ) { return this->m_dissolve; }

		private:
			// Dissolve: um passe com material cru (pool do systems::materials) marcado
			// draw-last com draw_order fixo, pra borda (0) sair antes do corpo (1).
			void apply_dissolve_pass( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, std::uintptr_t material, int priority );
			void apply_layer( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, settings::esp::cham_ids material_id, bool historical = false );
			void apply_overlay( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, settings::esp::cham_ids material_id, bool historical = false );
			bool apply_clone( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, systems::materials::clone_type type );


			backtrack m_backtrack{};
			onshot m_onshot {};
			dissolve m_dissolve{};

			// Render through walls: pawn -> scene object REAL (gravado no
			// generate_primitives). generate_primitives roda em workers do
			// render, force_pvs_render na main thread -> mutex.
			std::mutex m_pvs_mtx{};
			std::unordered_map<std::uintptr_t, std::uintptr_t> m_pvs_objects{};

		};

		class glow
		{
		public:
			bool on_is_glowing( std::uintptr_t owner_entity, std::uint32_t owner_hash ) const;
			bool on_get_glow_color( std::uintptr_t owner_entity, std::uint32_t owner_hash, float* color ) const;
			// Porte amphs 2026-08-05: hooks extras game-thread pra glow ficar grosso/visivel.
			// pawn_think: chama SetGlow(type,time) pra REGISTRAR nosso glowProp no manager
			// (write direto em m_iGlowType nao registra) → glow nao esmaece "do nada"
			// nem vaza pras armas. Retorna true se o pawn e nosso → detour skippa o original.
			bool on_glow_pawn_think( std::uintptr_t pawn ) const;
			// near_draw: vfunc `return !IsCameraNearEye(this)` da CPlayerPawn. Retornar
			// true = "pode desenhar sem fade" → modelo nao esmaece de perto → outline
			// nao some. Nunca pro local (fade do local protege first-person).
			bool on_near_draw( std::uintptr_t pawn ) const;
			// Uma unica vez no bootstrap: resolve SetGlow, instala 2 hooks, NOPa 6 bytes
			// do jnz do cleanup por proximidade dentro do glow builder.
			void install_extras( );
		};

		class overlay
		{
		public:
			void on_render( xdraw::draw_list& draw_list );
			void update_snapshot();
			void clear_snapshot();
			// Menu: 3 setas de exemplo na tela (mesmo desenho do jogo, sem entidade).
			void draw_oof_preview( const settings::esp::player::overlay::oof_arrow& cfg );

		private:
			// lados + colunas de texto: ver esp_layout.hpp (compartilhado com o preview)
			using draw_offsets = features::esp::layout::offsets;

			struct info
			{
				std::uintptr_t controller{};
				std::uint64_t steam_id{};
				std::uintptr_t pawn{};
				int health{};
				int team{};
				int money{};
				int armor{};
				int ping{};
				float distance{};
				bool is_other_team{};
				bool is_visible{};
				bool visibility_known{};
				bool has_helmet{};
				bool has_defuser{};
				bool is_scoped{};
				bool is_defusing{};
				bool is_flashed{};
				bool is_reloading{};
				bool is_spotted{};
				bool has_hostage{};
				bool is_grabbing_hostage{};
				// item tags (m_hMyWeapons; kit = has_defuser)
				bool has_c4{};
				bool has_taser{};
				std::uint8_t grenades[ 5 ]{};	// he, flash, smoke, fire, decoy
				// readiness bar (tracker na thread do jogo)
				bool weapon_busy{};
				float weapon_ready{ 1.0f };
				std::string name{};
				std::array<systems::bones::data, 27> bones{};
				std::array<bool, 27> bone_visible{};
				std::array<math::vector3, 27> historical_positions{};
				std::array<bool, 27> historical_visible{};
				bool historical_valid{};
				// skeleton do backtrack do trigger (legit > trigger > backtrack > skeleton)
				std::array<math::vector3, 27> trigger_bt_positions{};
				std::array<bool, 27> trigger_bt_visible{};
				bool trigger_bt_valid{};
				systems::bounds::data bounds{};
				math::vector3 origin{};

				struct
				{
					std::uintptr_t ptr{};
					std::uintptr_t vdata{};
					int ammo{-1};
					int max_ammo{};
					std::string name{};

					[[nodiscard]] bool valid( ) const { return this->ptr && this->vdata; }
				} weapon{};

				[[nodiscard]] bool valid( ) const { return this->controller && this->pawn && this->health > 0; }
			};

			void add_box( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::box& cfg );
			void add_skeleton( xdraw::draw_list& draw_list, const info& info, const settings::esp::player::overlay::skeleton& cfg, const systems::local::snapshot& local );
			void add_trigger_backtrack_skeleton( xdraw::draw_list& draw_list, const info& info, const systems::local::snapshot& local );
			void draw_skeleton_joints( xdraw::draw_list& draw_list, const std::array<math::vector3, 27>& positions, const std::array<bool, 27>& visible, float thickness, const xdraw::color& visible_color, const xdraw::color& occluded_color ) const;
			void add_health_bar( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::health_bar& cfg, draw_offsets& offsets );
			void add_ammo_bar( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::ammo_bar& cfg, draw_offsets& offsets );
			void add_readiness_bar( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::readiness_bar& cfg, draw_offsets& offsets );
			void add_item_tags( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::item_tags& cfg, draw_offsets& offsets );
			void read_inventory( info& info );
			void read_readiness( info& info );
			void add_name( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay& cfg, draw_offsets& offsets, bool warning );
			void add_weapon( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::weapon& cfg, draw_offsets& offsets );
			void add_flags( xdraw::draw_list& draw_list, const systems::bounds::data& bounds, const info& info, const settings::esp::player::overlay::info_flags& cfg, draw_offsets& offsets );
			void add_oof_arrow( xdraw::draw_list& draw_list, const info& info, const settings::esp::player::overlay::oof_arrow& cfg );
			[[nodiscard]] info get_info( const systems::entities::cached& player, const systems::local::snapshot& local );

			struct animation_data
			{
				animation::spring health{};
				ammo_bar::animation ammo{};
				player_flags::state flags{};
				item_tags::state tags{};
				readiness::fade readiness{};
				// OOF: fade in/out + direcao suavizada (render thread)
				struct { float alpha{}; float angle{}; bool tracking{}; } oof{};
				bool initialized{ false };
			};

			std::unordered_map<std::uintptr_t, animation_data> m_animations{};
			// Thread do jogo. Reveal radar grava m_bSpotted nos inimigos: enquanto
			// ligado (e no clear pass de ~1 s depois) o spotted deles nao e confiavel.
			bool m_radar_was_on{};
			std::chrono::steady_clock::time_point m_radar_quiet_until{};
			bool m_spotted_untrusted{};
			// Readiness bar: estado por controller, so a thread do jogo toca.
			std::unordered_map<std::uintptr_t, readiness::tracker> m_readiness{};
			readiness::reload_table m_reload_times{};
			steam::avatar_cache m_avatars{};
			std::mutex m_snapshot_mutex{};
			std::vector<info> m_snapshot{};
			std::uintptr_t m_snapshot_observer{};
			std::pair<int, int> m_snapshot_viewport{};
			std::chrono::steady_clock::time_point m_snapshot_time{};
		};

		// OOF sem entidade (player.oof.cpp): jogo e preview do menu desenham por aqui.
		struct oof_sample
		{
			float angle{};
			float alpha{ 1.0f };
			float distance{};
			int health{ 100 };
			bool visible{};
			std::string_view name{};
		};
		void draw_oof( xdraw::draw_list& list, xdraw::draw_list& glow, const settings::esp::player::overlay::oof_arrow& cfg, const oof_sample& sample );

	} // namespace player

	namespace item {

		class chams
		{
		public:
			// Card PREVIEW do world esp: pinta a arma 3D do painel com o chams da
			// classe. group -1 desliga; layer 0 = invisivel, 1 = visivel.
			static void set_preview_group( int group, int layer );

			bool on_generate_primitives( std::uintptr_t owner_entity, std::uint32_t owner_hash, std::uintptr_t scene_object, std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_view );

		private:
			void apply_layer( std::uintptr_t primitive_buffer, void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_object, std::uintptr_t scene_view, const xdraw::color& color, settings::esp::cham_ids material_id );
			[[nodiscard]] std::uint32_t get_item_group( std::uint32_t schema_hash );
		};

		class glow
		{
		public:
			bool on_is_glowing( std::uintptr_t owner_entity, std::uint32_t owner_hash ) const;
			bool on_get_glow_color( std::uintptr_t owner_entity, std::uint32_t owner_hash, float* color ) const;

		private:
			[[nodiscard]] std::uint32_t get_item_group( std::uint32_t schema_hash ) const;
		};

		class overlay
		{
		public:
			void on_render( xdraw::draw_list& draw_list );

		private:
			struct info
			{
				std::uintptr_t entity{};
				std::uintptr_t vdata{};
				std::uint32_t schema_hash{};
				std::string name{};
				math::vector3 origin{};
				float distance{};

				[[nodiscard]] bool valid( ) const { return this->entity && !this->name.empty( ); }
			};

			void add_label( xdraw::draw_list& draw_list, const info& info, const settings::esp::item::overlay::group& cfg );

			[[nodiscard]] info get_info( const systems::entities::cached& entity );
			[[nodiscard]] std::uint32_t get_item_group( std::uint32_t schema_hash );
		};

	} // namespace item

	namespace projectile {

		class overlay
		{
		public:
			void on_render( xdraw::draw_list& draw_list, xdraw::draw_list& middle_draw_list );
			void draw_he_preview( xdraw::draw_list& draw_list, const math::vector3& position, int self_damage, int enemy_damage );
			void draw_offscreen_preview( const settings::esp::projectile::overlay::indicator::group& cfg, float angle, bool effect );

		private:
			struct info
			{
				std::uintptr_t entity{};
				std::uint32_t schema_hash{};
				std::uint32_t group_id{};
				math::vector3 origin{};
				float distance{};
				bool detonated{};
				bool smoke_active{};
				int effect_tick_begin{};

				[[nodiscard]] bool valid( ) const { return this->entity && group_id != UINT32_MAX; }
			};

			struct smoke_state
			{
				int tick{};
				float radius{};
				math::vector3 source{}, center{};
				std::vector<math::vector3> points{};

				// formato real pela grade de voxels (smoke_volume.hpp); pontos em
				// indice de grade, z sai do chao por no (34x34 com a borda de fora)
				static constexpr int k_nodes{ 34 };
				bool voxel{};
				math::vector3 grid_center{};
				float floor_z{};
				std::chrono::steady_clock::time_point updated{};
				std::vector<std::vector<fire_contour::point>> paths{};
				std::vector<std::vector<fire_contour::point>> fill{};
				std::array<float, k_nodes * k_nodes> node_z{};
				std::array<bool, k_nodes * k_nodes> node_known{};
			};

			struct predicted_fire_state
			{
				math::vector3 impact{};
				std::vector<fire_contour::cell> source{};
				std::vector<std::array<fire_contour::point,3>> fill{};
				std::vector<std::vector<fire_contour::point>> paths{};
				std::chrono::steady_clock::time_point updated{};
				bool lethal{};
				bool seen{};
			};

			struct fire_contour_state
			{
				std::vector<fire_contour::cell> source{};
				std::vector<fire_contour::segment> outline{};
				std::vector<std::vector<fire_contour::point>> paths{};
				std::vector<std::array<fire_contour::point,3>> fill{};
				std::chrono::steady_clock::time_point updated{};
			};

			struct indicator_state
			{
				int self_damage{}, enemy_damage{};
				bool self_lethal{}, enemy_lethal{};
				std::chrono::steady_clock::time_point damage_updated{};
				float fade_alpha{};
				bool was_active{};
			};

			void add_smoke_area( xdraw::draw_list& draw_list, const info& info );
			bool add_smoke_voxels( xdraw::draw_list& draw_list, const info& info, smoke_state& cache, float alpha );
			void add_predicted_infernos( xdraw::draw_list& draw_list );
			// o fogo machuca o local? (dono = handle do pawn que jogou)
			[[nodiscard]] static bool fire_lethal( std::uint32_t owner_handle );
			// flags: k_self_lethal = dano proprio letal, k_enemy_lethal = mata inimigo
			static constexpr int k_self_lethal{ 1 }, k_enemy_lethal{ 2 };
			void add_world_indicator( xdraw::draw_list& draw_list, const math::vector3& position, bool fire, const settings::esp::projectile::overlay::indicator::group& cfg, const char* icon, float remaining, float lifetime, bool effect = false, int self_damage = -1, int enemy_damage = -1, bool estimated = true, int flags = 0 );
			void add_landing_indicators( xdraw::draw_list& draw_list );
			void add_indicator( xdraw::draw_list& draw_list, float cx, float cy, float dir_angle, bool has_arrow, float timer_frac, float alpha, bool is_fire, const settings::esp::projectile::overlay::indicator::group& cfg, const char* icon = "hegrenade", float seconds = -1.0f, int self_damage = -1, int enemy_damage = -1, bool effect = false, bool estimated = true, int flags = 0, float meters = -1.0f );

			void add_inferno( xdraw::draw_list& draw_list, xdraw::draw_list& middle_draw_list, const systems::entities::cached& entity, const settings::esp::projectile::overlay::infernos& cfg );
			void add_label( xdraw::draw_list& draw_list, const math::vector2& screen, const info& info, const settings::esp::projectile::overlay::group& cfg );

			[[nodiscard]] info get_info( const systems::entities::cached& entity );
			[[nodiscard]] std::uint32_t get_projectile_group( std::uint32_t schema_hash );

			std::unordered_map<std::uintptr_t, smoke_state> m_smoke_states{};
			std::unordered_map<std::uintptr_t, fire_contour_state> m_fire_contours{};
			// chave = entidade do molotov em voo; k_held_fire_key = o da mao
			static constexpr std::uintptr_t k_held_fire_key{ 1 };
			std::unordered_map<std::uintptr_t, predicted_fire_state> m_predicted_fires{};
			std::unordered_map<std::uintptr_t, indicator_state> m_indicator_states{};
		};

		class tracers
		{
		public:

		};

	} // namespace projectile

	namespace other {

		class overlay
		{
		public:
			void on_render( xdraw::draw_list& draw_list );

		private:
			void add_bomb( xdraw::draw_list& draw_list );
			void add_spectators( xdraw::draw_list& draw_list );
			void add_team_damage( xdraw::draw_list& draw_list );
			void add_votes( xdraw::draw_list& draw_list );
		};

	} // namespace other

} // namespace features::esp
