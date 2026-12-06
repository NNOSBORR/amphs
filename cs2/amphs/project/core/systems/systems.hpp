#pragma once

#include <filesystem>
#include <utilities/lazy.hpp>
#include <utilities/proto/proto.hpp>
#include <core/settings.hpp>

namespace systems {

	class schemas
	{
	public:
		[[nodiscard]] static std::uint32_t lookup( const char* class_name, std::uint32_t field_hash );
		// Mesmo lookup em outro type scope (ex.: "server.dll" num listen server).
		// Sem cache: quem chama decide (0 = modulo/classe/campo ausente).
		[[nodiscard]] static std::uint32_t lookup_in( const char* module_name, const char* class_name, std::uint32_t field_hash );
	};

	class materials
	{
	public:
		enum class clone_type : int { translucent, ignorez };

		[[nodiscard]] static bool initialize( );
		// Materiais com textura solta (fora de vpk): precache + create na
		// THREAD DO JOGO, uma vez, via frame stage — no init do payload crasha.
		static void load_deferred( );
		// Presets locais (material_presets): cria/recria na thread do jogo quando a
		// revisao muda e avanca as sequencias. Sem gate de local (preview do menu).
		static void tick_presets( );
		[[nodiscard]] static std::uintptr_t find( settings::esp::cham_ids id );
		[[nodiscard]] static std::uintptr_t find_history( settings::esp::cham_ids id );
		// Wireframe needs a uniform override: model COLOR0 is not a white tint mask.
		// Cache immutable RGBA variants: source KV writes do not refresh GPU constants.
		[[nodiscard]] static std::uintptr_t find_colored( settings::esp::cham_ids id, const xdraw::color& color,
			std::uintptr_t scene_object, unsigned channel = 0, bool historical = false );
		// Dissolve on death (2026-10-01): par corpo/borda alpha-testado (csgo_complex
		// F_ALPHA_TEST sobre o ruido embutido) por DEGRAU de threshold. Pool de
		// k_dissolve_steps por passe e por alvo, com a cor GRAVADA no material,
		// cunhado na thread do jogo por warm_dissolve (precache do ruido no mesmo
		// frame) e zerado no level shutdown por reset_dissolve. find_dissolve
		// registra o pedido e so le (qualquer thread). `edge` = passe emissivo da
		// borda. 0 = pool incompleto / chave diferente / cap — o chamador cai no
		// ragdoll chams normal.
		static constexpr std::size_t k_dissolve_steps = 64;
		static constexpr std::size_t k_dissolve_slots = 3; // 0 enemy, 1 team, 2 local
		[[nodiscard]] static std::uintptr_t find_dissolve( int slot, bool edge, float threshold, float noise_scale, const xdraw::color& body_color, const xdraw::color& edge_color );
		// Aura (features/esp/aura): material do marcador 14x20, desviado pra mascara da
		// aura no draw. Registra o pedido e so le (qualquer thread); 0 ate o
		// load_deferred cunhar (thread do jogo), zerado no level shutdown.
		[[nodiscard]] static std::uintptr_t find_aura( );
		// Devolve string por valor: o ponteiro cru do engine podia morrer entre
		// o retorno e o uso, e nao era validado como string.
		[[nodiscard]] static std::string get_texture_path( std::uintptr_t entry );
		[[nodiscard]] static std::string emit_translucent_kv( std::uintptr_t src_mat );
		[[nodiscard]] static std::string emit_ignorez_kv( std::uintptr_t src_mat );
		// Tabela de parametros de um material, validada. O count vem cru da
		// memoria do engine; sem teto, um material reciclado faz o chamador
		// iterar lixo. Compartilhado com quem percorre params fora daqui.
		[[nodiscard]] static bool read_kv_table( std::uintptr_t mat, int& count, std::uintptr_t& table );
		// Nome do parametro num slot, validado como string antes de qualquer strcmp.
		[[nodiscard]] static bool read_kv_name( std::uintptr_t entry, char* out, std::size_t out_size );

		// out_handle: binding do material criado (pra quem troca um handle do jogo).
		[[nodiscard]] static std::uintptr_t load( const char* vmat_data, const char* name, cstypes::strong_handle* out_handle = nullptr );
		// Shader materials fora do editor de presets (skin_glow): grava os marcadores
		// materials/chams/shader/* (1x por sessao), liga o hook de SRV do sky_shader e
		// precacheia o marcador. Thread do jogo, antes de criar o material que o usa.
		static void precache_shader_marker( const std::string& path );

		[[nodiscard]] static std::uintptr_t get_or_create_clone( std::uintptr_t src_mat, clone_type type = clone_type::translucent );
		// Transparent props: clone translucido com g_flOpacityScale embutido
		// (opacity_q = 0..15 -> q/15). Mesmo cache/cap/limpeza dos clones.
		[[nodiscard]] static std::uintptr_t get_or_create_translucent_scaled( std::uintptr_t src_mat, std::uint8_t opacity_q );
		static void clear_clones( );
		static void set_material_vec3( std::uintptr_t mat, const char* param_name, float x, float y, float z );

	private:
		static void warm_rose_warp( );
		static void reset_rose_warp( );
		static void warm_prism_vortex( );
		static void reset_prism_vortex( );
		static void warm_dissolve( );
		static void reset_dissolve( );
		static inline std::array<std::uintptr_t, static_cast< std::size_t >( settings::esp::cham_ids::count )> m_loaded{};
		static inline std::unordered_map<std::uint64_t, std::uintptr_t> m_map{};
		static inline std::vector<cstypes::strong_handle> m_handles{};
		static inline std::mutex m_mtx{};
		static inline std::mutex m_history_mutex{};
		static inline std::unordered_map<std::uint64_t,std::uintptr_t> m_history_materials{};
	};

	class events
	{
	public:
		using handler_fn = void( __fastcall* )( void* event );

		static bool initialize( );
		static void shutdown( );

		static bool register_listener( const char* event_name, handler_fn handler );
		static void unregister_listener( const char* event_name );

	private:
		struct listener
		{
			void** vtable;
			int debug_id;
		};

		struct entry
		{
			listener listener;
			void* vtable_data[ 3 ];
			handler_fn handler;
			const char* name;
			bool registered;
		};

		static void* __fastcall fire_event( void* self, void* event );
		static int __fastcall get_debug_id( void* self );
		inline static std::vector<std::unique_ptr<entry>> m_listeners{};
	};

	class input
	{
	public:
		struct in_button_state
		{
			void* vtable;
			std::uintptr_t value;
			std::uintptr_t value_changed;
			std::uintptr_t value_scroll;
		};

		struct usercmd
		{
			void* vtable;
			std::intptr_t command_number;
			void* proto_vtable;
			void* proto_arena;
			proto::csgo_usercmd_pb csgo_user_cmd;
			in_button_state buttons;
			char pad1[ 0x8 ];
			double last_server_time;
			bool has_been_predicted;
			int flag;
			int command_type;
		};

		struct input_history_params
		{
			math::vector3 view_angles{};
			math::vector3 shoot_position{};
			int render_tick{};
			float render_frac{};
			int player_tick{};
			float player_frac{};
			int frame_number{};
			int target_ent_index{ -1 };

			float cl_interp_frac{};
			int sv_interp0_src{};
			int sv_interp0_dst{};
			float sv_interp0_frac{};
			int sv_interp1_src{};
			int sv_interp1_dst{};
			float sv_interp1_frac{};
			int player_interp_src{};
			int player_interp_dst{};
			float player_interp_frac{};

			math::vector3 target_head_pos{};
			math::vector3 target_abs_pos{};
			math::vector3 target_abs_ang{};
			bool fill_cheat_check_data{};
		};

		void update( );
		void apply( );

		[[nodiscard]] usercmd* get( ) const { return this->m_current_cmd; }
		[[nodiscard]] usercmd* get_current_cmd( std::uintptr_t local_controller ) const;
		[[nodiscard]] proto::subtick_move_step* acquire_subtick_step( proto::repeated_ptr_field<proto::subtick_move_step>* subtick_moves ) const;
		[[nodiscard]] math::vector3 get_view_angles( ) const;
		[[nodiscard]] proto::input_history_entry* push_input_history( usercmd* cmd, const input_history_params& params ) const;

		void set_view_angles( const math::vector3& angles ) const;
		void desubtick( usercmd* cmd ) const;
		void set_weapon_select( usercmd* cmd, std::uintptr_t csgo_input ) const;

		[[nodiscard]] usercmd* get_command_by_sequence( std::uintptr_t local_controller, int sequence ) const;
		[[nodiscard]] bool is_subtick_overwrite( usercmd* cmd ) const;

	private:
		usercmd* m_current_cmd{};
		proto::base_usercmd_pb m_backup{};

		bool calculate_crc( proto::base_usercmd_pb* base ) const;
	};

	class legit_input
	{
	public:
		//void press( std::uintptr_t button_bit, float when = -1.0f );
		//void release( std::uintptr_t button_bit, float when = -1.0f );
		void add_mouse_delta( float pitch_degrees, float yaw_degrees );
		// delta injetado que ainda nao chegou no view angle (mouse override do legit)
		[[nodiscard]] float pending_pitch( ) const noexcept { return this->m_pending_pitch; }
		[[nodiscard]] float pending_yaw( ) const noexcept { return this->m_pending_yaw; }

		//void on_create_move( input::usercmd* cmd );
		void on_process_input_event( std::uintptr_t csgo_input, int slot );

	private:
		//[[nodiscard]] float resolve_when( ) const;

		bool m_pending_press{};
		bool m_pending_release{};
		std::uintptr_t m_press_button{};
		std::uintptr_t m_release_button{};
		float m_press_when{ -1.0f };
		float m_release_when{ -1.0f };

		float m_pending_pitch{};
		float m_pending_yaw{};
	};

	class entities
	{
	public:
		enum class type : std::uint8_t
		{
			unknown,
			player,
			item,
			projectile,
			chicken,
			vote_controller
		};

		struct cached
		{
			std::uintptr_t ptr{};
			std::uint32_t schema_hash{};
			std::int16_t index{};
			type type{};
			std::uint32_t handle{};
			bool handle_known{};
		};

		void on_add_entity( std::uintptr_t entity, std::uint32_t handle, bool snapshot = false );
		void on_remove_entity( std::uintptr_t entity, std::uint32_t handle );
		void force_update( );

		[[nodiscard]] bool exists( std::uintptr_t entity ) const;
		[[nodiscard]] const char* get_schema_name( std::uintptr_t entity ) const;
		[[nodiscard]] std::uintptr_t get_by_index( int index );
		[[nodiscard]] std::uintptr_t lookup( std::uint32_t handle ) const;
		[[nodiscard]] std::vector<cached> get_by_type( type type ) const;

		[[nodiscard]] bool is_empty( ) const;

	private:
		[[nodiscard]] type classify_entity( std::uint32_t schema_hash ) const;

		std::vector<cached> m_cached{};
		mutable std::shared_mutex m_cache_mtx{};
		std::array<std::uintptr_t, 32> m_cached_list_entries{};
		std::uintptr_t m_cached_entity_list{};
	};

	class local
	{
	public:
		struct snapshot
		{
			std::uintptr_t controller{};
			std::uintptr_t pawn{};
			std::uintptr_t observer_pawn{};
			std::uintptr_t observer_controller{};
			int team{};
			int view_team{};
			bool is_alive{};
			bool is_team_mode{};

			[[nodiscard]] std::uintptr_t view_controller( ) const { return this->is_alive ? this->controller : this->observer_controller; }
			[[nodiscard]] std::uintptr_t view_pawn( ) const { return this->is_alive ? this->pawn : this->observer_pawn; }
			[[nodiscard]] bool is_valid( ) const { return this->pawn != 0 || this->observer_pawn != 0; }
			[[nodiscard]] bool is_this_other_team( int other_team ) const { return !this->is_team_mode || this->view_team != other_team; }
		};

		void update( );

		[[nodiscard]] snapshot get( ) const
		{
			std::shared_lock lock( this->m_mtx );
			return this->m_snapshot;
		}

		[[nodiscard]] bool is_in_cinematic( ) const { return this->m_is_in_cinematic.load( ); }
		[[nodiscard]] bool is_in_time_freeze( ) const { return this->m_is_in_time_freeze.load( ); }
		[[nodiscard]] bool is_in_deathmatch( ) const { return this->m_is_deathmatch.load( ); }

		// made this public, to be called by level_shutdown
		void reset( );

	private:
		snapshot m_snapshot{};
		mutable std::shared_mutex m_mtx{};

		std::atomic<bool> m_is_deathmatch{};
		std::atomic<bool> m_is_in_cinematic{};
		std::atomic<bool> m_is_in_time_freeze{};
	};

	class prediction
	{
	public:
		struct state
		{
			std::uint32_t flags{};
			math::vector3 networked_velocity{};
			math::vector3 velocity{};
			math::vector3 origin{};
			math::vector3 networked_origin{};
			math::vector3 last_movement_impulses{};
			float surface_friction{};
			float stamina{};
		};

		void capture_prestate( std::uintptr_t local_pawn, std::uintptr_t movement_services );
		bool simulate( input::usercmd* cmd, const systems::local::snapshot& local, const std::function<void( )>& fn );

		// Movement input of one simulated tick (quantize=1 encoding: direction
		// in the command yaw, full-strength forward/left in [-1,1]).
		struct chain_input
		{
			float yaw{};
			float forward{};
			float left{};
			bool duck{};
			bool jump{};
			// Optional key pulse inside the tick (needs >= 3 subtick steps in the
			// command): pulse_button (one of W/S/A/D) pressed at pulse_when and
			// released at when=1, on top of forward/left. With
			// sv_quantize_movement_input keys are -1/0/1 per slice, so a short
			// slice is the only way to accelerate by less than a full tick
			// (air: ~0.73 u/s per 1/64 slice). RE 2026-10-14 client DoMovement.
			std::uint64_t pulse_button{};
			float pulse_when{ 1.f };
			// Release of the pulse (texture seam hold, 2026-10-16): with
			// pulse_when == 0 the key is pressed at when 0 and released here
			// ([0] press @0, [1] release @pulse_release, rest neutral @1).
			float pulse_release{ 1.f };
			// No pulse: rewrite the steps to one whole-tick slice ([0] @0, rest
			// @1) instead of keeping the command's whens (a committed tick of
			// the texture seam solver uses exactly this layout).
			bool whole_tick{};
		};

		struct chain_tick
		{
			math::vector3 origin{};
			math::vector3 velocity{};		// m_vecVelocity (same as pre().networked_velocity)
			std::uint32_t flags{};
			bool ducked{};
			float duck_amount{};
		};

		// Runs the game's own movement code for up to max_ticks consecutive
		// ticks from the current predicted state. input(i) is the command of
		// tick i (0 = the command being built); observe(i, result) returns
		// false to stop. Pawn, services, globals and the command itself are
		// restored afterwards. Returns the ticks run, -1 when unavailable.
		// Movement-only: weapon think is not run.
		int simulate_chain( input::usercmd* cmd, const systems::local::snapshot& local, int max_ticks,
			const std::function<chain_input( int )>& input, const std::function<bool( int, const chain_tick& )>& observe );

		// start (optional): candidate c begins airborne at start.origin with
		// start.velocity instead of the live state (spot finder probes).
		// Several candidates from ONE state save: candidate c runs up to
		// max_ticks with input(c, i); before each, proceed(c) may stop the
		// batch (budget). Returns the candidates run, -1 when unavailable.
		int simulate_batch( input::usercmd* cmd, const systems::local::snapshot& local, int candidates, int max_ticks,
			const std::function<chain_input( int, int )>& input, const std::function<bool( int, int, const chain_tick& )>& observe,
			const std::function<bool( int )>& proceed, const std::function<bool( int, chain_tick& )>* start = nullptr );

		[[nodiscard]] const state& pre( ) const { return this->m_prestate; }

		// Yaw que foi realmente enviado no usercmd do tick ANTERIOR (gravado no
		// fim do create_move). `pre().last_movement_impulses` sao componentes
		// forward/left NESSE frame de yaw — quem for reusa-los como vetor (e nao
		// como acumulador analogico) tem que reexpressa-los no yaw deste tick,
		// senao o wishdir sai de um frame e e aplicado em outro. Acontece sempre
		// que o yaw anda entre ticks (mouse do jogador).
		void set_last_applied_yaw( float yaw )
		{
			this->m_last_applied_yaw = yaw;
			this->m_has_last_applied_yaw = true;
		}

		[[nodiscard]] bool has_last_applied_yaw( ) const { return this->m_has_last_applied_yaw; }
		[[nodiscard]] float last_applied_yaw( ) const { return this->m_last_applied_yaw; }
		void clear_last_applied_yaw( ) { this->m_has_last_applied_yaw = false; }

	private:
		state m_prestate{};
		float m_last_applied_yaw{};
		bool m_has_last_applied_yaw{};
		std::mutex m_simulation_mtx{};
		std::atomic_int m_simulating{};
	public:
		// Inside simulate/simulate_batch (engine movement run speculatively):
		// effects hooks (land sound) stay quiet.
		[[nodiscard]] bool simulating( ) const { return m_simulating.load( std::memory_order_relaxed ) > 0; }
	private:
	};

	class view
	{
	public:
		struct projection
		{
			math::vector2 screen{};
			float w{};
			bool on_screen{};
		};

		void update( std::uintptr_t view );
		void update_matrix( );

		[[nodiscard]] math::vector2 project( const math::vector3& world_pos );
		[[nodiscard]] projection project_full( const math::vector3& world_pos ) const;
		[[nodiscard]] bool projection_valid( const math::vector2& screen_pos ) { return screen_pos.x != this->k_invalid && screen_pos.y != this->k_invalid; }

		[[nodiscard]] bool has_camera( ) const { return this->m_matrix_valid.load( std::memory_order_acquire ); }
		[[nodiscard]] math::vector3 origin( ) const { return this->m_origin; }
		[[nodiscard]] math::vector3 angles( ) const { return this->m_angles; }
		[[nodiscard]] float fov( ) const { return this->m_fov; }
		[[nodiscard]] math::matrix4x4 matrix( ) const;

	private:
		static constexpr auto k_invalid{ 0xdead };

		math::matrix4x4 m_matrix{};
		mutable std::mutex m_matrix_mtx{};
		std::atomic<bool> m_matrix_valid{};
		math::vector3 m_origin{};
		math::vector3 m_angles{};
		float m_fov{ k_invalid };
	};

	class bones
	{
	public:
		struct data
		{
			math::vector3 position{};
			float scale{};
			math::quaternion rotation{};
		};

		[[nodiscard]] data get( std::uintptr_t entity, std::uint32_t bone_id );
		[[nodiscard]] std::array<data, 27> get_skeleton( std::uintptr_t entity );

	private:
		[[nodiscard]] std::uintptr_t get_bone_cache( std::uintptr_t entity, int* out_count = nullptr );
	};

	class bounds
	{
	public:
		struct data
		{
			math::vector2 min{};
			math::vector2 max{};
			bool valid{};

			[[nodiscard]] float width( ) const { return this->max.x - this->min.x; }
			[[nodiscard]] float height( ) const { return this->max.y - this->min.y; }
			[[nodiscard]] math::vector2 center( ) const { return { this->min.x + this->width( ) * 0.5f, this->min.y + this->height( ) * 0.5f }; }
		};

		[[nodiscard]] data get( std::uintptr_t entity );
		[[nodiscard]] data get_oriented_item( std::uintptr_t entity );
	};

	class hitboxes
	{
	public:
		struct entry
		{
			int index{ -1 };
			int bone{ -1 };
			math::vector3 mins{};
			math::vector3 maxs{};
			float radius{};
			// CHitBox+0x38 (m_nGroupId): hitgroup real do modelo, -1 = invalido.
			int hitgroup{ -1 };
			std::uint8_t shape_type{};
			bool translation_only{};
		};

		struct set
		{
			std::array<entry, 20> entries{};
			int count{};
			// Array de CHitBox (stride 0x70) do modelo: o segmento do trace do
			// engine aponta direto pra um deles (hitbox_from_pointer).
			std::uintptr_t array_base{};
			int total{};

			[[nodiscard]] const entry* begin( ) const { return this->entries.data( ); }
			[[nodiscard]] const entry* end( ) const { return this->entries.data( ) + this->count; }
		};

		[[nodiscard]] set query( std::uintptr_t game_scene_node, bool seh = false );
		// CHitBox* (segmento do trace, +0x10) -> indice no set; -1 = nao e deste set.
		[[nodiscard]] static int hitbox_from_pointer( const set& hitboxes, std::uintptr_t hitbox );
		[[nodiscard]] int hitgroup_from_hitbox( int hitbox );
		[[nodiscard]] const char* hitgroup_to_name( int hitgroup );

	private:
		void learn_hitgroup( int hitbox, int hitgroup );
		[[nodiscard]] static int fixed_hitgroup( int hitbox );

		// grupo+1 por indice, lido do CHitBox no query (0 = ainda nao lido)
		std::atomic<int> m_learned[ 20 ]{};
	};

	class tracing
	{
	public:
		struct filter
		{
			std::uintptr_t vtable;
			std::uintptr_t mask;
			std::array<std::int64_t, 2> v1;
			std::array<int, 4> skip_handles;
			std::array<std::int16_t, 2> collisions;
			std::int16_t v2;
			std::uint8_t layer;
			std::uint8_t flags;
			std::uint8_t v5;
			std::uint8_t v6;
			std::byte pad0[ 0x6 ];
			char v7;
		};

		struct ray
		{
			math::vector3 mins;
			math::vector3 maxs;
			std::byte pad0[ 0x10 ];
			std::uint8_t type;
			std::byte pad1[ 0x7 ];
		};

		struct result
		{
			void* surface;
			std::uintptr_t hit_entity;
			void* hitbox_data;
			std::byte pad0[ 0x38 ];
			std::uint32_t contents;
			std::byte pad1[ 0x24 ];
			math::vector3 start_pos;
			math::vector3 end_pos;
			math::vector3 normal;
			math::vector3 position;
			std::byte pad2[ 0x4 ];
			float fraction;
			std::byte pad3[ 0xb ];
			// client.dll trace_hull reads +0xBB. +0xB0..0xB7 is an
			// identifier initialized to -1, not a bool (observed as 255).
			std::uint8_t all_solid;
			std::byte pad4[ 0x48 ];
		};

		static_assert( offsetof( result, normal ) == 0x90 );
		static_assert( offsetof( result, fraction ) == 0xac );
		static_assert( offsetof( result, all_solid ) == 0xbb );

		struct trace_array_element
		{
			std::byte pad0[ 0x38 ];
		};

		struct trace_data
		{
			int unknown1;
			float unknown2{ 52.0f };
			void* array_pointer;
			int unknown3{ 128 };
			int unknown4{ static_cast< int >( 0x80000000 ) };
			std::array<trace_array_element, 0x80> elements;
			std::byte pad0[ 0x8 ];
			int num_hits;
			int unknown5;
			void* hit_array_pointer;
			int hit_capacity{ 8 };
			int hit_flags{ static_cast< int >( 0x80000000 ) };
			std::byte hit_elements[ 0xc0 ];
			math::vector3 start;
			math::vector3 direction;
			float fraction{ 1.0f };
			bool unknown6;
			std::byte pad1[ 0x4b ];
		};

		static_assert( offsetof( trace_data, elements ) == 0x18 );
		static_assert( offsetof( trace_data, num_hits ) == 0x1c20 );
		static_assert( offsetof( trace_data, hit_array_pointer ) == 0x1c28 );
		static_assert( offsetof( trace_data, start ) == 0x1cf8 );
		static_assert( sizeof( trace_data ) == 0x1d60 );

		struct player_movement_filter
		{
			std::byte data[ 0x48 ];
		};

		struct bbox_collision
		{
			math::vector3 mins;
			math::vector3 maxs;
		};

		[[nodiscard]] bool is_visible( const math::vector3& start, const math::vector3& end, std::uintptr_t target_entity, std::uintptr_t skip_entity, std::uintptr_t mask = 0x1c3003 ) const;

		[[nodiscard]] result trace( const math::vector3& start, const math::vector3& end, std::uintptr_t skip_entity, std::uintptr_t mask = 0x1c3003, std::uint8_t layer = 4 ) const;
		[[nodiscard]] result trace( const math::vector3& start, const math::vector3& end, const filter& filter ) const;
		[[nodiscard]] result trace_hull( const math::vector3& start, const math::vector3& end, const math::vector3& mins, const math::vector3& maxs, std::uintptr_t skip_entity, std::uintptr_t mask = 0x1c3003, std::uint8_t layer = 4 ) const;
		[[nodiscard]] result trace_hull( const math::vector3& start, const math::vector3& end, const math::vector3& mins, const math::vector3& maxs, const filter& filter ) const;
		[[nodiscard]] result trace_sphere( const math::vector3& start, const math::vector3& end, float radius, const filter& filter ) const;
		[[nodiscard]] result trace_to_entity( const math::vector3& start, const math::vector3& end, std::uintptr_t target_entity, std::uintptr_t skip_entity, std::uintptr_t mask = 0x1c3003, std::uint8_t layer = 4 ) const;
		[[nodiscard]] result trace_to_entity( const math::vector3& start, const math::vector3& end, std::uintptr_t target_entity, const filter& filter ) const;
		[[nodiscard]] filter make_filter( std::uintptr_t skip_entity, std::uintptr_t mask, std::uint8_t layer, int type ) const;
		[[nodiscard]] filter make_filter( std::uintptr_t skip_entity, std::uintptr_t mask, std::uint8_t layer ) const;
		[[nodiscard]] player_movement_filter make_player_movement_filter( std::uintptr_t entity, std::uintptr_t mask, std::uint8_t collision_group = 11 ) const;
		[[nodiscard]] tracing::result trace_player_bbox( const math::vector3& start, const math::vector3& end, const bbox_collision& bbox, const player_movement_filter& filter, std::uintptr_t movement_services ) const;

		void setup_trace( trace_data* trace_data, const math::vector3& start, const math::vector3& delta, const filter& filter, int penetration_count, bool trace_world = false ) const;
		void init_result( result* trace_result ) const;
		void finalize_trace( trace_data* trace_data, result* trace_result, float unknown_float, void* unknown ) const;
	};

	class frame_data
	{
	public:
		void update( );

		[[nodiscard]] math::vector3 origin( ) const { return this->m_origin; }
		[[nodiscard]] bool valid( ) const { return this->m_valid; }

	private:
		void reset( );

		math::vector3 m_origin{};
		bool m_valid{};
	};

	class icons
	{
	public:
		struct icon
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture{};
			int width{};
			int height{};
		};

		bool initialize( );
		void shutdown( );

		[[nodiscard]] const icon* get( const std::string& name, float scale = 1.0f );
		[[nodiscard]] const icon* get( std::uint32_t schema_hash, float scale = 1.0f );

	private:
		bool load_vpk_directory( const std::filesystem::path& path );
		bool cache_svg_bytes( const std::filesystem::path& vpk_path, const std::string& icon_name, std::uint32_t entry_offset, std::uint32_t entry_length );
		std::vector<std::byte> decompile_vsvg( std::span<const std::byte> data ) const;

		struct icon_key
		{
			std::string name;
			std::uint32_t scale_bits;

			bool operator==( const icon_key& o ) const noexcept { return this->scale_bits == o.scale_bits && this->name == o.name; }
		};

		struct icon_key_hash
		{
			std::size_t operator()( const icon_key& k ) const noexcept { return std::hash<std::string>{}( k.name ) ^ ( std::hash<std::uint32_t>{}( k.scale_bits ) << 1 ); }
		};

		std::unordered_map<icon_key, icon, icon_key_hash> m_icons{};
		std::unordered_map<std::uint32_t, std::string> m_hash_to_name{};
		std::unordered_map<std::string, std::vector<std::byte>> m_pending_svgs{};
	};

	class model_preview
	{
	private:
		struct render_viewport_t {
			int version;
			int top_left_x;
			int top_left_y;
			int width;
			int height;
			float min_z;
			float max_z;

			render_viewport_t( ) : version( 1 ) {}

			void Init( ) {
				memset( this, 0, sizeof( render_viewport_t ) );
				version = 1;
			}

			void Init( int x, int y, int nWidth, int nHeight, float flMinZ = 0.0f, float flMaxZ = 1.0f ) {
				version = 1;
				top_left_x = x; top_left_y = y; width = nWidth; height = nHeight;
				min_z = flMinZ;
				max_z = flMaxZ;
			}
		};

		class c_texture_dx11 {
		public:
			char pad_0000[ 8 ]; //0x0000
			int32_t m_unk; //0x0008
			char pad_000C[ 4 ]; //0x000C
			ID3D11ShaderResourceView* m_texture_SRV0; //0x0010
			ID3D11ShaderResourceView* m_texture_SRV1; //0x0018
		}; //Size: 0x0020

		struct texture_dx11_handle_t {
			c_texture_dx11* m_texture; //0x0000
			void* m_scratch_renderer; //0x0008
			char pad_0010[ 24 ]; //0x0010
			void* m_material_list; //0x0028
		}; //Size: 0x0030

		class c_scene_layer {
		public:
			void* vtable; //0x0000
			char pad_0008[ 8 ]; //0x0008
			render_viewport_t m_viewport;
			int32_t m_layer_type; //0x002C
			int32_t m_shader_mode; //0x0030
			int32_t m_shading_mode; //0x0034
			uint32_t m_object_flags_required_mask; //0x0038
			uint32_t m_object_flags_excluded_mask; //0x003C
			uint32_t m_layer_flags; //0x0040
			xdraw::color m_clear_color; //0x0044
			int32_t m_clear_flags; //0x0054
			int32_t m_layer_index; //0x0058
			int32_t m_render_target_binding_handle; //0x005C
			char pad_0060[ 160 ]; //0x0060
			float m_width; //0x0100
			float m_height; //0x0104
			char pad_0108[ 760 ]; //0x0108
			void* m_vertex_buffer; //0x0400
			void* m_vertex_buffer2; //0x0408
			void* m_vertex_buffer3; //0x0410
			char pad_0418[ 136 ]; //0x0418
			char m_layer_name[ 64 ]; //0x04A0
			char pad_04E0[ 760 ]; //0x04E0
			texture_dx11_handle_t* m_texture_handle; //0x07D8
			char pad_07E0[ 56 ]; //0x07E0
			texture_dx11_handle_t* m_texture_handle2; //0x0818
			char pad_0820[ 5760 ]; //0x0820
		}; //Size: 0x1EA0

		class c_generate_primitives_data {
		public:
			void* m_scene_view; //0x0000
			void* m_scene_view_2; //0x0008
			c_scene_layer* m_scene_layer; //0x0010
			char pad_0018[ 88 ]; //0x0018
			void* m_scene_view_3; //0x0070
			char pad_0078[ 16 ]; //0x0078
			void* m_view_drawlist_data; //0x0088
			void* m_view_drawlist; //0x0090
			c_scene_layer* m_scene_layer_2; //0x0098
			char pad_00A0[ 24 ]; //0x00A0
		}; //Size: 0x00B8

		bool m_initialized = false;
		void* m_current_texture = nullptr;
	public:
		bool initialize( );

		bool on_generate_primitives(
			std::uintptr_t owner_entity,
			std::uint32_t owner_hash,
			std::uintptr_t scene_object,
			std::uintptr_t primitive_buffer,
			void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ),
			std::uintptr_t a1,
			std::uintptr_t scene_view
		);

		void* get_current_texture( ) const { return m_current_texture; }
		bool has_texture( ) const { return m_current_texture != nullptr; }

		void reset( ) { m_current_texture = nullptr; }
	};

	inline input g_input{};
	inline legit_input g_legit_input{};
	inline entities g_entities{};
	inline local g_local{};
	inline prediction g_prediction{};
	inline view g_view{};
	inline bones g_bones{};
	inline bounds g_bounds{};
	inline hitboxes g_hitboxes{};
	inline tracing g_tracing{};
	inline frame_data g_frame_data{};
	inline icons g_icons{};
	inline model_preview g_model_preview{};

} // namespace systems

// Guarded cache: schema lookups can happen on threadpool workers and
// the build has no thread-safe statics — see utilities/lazy.hpp.
#define SCHEMA( class_name, field_hash ) \
	[]( ) -> int { \
		static ::utilities::lazy<std::uint32_t> cached{}; \
		return static_cast<int>( cached.get( [ ]( ) { return systems::schemas::lookup( class_name, field_hash ); } ) ); \
	}( )
