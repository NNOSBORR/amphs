#pragma once

#include <filesystem>
#include <core/features/changer/equipment_catalog.hpp>
#include <core/features/changer/refresh_state.hpp>
#include <core/features/changer/cosmetics.hpp>
#include <core/features/changer/vcompmat_watch.hpp>
#include <core/systems/systems.hpp>

namespace features::changer {

	// ─── janela de refresh do changer ────────────────────────────────────────
	// guns/knives remontam o composite material da arma VIVA. O preview 3d cria
	// item temporario e painel Panorama, que passam pelo MESMO pipeline. Fazer as
	// duas coisas no mesmo frame derruba o material (skin some, preview pisca).
	// mark_update_pending( ) abre uma janela curta em que o preview so espera.
	// Marcas emendadas (cada uma dentro da janela da anterior) viram rajada; rajada
	// longa demais deixa de segurar o preview (ver cosmetics.cpp).
	void mark_update_pending( update_source source );
	[[nodiscard]] bool is_update_pending( );
	// Diag do preview: marcas por fonte desde a ultima leitura e duracao da rajada.
	[[nodiscard]] std::array<std::uint32_t, static_cast< std::size_t >( update_source::count )> take_update_marks( );
	[[nodiscard]] std::int64_t update_streak_ms( );

	class econ_item_system
	{
	public:
		enum class item_category : std::uint8_t
		{
			gun,
			knife,
			glove,
			agent,
			other
		};

		struct paint_kit
		{
			int id{};
			std::string name{};
			std::string desc_token{};
			std::string name_token{};
			std::string localized_name{};
			float wear_min{};
			float wear_max{};
			bool legacy_model{};
			std::uint8_t rarity{};
			// "style" do paint kit no items_game.txt (0 = ausente: luvas, default).
			// 1 so, 2 hy, 3 sp, 4 an, 5 am, 6 aa, 7 cu, 8 aq, 9 gs, 10 case hardening.
			// F_PAINT_STYLE do csgo_customweapon.vfx = style - 1.
			std::uint8_t style{};
		};

		struct item_def
		{
			std::int16_t def_index{};
			std::string item_class{};
			std::string name{};
			std::string localized_name{};
			std::string model_player{};
			std::string image_inventory{};
			int loadout_slot{};
			std::uint32_t used_by_classes{};
			item_category category{};
			std::uint8_t rarity{};

			[[nodiscard]] int team( ) const
			{
				if ( ( this->used_by_classes & 0xc ) == 0xc )
				{
					return 0;
				}

				if ( this->used_by_classes & 4 )
				{
					return 2;
				}

				if ( this->used_by_classes & 8 )
				{
					return 3;
				}

				return 0;
			}
		};

		struct skin_entry
		{
			std::int16_t def_index{};
			int paint_kit_id{};
		};

		// ── sticker kits e chaveiros ─────────────────────────────────────────
		// Nao vem do schema em memoria como os paint kits: vem do
		// scripts/items/items_game.txt dentro do VPK. Motivo pratico — as listas
		// de sticker/keychain nao tem offset estavel no CEconItemSchema, e o
		// items_game.txt e texto versionado pela Valve, entao nao quebra a cada
		// rebuild da client.dll.
		//
		// ⚠️ Os blocos "sticker_kits" e "keychain_definitions" aparecem VARIAS
		// vezes no arquivo (base + cada operacao). Parar no primeiro perde tudo
		// que veio depois — o parser acumula todas as ocorrencias.
		struct sticker_kit
		{
			int id{};
			std::string name{};
			std::string item_name{};       // token de localizacao (#StickerKit_...)
			std::string material{};        // "dreamhack/dh_gologo1"
			std::string localized_name{};
			std::string image_inventory{}; // "econ/stickers/<material>"
			std::string search_text{};     // minusculo, ja concatenado
			std::uint8_t rarity{};
		};

		struct keychain_def
		{
			int id{};
			std::string name{};
			std::string loc_name{};
			std::string localized_name{};
			std::string image_inventory{}; // "econ/keychains/<colecao>/<nome>"
			std::string search_text{};
			std::uint8_t rarity{};
		};

		struct skin_image
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
			int width{};
			int height{};
		};

		[[nodiscard]] bool initialize( );

		// nomes ja usados por um agente — dedupe dos modelos padrao do CS:GO
		std::unordered_set<std::string> m_agent_names{};

		[[nodiscard]] const std::vector<paint_kit>& paint_kits( ) const { return this->m_paint_kits; }
		[[nodiscard]] const std::vector<item_def>& item_defs( ) const { return this->m_item_defs; }

		[[nodiscard]] const std::vector<const item_def*>& knives( ) const { return this->m_knives; }
		[[nodiscard]] const std::vector<const item_def*>& gloves( ) const { return this->m_gloves; }
		[[nodiscard]] const std::vector<const item_def*>& agents( ) const { return this->m_agents; }
		[[nodiscard]] const std::vector<const item_def*>& guns( ) const { return this->m_guns; }
		[[nodiscard]] const std::vector<skin_entry>& skins( ) const { return this->m_skins; }
		[[nodiscard]] const std::vector<sticker_kit>& sticker_kits( ) const { return this->m_sticker_kits; }
		[[nodiscard]] const std::vector<keychain_def>& keychains( ) const { return this->m_keychains; }

		[[nodiscard]] const std::vector<equipment::entry>& equipment_items() const { return m_equipment; }

		[[nodiscard]] const sticker_kit* find_sticker_kit( int id ) const;
		[[nodiscard]] const keychain_def* find_keychain( int id ) const;

		[[nodiscard]] const item_def* find_def( std::int16_t def_index ) const;
		[[nodiscard]] const paint_kit* find_paint_kit( int id ) const;
		[[nodiscard]] const skin_image* get_skin_image( const std::string& image_inventory );
		[[nodiscard]] const skin_image* get_skin_image( std::int16_t def_index, int paint_kit_id );

		[[nodiscard]] int combined_rarity( std::int16_t def_index, int paint_kit_id ) const;

		// Colecoes ("item_sets" com is_collection do items_game.txt): base do
		// contrato de troca local. items = (def, paint kit) de todas as raridades.
		struct collection
		{
			std::string id{};
			std::string name{};
			std::vector<skin_entry> items{};
		};

		[[nodiscard]] const collection* find_collection( std::int16_t def_index, int paint_kit_id ) const;

		void flush_skin_images( );

		// Arquivo do pak01 indexado (patterns de paint kit). path = resource name
		// sem extensao ("materials/.../dragon_awp_psd_c32b3005"). Thread-safe.
		[[nodiscard]] std::vector<std::byte> read_game_file( const std::string& path );
		// 1a chave indexada que comeca com prefix ("" = nenhuma). Pra arquivo com
		// hash no nome que muda por update (atlas da C4). Thread-safe.
		[[nodiscard]] std::string find_game_file( std::string_view prefix );

	private:
		enum class image_state : std::uint8_t
		{
			idle,
			loading,
			decoded,
			ready,
			failed
		};

		struct image_entry
		{
			skin_image image{};
			std::atomic<image_state> state{ image_state::idle };
			std::vector<std::vector<std::uint8_t>> mip_buffers{};
			std::uint32_t width{};
			std::uint32_t height{};
			DXGI_FORMAT format{ DXGI_FORMAT_UNKNOWN };

			// VTEX format 15/16 (JPEG/PNG_RGBA8888) nao guarda pixels: guarda o
			// ARQUIVO de imagem inteiro dentro do bloco DATA. E o formato de quase
			// todo sticker e chaveiro do CS2 (medido: 48 de 60 amostras). Nesse
			// caso mip_buffers[0] tem os bytes do PNG/JPEG e quem decodifica e o
			// WIC no finalize_texture, nao o caminho de bloco comprimido.
			bool encoded{};
		};

		bool parse_item_defs( std::uintptr_t schema );
		bool parse_paint_kits( std::uintptr_t schema );
		void build_indices( );
		void resolve_localized_names( );
		bool build_vpk_index( );
		void build_skin_index( );
		void build_cosmetic_index( );
		void build_collection_index( std::string_view text );

		void request_decode( const std::string& image_inventory );
		bool finalize_texture( image_entry& entry );

		[[nodiscard]] item_category classify( const char* item_class, int loadout_slot );
		[[nodiscard]] std::vector<std::byte> read_vpk( const std::string& path );
		[[nodiscard]] bool decode_vtex( std::span<const std::byte> data, image_entry& out );
		[[nodiscard]] std::string build_skin_image_path( const item_def* def, const paint_kit* pk ) const;

		std::vector<equipment::entry> m_equipment{};
		std::vector<paint_kit> m_paint_kits{};
		std::vector<item_def> m_item_defs{};

		std::vector<const item_def*> m_knives{};
		std::vector<const item_def*> m_gloves{};
		std::vector<const item_def*> m_agents{};
		std::vector<const item_def*> m_guns{};
		std::vector<skin_entry> m_skins{};
		std::vector<sticker_kit> m_sticker_kits{};
		std::vector<keychain_def> m_keychains{};
		std::unordered_map<int, std::size_t> m_sticker_kit_map{};
		std::unordered_map<int, std::size_t> m_keychain_map{};

		std::unordered_map<std::int16_t, std::size_t> m_def_index_map{};
		std::unordered_map<int, std::size_t> m_paint_kit_map{};
		std::vector<collection> m_collections{};
		// (def << 32) | paint kit -> indice em m_collections
		std::unordered_map<std::uint64_t, std::size_t> m_collection_map{};

		struct vpk_file_entry
		{
			std::uint16_t archive_index{};
			std::uint32_t offset{};
			std::uint32_t length{};
		};

		std::unordered_map<std::string, vpk_file_entry> m_vpk_index{};
		bool m_vpk_indexed{};
		std::filesystem::path m_vpk_directory{};

		// shared_ptr: o worker de decode segura a entry sem precisar do
		// m_image_mutex, e um flush_skin_images no meio do decode nao a mata
		std::unordered_map<std::string, std::shared_ptr<image_entry>> m_image_cache{};
		std::mutex m_image_mutex{};

		std::unordered_map<std::uint16_t, std::ifstream> m_archive_handles{};
		std::mutex m_vpk_mutex{};
	};

	class agents
	{
	public:
		void on_frame_stage_notify( );

		// tambem usado pelo player_models (pawns inimigos/aliados)
		static void cycle_weapon_owners( std::uintptr_t pawn );

	private:
		std::string m_original_model{};
		std::string m_applied_custom{};
		std::uintptr_t m_tracked_pawn{};
		std::uintptr_t m_applied_handle{};
		std::uint64_t m_apply_tick{};
		std::int16_t m_applied_def{};
		bool m_overridden{};
		bool m_pending_confirm{};
		int m_tracked_team{};
	};

	// Custom player model nos pawns dos OUTROS players (settings::esp::player::
	// m_enemy_model / m_team_model). Mesmo pipeline anti-crash do custom model
	// local (validate/blacklist/quarentena/precache), mas rastreado por pawn:
	// o server renetworka o modelo a cada respawn, entao o guard e comparar o
	// m_ModelName atual com o alvo — nunca handle (ver comentario no agents).
	class player_models
	{
	public:
		void on_frame_stage_notify( );
		void on_level_shutdown( );

		// Precache inicial dos custom models configurados, logo apos a injecao
		// (roda TODO FSN, mesmo sem local/partida — i.e. no menu principal).
		// Carrega modelo+materiais+texturas via engine ANTES do user entrar no
		// jogo, pra selecao in-game nao travar a tela.
		void on_precache_tick( );

	private:
		struct state
		{
			std::uintptr_t pawn{};
			std::string original{};
			std::string applied{};
			std::string post_apply{};
			std::uint64_t retry_tick{};
		};

		std::unordered_map<std::uint32_t, state> m_states{};
		std::uint64_t m_apply_tick{};
		bool m_pending_confirm{};

		// estado do precache inicial
		std::vector<std::string> m_precache_queue{};
		std::uint64_t m_first_tick{};
		std::uint64_t m_precache_confirm_tick{};
		bool m_precache_queue_built{};
		bool m_precache_done{};
	};

	// Custom weapon model (settings::g_changer.weapon_models): .vmdl solto na
	// arma/faca viva e no modelo de HUD. Roda DEPOIS de guns/knives no FSN e so
	// troca a string do modelo — nao mexe em item id, fallback nem composite,
	// entao as invariantes do apply de skin continuam intocadas. A faca usa
	// owns( ) pra nao brigar pelo modelo (ver model_ok no knives.cpp).
	class weapon_models
	{
	public:
		void on_frame_stage_notify( );
		void on_level_shutdown( );

		// true = a arma esta com o modelo custom que NOS aplicamos
		[[nodiscard]] bool owns( std::uintptr_t weapon ) const;

		// modelo desejado pra este def (um por tipo de arma/faca)
		[[nodiscard]] static std::string desired_for( std::int16_t def_index );

	private:
		struct state
		{
			std::uintptr_t weapon{};
			std::string original{};
			std::string applied{};
			std::uint64_t retry_tick{};
		};

		void apply_hud( std::uintptr_t pawn, std::uint64_t now );

		std::unordered_map<std::uint32_t, state> m_states{};
		// HUD entity -> proximo SetModel permitido
		std::unordered_map<std::uintptr_t, std::uint64_t> m_hud_retry{};
		// O HUD e reciclado entre armas e nem sempre o jogo troca o modelo no
		// swap. Tudo que ja aplicamos fica aqui, pra reconhecer custom vazado
		// num HUD cuja arma ligada nao tem custom e devolver o dela.
		std::unordered_set<std::string> m_our_paths{};
		std::uint64_t m_apply_tick{};
		bool m_pending_confirm{};
		std::uint64_t m_last_log{};
	};

	class gloves
	{
	public:
		void on_frame_stage_notify( );
		void update_player(const systems::local::snapshot& local, const settings::changer::skin_map_field::map_type& skins);
		void on_level_shutdown( ) { this->reset( ); }

	private:
		bool m_remote{};
		// Cor custom nao vive no item view da luva. Sem este snapshot, ligar
		// custom colors no menu bate como "ja aplicado" e o composite nao remonta.
		bool m_last_custom_colors{};
		std::uint32_t m_last_colors[ settings::changer::applied_skin::k_max_colors ]{};
		std::chrono::steady_clock::time_point m_last_tint_update{};

		// Cache-buster do composite (2026-08-29): o tint de luva e aplicado na
		// resolucao de params do material composto (paintkit_colors), mas o
		// composite e cacheado por (kit, seed, wear) — mudar SO a cor reusa o
		// material antigo e o tint nunca re-resolve. Um epsilon de wear por
		// geracao (imperceptivel, <=4e-3) forca chave nova a cada mudanca.
		// Epsilon so participa com custom_colors ON; OFF escreve o wear exato,
		// que so existe em materiais sem tint.
		std::uint64_t m_tint_generation{};

		[[nodiscard]] float effective_wear( const settings::changer::applied_skin& skin ) const;
		void bump_tint_generation( );

		struct original_state
		{
			std::uint16_t def_index{};
			std::uint64_t item_id{};
			std::uint32_t id_high{};
			std::uint32_t id_low{};
			std::uint32_t account_id{};
			bool restore_custom_material{};
			bool initialized{};
			bool disallow_soc{};
			bool captured{};
		};

		struct attribute_state
		{
			float value{};
			bool present{};
		};

		[[nodiscard]] bool capture_original( std::uintptr_t item_view );
		[[nodiscard]] bool read_paint_attributes( std::uintptr_t item_view, std::array<attribute_state, 3>& attributes ) const;
		[[nodiscard]] bool restore_paint_attributes( std::uintptr_t item_view ) const;
		[[nodiscard]] bool paint_attributes_match( std::uintptr_t item_view, const settings::changer::applied_skin& skin ) const;
		void apply( std::uintptr_t pawn, std::uintptr_t item_view, int team, const econ_item_system::item_def& def, const settings::changer::applied_skin& skin, std::uint32_t account_id );
		void restore( std::uintptr_t pawn, std::uintptr_t item_view, int team );
		void refresh( std::uintptr_t pawn, std::uintptr_t item_view, int team ) const;
		void reset( );

		original_state m_original{};
		life_state m_life{};
		std::uint32_t m_loadout_seen{}; // loadout_refresh_due
		bool m_force_refresh{};
		std::array<attribute_state, 3> m_original_attributes{};
		std::uintptr_t m_tracked_pawn{};
		bool m_overridden{};

		// neverwin (sub_180294E60): luva do mundo (handle em m_flNextSprayDecalTime+8)
		// sumida com a flag de reaplicar ja consumida = luva invisivel (o body group
		// esconde a padrao). Pede a flag de novo, <=10x a cada 500 ms, vivo OU morto.
		void keep_world_gloves( std::uintptr_t pawn, bool alive );
		std::chrono::steady_clock::time_point m_world_gloves_next{};
		int m_world_gloves_requests{};
		std::uint32_t m_world_gloves_logged{ 0xFFFFFFFEu };
		int m_world_gloves_logged_flag{ -1 };
		int m_world_gloves_logged_alive{ -1 };
	};

	// ─── contadores de composite do owner da arma ────────────────────────────
	// O helper de regen (weapon_update_skin) pula o build calado quando o modelo
	// nao resolveu, o manager e nulo ou a flag global esta off. Os dois contadores
	// (materiais vivos / builds em andamento) zerados = arma com visual default.
	// false = pattern sumiu ou offsets fora do esperado: checagem desligada.
	[[nodiscard]] bool composite_counts( std::uintptr_t weapon, int& live, int& building );
	[[nodiscard]] bool composite_stamp( std::uintptr_t weapon, float& stamp );

	class guns
	{
	public:
		void refresh_restored(std::uintptr_t weapon, int paint);
		void on_frame_stage_notify( );
		void update_player(const systems::local::snapshot& local, const settings::changer::skin_map_field::map_type& skins, std::span<const std::uint32_t> remote_handles = {});
		void on_level_shutdown( );

	private:
		bool m_remote{};
		void stamp( std::uintptr_t weapon, std::uintptr_t iv, const settings::changer::applied_skin* skin, std::uint32_t account_id );
		// false = rebuild adiado (lista de atributos ainda incompleta); refresh fica pendente
		[[nodiscard]] bool apply( std::uintptr_t weapon, std::uintptr_t iv, std::uint32_t handle, std::uint32_t active_handle, std::uintptr_t pawn, const settings::changer::applied_skin* skin, std::uint32_t account_id, bool rebuild );

		// ── estado real da arma (inventario) ────────────────────────────────
		// Igual faca/luva: antes do PRIMEIRO carimbo guarda o item como o jogo
		// entregou. Entrada removida do menu = devolve isso e a arma volta a
		// mostrar a skin real do inventario (nao fica com faux id/fallback).
		struct original_state
		{
			std::uint64_t item_id{};
			std::uint32_t id_high{};
			std::uint32_t id_low{};
			std::uint32_t account_id{};
			bool initialized{};
			bool restore_custom_material{};
			bool disallow_soc{};
			int paint_kit{};
			int seed{};
			float wear{};
			int stattrak{};
			cosmetics::saved_attributes attributes{};
			bool attributes_ok{};
		};

		void capture_original( std::uint32_t handle, std::uintptr_t weapon, std::uintptr_t iv );
		// false = adiado (swap recente / owner sem composite); tenta de novo no proximo frame
		[[nodiscard]] bool restore( std::uint32_t handle, std::uintptr_t weapon, std::uintptr_t iv, std::uint32_t active_handle, std::uintptr_t pawn );
		std::unordered_map<std::uint32_t, original_state> m_originals{};

		// Vigia do composite (contadores vivo/building): arma com kit e composite
		// vazio = arma sem skin na tela. Confere a guardada logo depois de cada
		// rebuild nosso e a da mao o tempo todo; sem teto, so espacamento.
		struct composite_watch
		{
			std::chrono::steady_clock::time_point rebuilt_at{};
			std::chrono::steady_clock::time_point empty_since{};
			std::chrono::steady_clock::time_point building_since{}; // building>0 continuo (job travado nunca entrega)
			std::chrono::steady_clock::time_point next_try{};
			std::chrono::steady_clock::time_point hud_empty_since{};
			std::chrono::steady_clock::time_point last_hud_log{};
			// HUD com composite vivo mas mais velho que o da arma (rebuild com a arma
			// na mao): o jogo so recopia no deploy. Limpa o HUD 1x por carimbo da arma.
			std::chrono::steady_clock::time_point hud_stale_since{};
			float hud_synced_stamp{ -1.f };
			// mesh group (legacy=2 / body=1) da arma e do HUD conferido com a arma na mao
			std::chrono::steady_clock::time_point mesh_next_fix{};
			// Arma na mao: carimbo do composite desde o deploy (hand_epoch = m_active_since).
			// Composite novo COM a arma na mao = o HUD recopia (o deploy faz isso sozinho).
			std::chrono::steady_clock::time_point hand_epoch{};
			std::chrono::steady_clock::time_point hand_rebuilt_at{};
			float hand_stamp{ -1.f };
			bool hand_rebuilt{};
			float hand_diag[ 9 ]{}; // ultimo estado logado (hand state)
			bool confirm_pending{}; // rebuild nosso ainda nao provou que montou
			int failures{};         // rebuilds seguidos que terminaram vazios
			// vCompMat do kit caiu no missing_paintkit (vcompmat_watch): remonta
			// com a arma na mao; <=3 por minuto (neverwin: 3 a cada 600 ms)
			std::chrono::steady_clock::time_point fallback_due{};
			std::chrono::steady_clock::time_point fallback_window{};
			int fallback_tries{};
		};
		std::unordered_map<std::uint32_t, composite_watch> m_composite_watch{};
		// eventos de fallback ja lidos (vcompmat_watch::sequence) e os deste frame
		std::uint32_t m_fallback_seen{};
		std::vector<vcompmat_watch::event> m_fallback_events{};
		// Diag do deploy: estado do composite da arma e do HUD dela 300 ms e
		// 1,2 s depois de cada troca (cinza/sem skin na troca primaria<->pistola).
		struct deploy_probe
		{
			std::uint32_t handle{};
			std::chrono::steady_clock::time_point since{};
			int stage{};
		};
		deploy_probe m_deploy_probe{};
		// handles carimbados (sem rebuild) enquanto a mudanca de loadout espera o refresh
		std::vector<std::uint32_t> m_loadout_stamped{};
		struct loadout_diag
		{
			int live{ -1 };
			int building{ -1 };
			float stamp{ -1.f };
		};
		std::chrono::steady_clock::time_point m_loadout_diag_from{};
		loadout_diag m_loadout_diag_last{};
		[[nodiscard]] std::uintptr_t find_hud_for_weapon( std::uintptr_t pawn, std::uint32_t handle );
		// frames em que o rebuild foi adiado esperando a lista de atributos
		std::unordered_map<std::uint32_t, int> m_attribute_waits{};
		// reparos de paint perdido na lista de atributos (count, inicio da janela de 1 min)
		std::unordered_map<std::uint32_t, std::pair<int, std::chrono::steady_clock::time_point>> m_paint_repairs{};
		std::chrono::steady_clock::time_point m_next_paint_check{};
		// handle -> quando conferir de novo o material depois de um rebuild (arma na mao)
		std::unordered_map<std::uint32_t, std::pair<std::chrono::steady_clock::time_point, int>> m_followups{}; // (quando, estagio 0/1)
		std::uint32_t m_active_tracked{};
		std::chrono::steady_clock::time_point m_active_since{};
		// force = limpa mesmo com job em voo (so o vigia, depois de k_build_stuck)
		void rebuild_paint( std::uintptr_t weapon, std::uint32_t handle, std::uint32_t active_handle, std::uintptr_t pawn, const econ_item_system::paint_kit* pk, bool force = false );
		// Rebuild pedido com job de composite em voo (neverwin): espera o job
		// entregar em vez de limpar por cima. handle -> (desde, paint kit)
		std::unordered_map<std::uint32_t, std::pair<std::chrono::steady_clock::time_point, int>> m_deferred_paint{};
		void update_view_model( std::uintptr_t pawn, const econ_item_system::paint_kit* pk );
		[[nodiscard]] std::uintptr_t find_hud_model_weapon( std::uintptr_t pawn );
		void clear_hud_icon( std::uintptr_t iv );
		void schedule_hud_clear( std::uintptr_t iv );
		void process_hud_clear( );

		// C4 plantada (C_PlantedC4 tem m_AttributeManager proprio; o OnDataChanged
		// dela, vtable[13], chama o mesmo regen de composite das armas com esse
		// item view). So a bomba com item da NOSSA conta recebe os stickers.
		void update_planted_c4( const settings::changer::skin_map_field::map_type& skins, std::uint32_t account_id );
		std::uintptr_t m_planted{};
		std::optional<settings::changer::applied_skin> m_planted_applied{};
		std::chrono::steady_clock::time_point m_planted_next{};

		std::uint32_t m_last_active_handle{};
		// ⚠️ Guarda a skin INTEIRA, nao so o paint_kit_id: com so o kit no cache,
		// mudar wear/seed/stattrak no menu batia como "ja aplicado" e nunca
		// reaplicava — os sliders pareciam nao fazer nada.
		std::unordered_map<std::uint32_t, settings::changer::applied_skin> m_applied_weapons{};
		// paintkit_colors::pattern_generation visto: textura recolorida nova
		// invalida o cache das armas com custom colors (remonta o composite)
		std::uint32_t m_pattern_generation{};
		std::unordered_map<std::uint32_t, material_refresh> m_material_refresh{};
		life_state m_life{};
		std::uint32_t m_loadout_seen{}; // loadout_refresh_due
		std::vector<std::uint32_t> m_weapon_handles{};
		void clear_weapon_state( );
		std::uintptr_t m_pending_hud_iv{};
		std::chrono::steady_clock::time_point m_hud_clear_time{};
		std::chrono::steady_clock::time_point m_last_drift_log{};

		// ── chaveiro diferido ────────────────────────────────────────────────
		// O charm nao entra no composite: e entidade separada. Se o id ficar no
		// item view durante o rebuild de material, o jogo monta o material sem ele
		// e nada aparece. Entao o apply zera o id e enfileira aqui; a passada
		// seguinte restaura o id, recria a entidade e invalida o addon do HUD.
		struct pending_keychain
		{
			std::uintptr_t weapon{};
			std::uintptr_t item_view{};
			int id{};
			std::chrono::steady_clock::time_point due{};
		};

		std::unordered_map<std::uint32_t, pending_keychain> m_pending_keychains{};
		std::unordered_map<std::uint32_t, int> m_applied_keychains{};

		void queue_keychain( std::uint32_t handle, std::uintptr_t weapon, std::uintptr_t iv, int id );
		void process_keychains( std::uintptr_t pawn );
	};

	class knives
	{
	public:
		void on_inspect_input( std::uint64_t buttons );
		void reconcile_inspection( );
		void trace_inspection_phase( const char* phase );
		void on_level_shutdown( );
		void refresh_restored(std::uintptr_t weapon, std::uintptr_t iv, std::uint16_t def, int paint);
		void on_frame_stage_notify( );
		void update_player(const systems::local::snapshot& local, const settings::changer::skin_map_field::map_type& skins, std::span<const std::uint32_t> remote_handles = {});

	private:
		bool m_remote{};
		// Snapshot das cores custom já aplicadas. A guarda da faca compara contra o
		// ESTADO DO JOGO, e cor custom não vive lá — sem isto, mudar a cor no menu
		// não reaplicava e só entrava no respawn (quando o material é remontado).
		bool m_last_custom_colors{};
		std::uint32_t m_last_colors[ settings::changer::applied_skin::k_max_colors ]{};
		std::uint32_t m_last_pattern_generation{};
		std::uint32_t m_last_paint_stamp{}; // skin_paint::kit_stamp do kit no ultimo build

		struct original_state
		{
			std::uint16_t def_index{};
			std::uint64_t item_id{};
			std::uint32_t id_high{};
			std::uint32_t id_low{};
			std::uint32_t account_id{};
			bool initialized{};
			bool disallow_soc{};
			int paint_kit{};
			int seed{};
			float wear{};
			int stattrak{};
			bool captured{};
		};

		void capture_original( std::uintptr_t weapon, std::uintptr_t iv );
		void stamp( std::uintptr_t weapon, std::uintptr_t iv, const econ_item_system::item_def* def, const settings::changer::applied_skin* skin, std::uint32_t account_id );
		bool apply( std::uintptr_t weapon, std::uintptr_t iv, const econ_item_system::item_def* def, const settings::changer::applied_skin* skin, std::uint32_t account_id, std::uintptr_t active_weapon, std::uintptr_t pawn, bool rebuild_model, bool rebuild_paint );
		void restore( std::uintptr_t weapon, std::uintptr_t iv, std::uintptr_t active_weapon, std::uintptr_t pawn );
		void update_model( std::uintptr_t weapon, std::uintptr_t iv, std::uint16_t def_index );
		void update_view_model( std::uintptr_t pawn, const econ_item_system::paint_kit* pk );
		[[nodiscard]] std::uintptr_t find_hud_model_weapon( std::uintptr_t pawn );
		void rebuild_paint( std::uintptr_t weapon, std::uintptr_t active_weapon, std::uintptr_t pawn, const econ_item_system::paint_kit* pk );
		// Re-impoe body/body_legacy (mesh group) na faca e no HUD ligado a ela
		// quando um SetModel posterior ao rebuild zerou a mascara (ver knives.cpp).
		void enforce_mesh_group( std::uintptr_t pawn, std::uint32_t active_handle );
		void clear_hud_icon( std::uintptr_t iv );
		void schedule_hud_clear( std::uintptr_t iv );
		void process_hud_clear( );

		original_state m_original{};
		std::chrono::steady_clock::time_point m_last_mesh_log{};
		std::chrono::steady_clock::time_point m_last_mesh_diag_world{}, m_last_mesh_diag_hud{};
		std::uint32_t m_last_active_handle{};
		std::uintptr_t m_tracked_pawn{};
		std::uint32_t m_tracked_handle{};
		std::uint16_t m_applied_definition{};
		settings::changer::applied_skin m_applied_skin{};
		bool m_model_ready{};
		bool m_paint_pending{}; // troca pediu pintura que ainda nao saiu (ver selection_ok)
		std::string m_model_path{};
		std::chrono::steady_clock::time_point m_last_model_log{};
		life_state m_life{};
		std::uint32_t m_loadout_seen{}; // loadout_refresh_due
		material_refresh m_material_refresh{};
		// rebuild confirmado pelos contadores do composite (so faca ativa):
		// vazio estavel ou building travado = remonta, sem teto, so espacamento
		int m_material_retries{};
		std::chrono::steady_clock::time_point m_composite_empty_since{};
		std::chrono::steady_clock::time_point m_composite_building_since{};
		std::chrono::steady_clock::time_point m_composite_next_try{};
		std::uint32_t m_active_tracked{};
		std::chrono::steady_clock::time_point m_active_since{};
		bool m_overridden{};
		std::uintptr_t m_pending_hud_iv{};
		std::chrono::steady_clock::time_point m_hud_clear_time{};
		std::chrono::steady_clock::time_point m_last_drift_log{};
		void trace_inspection( std::uintptr_t weapon );
		struct inspection_trace
		{
			std::uint32_t handle{};
			std::uint16_t activity{};
			float stamp{};
			unsigned changes{}, rewinds{};
			std::chrono::steady_clock::time_point last_log{};
		} m_inspection_trace{};
		struct inspection_input
		{
			std::uintptr_t pawn{};
			std::uint32_t handle{};
			bool held{};
			std::chrono::steady_clock::time_point sampled{};
		} m_inspection_input{};
		std::chrono::steady_clock::time_point m_last_inspect_fix_log{};
		struct inspection_progress
		{
			bool active{};
			float start{};
			std::uint16_t activity{};
			float stamp{};
		} m_inspection_progress{};
		struct inspection_diagnostics
		{
			std::uint64_t buttons{};
			unsigned presses{}, releases{};
			bool input_seen{};
			struct sample
			{
				std::uint16_t activity{}, definition{};
				float stamp{}, cancel{};
				bool loop{}, pending{}, held{}, input_valid{};
				std::uint64_t buttons{};
				unsigned presses{}, releases{};
				bool operator==( const sample& ) const = default;
			} last{};
			bool initialized{};
			unsigned emitted{}, suppressed{};
			std::chrono::steady_clock::time_point window{};
		} m_inspection_diagnostics{};
	};

} // namespace features::changer
