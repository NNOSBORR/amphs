#pragma once

#include "client_props.hpp"

#include <cstdint>
#include <deque>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>
#include <atomic>
#include <mutex>

namespace xdraw { struct draw_list; }

namespace features::misc {

	// Aba misc > chicken. O "frango novo" do CS2 e o sistema de pet: um C_Chicken
	// com m_owner = controller do dono, que segue o jogador. Frango de mapa e o
	// mesmo C_Chicken sem dono. Tudo aqui e visual e local.
	class chicken
	{
	public:
		enum class group : std::uint8_t { my_pet, other_pet, map, count };

		// ORDEM ACOPLADA com os combos do menu (menu.misc.cpp).
		static constexpr const char* k_breed_names[ ]{ "original", "catalana", "silkie", "polish", "chick" };
		static constexpr auto& k_hat_names = accessory_models::hat_names;
		static constexpr auto& k_eyewear_names = accessory_models::eyewear_names;
		static constexpr const char* k_target_names[ ]{ "my pet", "all pets", "all chickens" };
		// EChickenActivity (tabela do schema): trick 7, sleep 10, squat 1, feed 9,
		// panic 6, glide 4, shoulder 11, low on food 12, idle 0.
		static constexpr const char* k_anim_names[ ]{ "tricks (dance)", "sleep", "sit", "eat", "scared", "glide", "shoulder pose", "hungry", "idle" };
		static constexpr int k_anim_activity[ ]{ 7, 10, 1, 9, 6, 4, 11, 12, 0 };
		// Efeitos do photobooth do pet (particles/pet_photo/<x>/photo_solo_<x>.vpcf).
		static constexpr const char* k_effect_names[ ]{ "feathers", "sparks", "confetti", "bubbles", "fire", "lightning", "lasers", "ufo", "explosion" };

		// Quantos material groups ("1".."N") cada raca tem no .vmdl
		// (m_materialGroups). Inline: o AmphsPreview linka o menu sem este .cpp.
		static constexpr int k_breed_colors[ ]{ 0, 13, 9, 12, 0 };

		[[nodiscard]] static constexpr int color_count( int breed )
		{
			return breed >= 0 && breed < static_cast< int >( std::size( k_breed_colors ) ) ? k_breed_colors[ breed ] : 0;
		}

		// Chamado no frame_stage_notify (stage 7, depois do original): raca,
		// cor, escala, acessorios, animacao, rastro e mute.
		void on_frame_stage_notify( );

		// Pet local no inventario. O menu (thread de render) so enfileira; a
		// execucao e na thread do jogo, sem gate de partida (funciona no menu).
		// Raca do pet falso = raca do style changer (1 catalana, 2 silkie, 3 polish;
		// "original"/"chick" caem na catalana). Devolve 0..2.
		[[nodiscard]] static int fake_breed_index( int style_breed )
		{
			return style_breed >= 1 && style_breed <= 3 ? style_breed - 1 : 0;
		}
		static constexpr const char* k_fake_stage_names[ ]{ "egg", "chick", "pullet", "hen" };
		enum class fake_action : int { none, equip, animate };
		void request_fake_pet( fake_action action ) { this->m_fake_request.store( static_cast< int >( action ) ); }
		void on_main_thread( );
		[[nodiscard]] std::string fake_status( ) const
		{
			std::lock_guard lock( this->m_fake_mutex );
			return this->m_fake_status;
		}

		// Racao (models/chicken_feed, o mesmo comedouro que o C_Chicken do jogo
		// usa). Em partida cai na frente do jogador e o pet seguidor vai comer;
		// no menu principal aparece do lado do pet do menu. Menu so enfileira.
		enum class food_action : int { none, drop, remove };
		void request_food( food_action action ) { this->m_food_request.store( static_cast< int >( action ) ); }
		[[nodiscard]] std::string food_status( ) const
		{
			std::lock_guard lock( this->m_fake_mutex );
			return this->m_food_status;
		}
		void on_render( xdraw::draw_list& draw_list );
		void on_level_shutdown( );

		bool on_is_glowing( std::uintptr_t entity, std::uint32_t schema_hash ) const;
		bool on_get_glow_color( std::uintptr_t entity, std::uint32_t schema_hash, float* color ) const;
		bool on_generate_primitives( std::uintptr_t entity, std::uint32_t schema_hash, std::uintptr_t scene_object, std::uintptr_t primitive_buffer,
			void( __fastcall* original_fn )( std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t ), std::uintptr_t a1, std::uintptr_t scene_view ) const;

		[[nodiscard]] group classify( std::uintptr_t entity ) const;

		// Frangos do mundo: os do cache de entidades + o pet seguidor. O cache
		// descarta indice > 0x3fff, e entidade client-only nasce sempre >= 0x4000.
		[[nodiscard]] std::vector<std::uintptr_t> world_chickens( ) const;

		// Frango do painel do menu/photobooth (m_bIsPreviewModel): nao e do mundo.
		[[nodiscard]] static bool is_preview( std::uintptr_t entity );

	private:
		struct state
		{
			std::uintptr_t entity{};
			std::string original_model{};
			std::uint32_t original_material_group{};
			float original_scale{ 1.0f };
			bool model_overridden{};
			bool material_overridden{};
			bool scale_overridden{};
			std::string applied_model{};
			std::uint32_t hat_handle{ 0xffffffffu };
			std::uint32_t eyewear_handle{ 0xffffffffu };
			int hat_index{};
			int eyewear_index{};
			float accessory_scale{};
			float accessory_height{};
			long long hat_retry_ms{};
			long long eyewear_retry_ms{};
			bool look_forced{};
			bool anim_forced{};
			bool food_forced{};     // bicando a racao (frango de mapa perto do comedouro)
			std::uint32_t effect_index{ 0xffffffffu };
			long long effect_spawned_ms{};
		};

		[[nodiscard]] bool style_applies( group g ) const;
		void apply_style( std::uintptr_t entity, state& st, bool enabled );
		void restore( std::uintptr_t entity, state& st );
		void update_accessories( std::uintptr_t entity, state& st, bool enabled );
		void update_effect( std::uintptr_t entity, state& st, bool enabled );
		void update_animation( std::uintptr_t entity, state& st, bool enabled );
		void update_look_at( std::uintptr_t entity, state& st, bool enabled );
		void update_scale( std::uintptr_t entity, state& st, bool enabled );
		void update_follower( );
		void remove_follower( );
		void update_previews( );
		void process_food_request( );
		void remove_food( );
		void set_food_empty( );
		bool place_food( std::uintptr_t prop ) const;
		void release( state& st, bool remove_props );

		struct point { float x{}, y{}, z{}; };

		std::unordered_map<std::uint32_t, state> m_states{};
		std::unordered_map<std::uint32_t, state> m_preview_states{}; // pet do menu (painel), por handle
		void set_fake_status( std::string text )
		{
			std::lock_guard lock( this->m_fake_mutex );
			this->m_fake_status = std::move( text );
		}
		void set_food_status( std::string text )
		{
			std::lock_guard lock( this->m_fake_mutex );
			this->m_food_status = std::move( text );
		}

		// Pet seguidor (C_Chicken client-only). So a thread do jogo mexe.
		std::uint32_t m_follower_handle{ 0xffffffffu };
		std::string m_follower_model{};
		int m_follower_stage{ -1 };
		float m_follower_scale{ -1.0f };
		std::unordered_map<std::uint32_t, float> m_preview_scales{}; // pet do menu: escala original
		long long m_follower_retry_ms{};
		long long m_follower_last_ms{};
		float m_follower_last_pos[ 3 ]{};     // posicao nossa (a root motion e descartada)
		bool m_follower_has_last{};
		std::atomic<std::uint32_t> m_follower_published{ 0xffffffffu }; // lido pelo classify (render)

		// Rastro do jogador (pontos no chao): o frango anda por onde o jogador
		// andou, entao nao corta caminho atraves de parede.
		std::deque<point> m_trail{};
		point m_trail_player{};
		bool m_trail_has_player{};
		bool m_follower_direct{};             // ve o jogador em linha reta
		bool m_follower_moving{};
		bool m_follower_busy{};               // andando/comendo/caindo: o "force animation" espera
		float m_follower_vz{};                // queda (root motion nao tem gravidade)
		long long m_follower_air_ms{};
		long long m_follower_lookahead_ms{};
		long long m_follower_wander_at_ms{};
		long long m_follower_wander_until_ms{};
		point m_follower_wander{};
		bool m_follower_wandering{};
		long long m_follower_progress_ms{};
		point m_follower_progress_pos{};

		// Racao. So a thread do jogo mexe.
		std::atomic<int> m_food_request{};
		std::uint32_t m_food_handle{ 0xffffffffu };
		bool m_food_in_menu{};                // comedouro no painel do menu principal
		std::uint32_t m_food_menu_chicken{ 0xffffffffu };
		bool m_food_full{};
		point m_food_pos{};
		float m_food_yaw{};
		float m_food_scale{ 1.0f };
		long long m_food_eat_until_ms{};      // pet comendo ate (0 = nao)
		std::string m_food_status{};

		std::atomic<int> m_fake_request{};
		int m_fake_running{};                                     // fake_action em andamento
		std::string m_fake_fingerprint{};
		std::unordered_map<std::string, std::uint64_t> m_fake_ids{}; // fingerprint -> item id
		long long m_fake_deadline_ms{};
		mutable std::mutex m_fake_mutex{};
		std::string m_fake_status{};

		bool m_hide_applied{};
		bool m_mute_applied{};
		long long m_mute_sent_ms{};
	};

} // namespace features::misc
