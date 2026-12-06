#include <intrin.h>
#include <pch/pch.hpp>
#include <core/features/changer/random_loadout.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/hooking/hooking.hpp>
#include <utilities/logging/logging.hpp>
#include <core/features/preview/preview_panorama.hpp>
#include <core/features/preview/preview_item.hpp>
#include <core/features/preview/progress.hpp>
#include <core/features/preview/viewport.hpp>
#include <core/features/preview/custom_model.hpp>
#include <core/features/preview/comparison_model.hpp>
#include <core/features/changer/changer.hpp>
#include <core/features/changer/loadout.hpp>
#include <core/features/changer/equipment.hpp>
#include <core/features/changer/loadout_script.hpp>
#include <core/systems/systems.hpp>
#include <core/player_vote.hpp>
#include <protection/game_addresses.hpp>

#include <d3d11.h>

namespace features::preview::panorama {

	namespace detail {

		constexpr const char* k_panel_id_prefix{ "amphs_model_preview" };
		constexpr const char* k_texture_name_prefix{ "amphs_model_preview_texture" };

		// O painel do Panorama e renderizado com pin-fov vertical: a proporcao DELE
		// decide o enquadramento. Personagem em pe pede retrato; arma deitada pede
		// paisagem. Com um unico 4:3 pra tudo, o agente saia minusculo no meio e a
		// arma vinha com metade do chao do mapa vanity em volta.
		constexpr std::uint32_t k_panel_width{ 1024 };
		constexpr std::uint32_t k_panel_height{ 768 };
		constexpr std::uint32_t k_player_panel_width{ 640 };
		constexpr std::uint32_t k_player_panel_height{ 1024 };

		// Se o menu esquecer de fechar o preview, o painel morre sozinho.
		constexpr auto k_request_timeout = std::chrono::milliseconds{ 5000 };

		// O painel recem-criado desenha a arma base por alguns frames enquanto o
		// composite dele e montado. Captura o SRV na hora, mas so publica depois
		// desse aquecimento — senao a troca de skin pisca o modelo sem pintura.
		constexpr auto k_simple_swap_warmup = std::chrono::milliseconds{ 170 };
		constexpr auto k_complex_swap_warmup = std::chrono::milliseconds{ 340 };

		// Fallback da comparacao: quando o par (lado oculto + modelo compartilhado)
		// nao fecha nesse tempo, publica so o lado VISIVEL (single) em vez de deixar
		// o spinner pra sempre. O pareamento normal fecha em ~1 s; 2,5 s nao dispara
		// a toa. Motivo (2026-11-02): gate=pair_model eterno em partida — o hook de
		// chams nao casava os dois lados do preview player, e single e bem melhor que
		// spinner. Ver [[amphs-preview-root-probe]].
		constexpr auto k_comparison_fallback = std::chrono::milliseconds{ 2500 };

		// DeleteAsync aposenta a cena de forma assincrona. Segura o slot do item
		// temporario por essa carencia: reusar cedo faz a cena velha e a nova
		// disputarem o mesmo id.
		constexpr auto k_simple_retire_grace = std::chrono::milliseconds{ 100 };
		constexpr auto k_complex_retire_grace = std::chrono::milliseconds{ 220 };

		// O construtor do preview player e capturado 0x23 bytes adiante quando o
		// pattern principal falha (validado: as duas assinaturas caem na mesma
		// funcao, distantes exatamente 0x23).
		constexpr std::ptrdiff_t k_preview_player_ctor_fallback_back{ 0x23 };

		struct panorama_ui_panel;
		struct panorama_ui_engine;

		struct panorama_panel_2d
		{
			const void* vmt{};
			panorama_ui_panel* ui_panel{};
		};

		using run_script_t = void ( __fastcall* )( panorama_ui_engine*, panorama_ui_panel*, const char*, const char*, std::uint64_t );
		using create_render_targets_t = void ( __fastcall* )( void* );
		using acquire_layer_rt_t = void* ( __fastcall* )( void*, void* );
		using preview_player_ctor_t = void* ( __fastcall* )( void*, void*, void*, void* );
		using preview_sticker_in_panel_t = void ( __fastcall* )( void*, const char*, int, void* );
		using release_composite_materials_t = void ( __fastcall* )( void*, bool );

		hooking::jmp g_create_render_targets_hook{};
		hooking::jmp g_acquire_layer_rt_hook{};
		hooking::jmp g_preview_player_ctor_hook{};
		hooking::jmp g_preview_sticker_hook{};
		bool g_loadout_bridge_available{};
		bool g_loadout_bridge_armed{};

		release_composite_materials_t g_release_composite_materials{};

		ID3D11Device* g_device{};
		ID3D11DeviceContext* g_context{};

		panorama_ui_engine** g_ui_engine{};
		panorama_panel_2d** g_main_menu_panel{};
		panorama_panel_2d** g_hud_panel{};
		run_script_t g_run_script{};

		std::atomic_bool g_initialized{ false };
		std::atomic<preview::status> g_status{ preview::status::uninitialized };

		// Tamanho do slot pedido pela UI. O painel do Panorama e criado com essa
		// proporcao — ver o comentario em preview.hpp.
		// ── qual raiz do Panorama usar ───────────────────────────────────────
		// 0 = automatico (HUD em partida, menu fora), 1 = forca HUD, 2 = forca menu.
		// Existe porque no menu inicial nenhuma layer nossa era criada: se o painel
		// nao compoe numa raiz, o sistema troca sozinho pra outra e registra no log
		// qual funcionou — em vez de eu ficar chutando qual ponteiro esta certo.
		std::atomic_int g_root_preference{ 0 };

		// Ultima raiz que REALMENTE compos. O criterio automatico (tem local pawn
		// -> HUD) errava no menu inicial: o log mostrou 'auto' falhando junto com
		// 'hud' e so a raiz do menu compondo. Em vez de adivinhar o sinal certo de
		// "estou em partida", o preview passa a confiar no que ja funcionou.
		std::atomic_int g_root_known_good{ 0 };

		// ── sonda de raiz ────────────────────────────────────────────────────
		// Em partida a raiz que pinta MUDA com o menu do jogo: ESC/loadout aberto
		// = so a raiz do menu pinta (HUD escondido); fechado = so o HUD. O recuo
		// acima so descobre isso depois de 3-8 s de candidato morto (log de
		// 2026-10-21 13:54:40->47: 7 s na HUD com o loadout aberto, menu compos
		// em 0,26 s). Cada raiz ganha um painel de 4 px com composition layer
		// nomeada e never-cache: o acquire do RT dispara todo frame em que a raiz
		// pinta, entao a batida diz qual raiz esta viva AGORA.
		constexpr const char* k_root_probe_hud{ "amphs_root_probe_hud" };
		constexpr const char* k_root_probe_menu{ "amphs_root_probe_menu" };
		constexpr auto k_root_probe_fresh = std::chrono::milliseconds{ 250 };
		constexpr auto k_root_probe_alive = std::chrono::seconds{ 2 };
		constexpr auto k_root_probe_settle = std::chrono::milliseconds{ 400 };
		std::atomic_bool g_root_probe_armed{ false };
		std::atomic<std::chrono::steady_clock::rep> g_root_probe_beat[ 2 ]{}; // 0 = hud, 1 = menu
		std::atomic_int g_root_probe_choice{ 0 }; // ultima decisao (1 hud, 2 menu)
		std::chrono::steady_clock::time_point g_root_probe_armed_at{};
		std::chrono::steady_clock::time_point g_root_probe_refresh{};

		// ── supersample do painel ────────────────────────────────────────────
		// A textura do preview tem exatamente o tamanho do slot em pixels; sem
		// supersample qualquer zoom serrilha. Renderizar maior resolve, mas ja
		// quebrou a composition layer uma vez (2026-09-08): passou de um certo
		// tamanho, o Panorama parou de realizar a layer e ficou em retry infinito.
		//
		// Por isso e uma ESCADA com queda automatica: comeca no melhor, e se a
		// geracao nao compor em 3 s desce um degrau sozinha. O usuario nunca fica
		// com preview morto, e o degrau que funcionou fica travado na sessao.
		// 4x smooths thin geometry and sticker edges in the small weapon modal.
		// render_viewport caps the long edge at 2048 and preserves framing; the
		// existing recovery ladder still falls back if composition fails.
		constexpr float k_supersample_ladder[ ]{ 4.0f, 2.0f, 1.5f, 1.25f, 1.0f };

		std::atomic_int g_supersample_step{ 0 };

		// Raizes tentadas desde o ultimo sucesso. Existe porque a ordem de recuo
		// estava errada: quando o usuario entra numa partida a raiz do menu para de
		// servir, e a escada de supersample era derrubada inteira antes de tentar a
		// raiz — que era o problema real. Resultado: qualidade travada em 1x pra
		// sempre, porque a escada so descia.
		std::atomic_int g_roots_tried{ 0 };
		// Melhor degrau que JA compos nesta sessao. A escada precisa poder subir
		// de volta: se ela so descesse, uma queda causada por outro motivo (troca
		// de raiz ao entrar em partida) deixaria a qualidade travada no minimo pro
		// resto da sessao, que foi exatamente o que aconteceu.
		std::atomic_int g_supersample_best{ -1 };
		std::atomic_bool g_supersample_locked{ false };

		[[nodiscard]] inline float current_supersample( )
		{
			const auto step = std::clamp( g_supersample_step.load( std::memory_order_acquire ),
				0, static_cast< int >( std::size( k_supersample_ladder ) ) - 1 );

			return k_supersample_ladder[ step ];
		}
		std::chrono::steady_clock::time_point g_build_started{};

		std::atomic<std::uint32_t> g_requested_vp_w{ 0 };
		std::atomic<std::uint32_t> g_requested_vp_h{ 0 };
		std::uint32_t g_applied_vp_w{};
		std::uint32_t g_applied_vp_h{};
		std::uint32_t g_build_vp_w{};
		std::uint32_t g_build_vp_h{};

		std::atomic<std::uint16_t> g_requested_def{ 0 };
		std::atomic<preview::presentation> g_requested_mode{ preview::presentation::weapon };
		std::atomic<std::chrono::steady_clock::rep> g_last_request{ 0 };

		// painel estavel (o que esta na tela)
		panorama_ui_panel* g_current_context{};
		std::uint16_t g_applied_def{};
		std::uint64_t g_applied_item_id{};
		std::uint64_t g_applied_revision{};
        std::string g_applied_model_path;
        bool g_applied_custom_model{};
        std::string g_build_model_path;
        bool g_build_custom_model{};
        std::atomic_bool g_custom_model_ready{true};
        std::atomic<void*> g_custom_panel{nullptr};
        // Entidade C_CSGO_PreviewModel do painel de ARMA atual (o do card de
        // preview do item ESP pinta essa entidade com o chams da classe). So
        // comparado por igualdade no hook de chams, nunca desreferenciado la.
        std::atomic<std::uintptr_t> g_weapon_preview_entity{};
        // Par invisivel|visivel do card PREVIEW (dois MapItemPreviewPanel, como
        // o par de player): paineis vindos do probe 'amphs_wcompare:' e as
        // entidades resolvidas na thread do jogo. [0] = invisivel, [1] = visivel.
        std::atomic<void*> g_weapon_compare_panels[2]{};
        std::atomic<std::uintptr_t> g_weapon_compare_entities[2]{};
        std::uintptr_t g_custom_applied_entity{};
        unsigned g_custom_weapon_log_stage{};
        std::chrono::steady_clock::time_point g_custom_confirmed_at{};
        std::atomic_uint64_t g_custom_failure_revision{};
        std::atomic<preview::status> g_custom_failure{preview::status::custom_model_unavailable};
        std::atomic_uint64_t g_hidden_revision{}, g_presented_revision{};
        bool g_last_request_custom{}; // present thread only

		std::atomic_bool g_edit_in_flight{false};
		std::atomic<std::chrono::steady_clock::rep> g_edit_started{0};
		bool g_applied_complex{};
		preview::presentation g_applied_mode{ preview::presentation::weapon };

		std::uint64_t g_panel_session_id{};
		char g_current_panel_id[ 96 ]{};
		std::atomic_bool g_panel_active{ false };
		std::atomic_bool g_current_panel_parked{ false };

		// candidato escondido
		panorama_ui_panel* g_build_context{};
		char g_build_panel_id[ 96 ]{};
		char g_build_texture_name[ 96 ]{};
		std::uint16_t g_build_def{};
		std::uint64_t g_build_item_id{};
		std::atomic_uint64_t g_build_revision{ 0 };
		bool g_build_complex_value{};
		preview::presentation g_build_mode{ preview::presentation::weapon };
		std::atomic_bool g_build_complex{ false };
		std::atomic_bool g_build_active{ false };
		std::atomic_bool g_build_promoted{ false };

		std::chrono::steady_clock::time_point g_retire_release_at{};

		std::atomic_bool g_freeze_requested{ false };
		std::atomic_bool g_freeze_complete{ false };
		std::atomic_bool g_reset_frame_requested{ false };

		std::atomic_uint32_t g_active_generation{ 0 };

		// ResourceBinding_t* cru. O Panorama e dono do strong handle; nunca mexemos
		// no refcount dele, so seguimos a cadeia curta ate o SRV do D3D11.
		std::atomic<void*> g_preview_binding{ nullptr };

		// Ao contrario do binding, o SRV publicado e refcontado POR NOS.
		std::atomic<ID3D11ShaderResourceView*> g_current_texture{ nullptr };
		std::atomic_uint32_t g_current_width{ 0 };
		std::atomic_uint32_t g_current_height{ 0 };
		std::atomic<preview::presentation> g_published_mode{ preview::presentation::weapon };
		std::atomic_bool g_published_valid{ false };

		std::atomic_bool g_requested_comparison{ false };
		std::atomic_bool g_build_comparison{ false };
		bool g_applied_comparison{};
		std::atomic_bool g_published_comparison{ false };

		// ── posicionamento nativo (modo "aplicar adesivo" do CS2) ────────────
		// RE do client.dll 2026-10-03 (ver memoria cs2-sticker-placement-re):
		// CUI_Item3dPanel +0x810 modo adesivo, +0x812 algum modo de aplicacao,
		// +0x824 posicao (vec2), +0x838 rotacao (graus); vtable [15] mouse down,
		// [16] mouse up, [19] roda, [20] mouse move(panel, x, y). O arrasto le o
		// cursor REAL da janela (delta desde o down), entao basta entregar os
		// eventos. Codificado: modo | (slot + 1) << 8; 0 = desligado.
		std::atomic_int g_requested_placement{ 0 };
		std::atomic_int g_build_placement{ 0 };
		int g_applied_placement{};

		constexpr std::ptrdiff_t k_item_panel_sticker_mode{ 0x810 };
		constexpr std::ptrdiff_t k_item_panel_any_apply_mode{ 0x812 };
		constexpr std::ptrdiff_t k_item_panel_place_offset{ 0x824 };
		constexpr std::ptrdiff_t k_item_panel_drag_delta{ 0x81C };   // arrasto em andamento (soma no +0x824 ao soltar)
		constexpr std::ptrdiff_t k_item_panel_place_rotation{ 0x838 };
		constexpr int k_item_panel_vt_mouse_down{ 15 };
		constexpr int k_item_panel_vt_mouse_up{ 16 };
		constexpr int k_item_panel_vt_mouse_wheel{ 19 };
		constexpr int k_item_panel_vt_mouse_move{ 20 };

		struct placement_event_t
		{
			preview::pointer_event type{};
			float x{};
			float y{};
			int wheel{};
		};

		std::mutex g_placement_mutex{};
		std::vector<placement_event_t> g_placement_events{};   // menu -> jogo
		bool g_placement_seed_pending{};
		float g_placement_seed[ 3 ]{};                          // x, y, rotacao
		preview::placement_result g_placement_out{};            // jogo -> menu

		// so a thread do jogo
		// Chaveiro: o modo nativo pica o ponto 3D sob o cursor na GPU
		// (CMouseTraceCoordReadback) com o cursor do INPUT em pixel da janela.
		// Gancho no GetCursorPos do input system que so troca o valor quando o
		// chamador e o picking (endereco de retorno) e o modo chaveiro esta on:
		// devolve o pixel do NOSSO preview na imagem do painel.
		hooking::jmp g_pick_cursor_hook{};
		std::uintptr_t g_pick_cursor_return{};
		std::atomic<float> g_pick_px{ 0.f };
		std::atomic<float> g_pick_py{ 0.f };
		std::atomic_bool g_pick_valid{ false };
		std::atomic_uint32_t g_pick_overrides{ 0 };

		void* g_placement_seeded_panel{};
		// O alocador do Panorama reusa endereco: painel NOVO no mesmo ponteiro
		// passava por "ja semeado" e nascia em 0/0. A serie conta as capturas.
		std::uint32_t g_placement_seeded_serial{};
		bool g_placement_touched{};
		bool g_placement_dragging{};
		int g_placement_last_encoded{};
		float g_placement_drag_start[ 2 ]{};
		std::chrono::steady_clock::time_point g_placement_last_log{};

		// bits 0..7 modo, 8..15 slot + 1, 16..23 Index do StickerMarkup + 1 (a
		// referencia do offset; sem ela vale o proprio slot)
		[[nodiscard]] constexpr int encode_placement( preview::placement mode, int slot, int schema = -1 )
		{
			return mode == preview::placement::none || slot < 0 ? 0
				: static_cast< int >( mode ) | ( ( slot + 1 ) & 0xff ) << 8 | ( ( ( schema < 0 ? slot : schema ) + 1 ) & 0xff ) << 16;
		}
		std::atomic<std::uintptr_t> g_comparison_entities[2]{};
		std::atomic_uint32_t g_comparison_handles[2]{0xFFFFFFFFu, 0xFFFFFFFFu};
		preview::comparison_model g_comparison_model;
		std::atomic_uint32_t g_comparison_model_logged{};
		preview::comparison_model::owner comparison_primary_owner() {
			return {g_active_generation.load(std::memory_order_acquire),
				g_comparison_entities[1].load(std::memory_order_acquire),
				g_comparison_handles[1].load(std::memory_order_acquire)};
		}
		std::atomic<std::chrono::steady_clock::rep> g_comparison_captured_at{};
		std::mutex g_comparison_mutex;
		preview::frame g_occluded_staged{}, g_occluded_current{};
		std::uint32_t g_occluded_generation{};
		std::chrono::steady_clock::time_point g_occluded_staged_at{};

		void clear_occluded_staged( )
		{
			std::lock_guard lock{g_comparison_mutex};
			if (g_occluded_staged.texture) g_occluded_staged.texture->Release();
			g_occluded_staged = {};
			g_occluded_generation = 0;
			g_occluded_staged_at = {};
		}

		std::atomic<ID3D11ShaderResourceView*> g_staged_texture{ nullptr };
		std::atomic_uint32_t g_staged_width{ 0 };
		std::atomic_uint32_t g_staged_height{ 0 };
		std::atomic<std::chrono::steady_clock::rep> g_staged_at{ 0 };
		std::atomic_uint32_t g_staged_generation{ 0 };
		std::atomic_uint32_t g_promoted_generation{ 0 };

		std::atomic<float> g_rotation_x{ 0.0f };
		std::atomic<float> g_rotation_y{ 0.0f };
		std::atomic_bool g_rotation_dirty{ false };

		// Preview players sao client-only e nao aparecem na enumeracao normal de
		// entidades. So o mais recente interessa: os antigos sao destruidos/reusados
		// quando o modelo muda, e guardar historico acaba escrevendo em objeto morto.
		std::atomic<void*> g_preview_player{ nullptr };
		std::atomic<void*> g_preview_player_vtable{ nullptr };
		std::atomic_uint32_t g_preview_player_generation{ 0 };
		std::atomic<std::chrono::steady_clock::rep> g_preview_player_captured_at{ 0 };

		// Estado consumido so pela thread do jogo.
		std::uint32_t g_rotation_observed_generation{};
		void* g_rotation_scene_node{};
		float g_player_base_yaw{};
		bool g_player_base_yaw_valid{};

		constexpr auto k_rotation_min_settle = std::chrono::milliseconds{ 220 };
		constexpr auto k_rotation_stable = std::chrono::milliseconds{ 80 };
		constexpr auto k_rotation_zero_fallback = std::chrono::milliseconds{ 550 };
		constexpr float k_rotation_stable_epsilon{ 0.15f };

		std::chrono::steady_clock::time_point g_rotation_stable_since{};
		float g_rotation_stable_yaw{};
		bool g_rotation_stable_yaw_valid{};

		// -- diagnostico da captura de render target -------------------------
		// O log mostrou o preview parado em "aguardando textura de composicao":
		// o item nativo e criado, o painel e pedido, mas nenhum RT com o nosso
		// nome aparece. Estes contadores separam tres hipoteses: (a) o hook nao
		// roda, (b) roda mas nao le o nome do RT, (c) le nomes mas nunca o nosso
		// -- ai o problema esta na criacao do painel, nao na captura.
		std::atomic_uint32_t g_rt_calls{ 0 };
		std::atomic_uint32_t g_rt_named{ 0 };
		std::atomic_uint32_t g_rt_matched{ 0 };

		std::mutex g_rt_names_mutex{};
		std::vector<std::string> g_rt_names{};
		std::atomic<std::chrono::steady_clock::rep> g_rt_last_report{ 0 };

		// panel do sticker (CUI_Item3dPanel real)
		// ── painel do PLAYER (CUI_Player3dPanel) ─────────────────────────────
		// Capturado do mesmo jeito que o painel de item: o JS chama um metodo
		// nativo passando o painel, e o hook fica com o `this`. E o unico jeito
		// pratico de obter esse ponteiro — ele e heap, nao tem global pra
		// resolver por pattern, e a JS nao devolve ponteiro nenhum.
		//
		// Com ele da pra chamar GetBonePositionInPanelSpace, que projeta o osso
		// direto pro espaco do painel: sem matriz e sem ler bone array na mao.
		using get_bone_position_fn = void* ( __fastcall* )( void*, float*, const char* );

		hooking::jmp g_bone_position_hook{};
		std::atomic_bool g_bone_hook_ready{ false };

		// Ossos que o ESP do preview desenha. Consultados UMA vez por frame na
		// MAIN THREAD e publicados aqui; a render thread le so este snapshot e
		// nunca toca no ponteiro do painel.
		//
		// ⚠️ Isto nao e otimizacao, e correcao de use-after-free: o painel e
		// recriado varias vezes por segundo e o endereco chega a ser reciclado
		// (visto no log: 0x...e3b2000 aparecendo de novo 8 s depois). Chamar
		// GetBonePositionInPanelSpace num painel ja destruido crashava o jogo.
		constexpr const char* k_esp_bones[ ]
		{
			"head_0", "neck_0", "spine_1", "pelvis",
			"arm_upper_L", "arm_lower_L", "hand_L",
			"arm_upper_R", "arm_lower_R", "hand_R",
			"leg_upper_L", "leg_lower_L", "ankle_L",
			"leg_upper_R", "leg_lower_R", "ankle_R",
		};

		constexpr auto k_esp_bone_count = std::size( k_esp_bones );

		// u e v empacotados num unico uint64: leitura atomica sem rasgar entre
		// os dois eixos. ~0 = osso sem projecao valida neste frame.
		constexpr std::uint64_t k_bone_invalid{ ~0ull };

		std::atomic<std::uint64_t> g_bone_snapshot[ k_esp_bone_count ]{};
		std::atomic<void*> g_player_panel{ nullptr };
		std::atomic_bool g_player_panel_armed{ false };

		std::atomic<void*> g_item_3d_panel{ nullptr };
		std::atomic_uint32_t g_item_3d_panel_serial{ 0 };
		std::atomic_int g_capture_sticker_slot{ -1 };
		std::atomic_bool g_capture_armed{ false };
		std::atomic_bool g_zero_sticker_release_pending{ false };
		std::atomic_int g_last_effective_sticker_count{ 0 };
		std::atomic<std::uint16_t> g_last_sticker_def{ 0 };

		// ─── helpers de tempo ────────────────────────────────────────────────
		[[nodiscard]] inline std::chrono::steady_clock::rep now_rep( )
		{
			return std::chrono::steady_clock::now( ).time_since_epoch( ).count( );
		}

		[[nodiscard]] inline std::chrono::steady_clock::time_point from_rep( std::chrono::steady_clock::rep rep )
		{
			return std::chrono::steady_clock::time_point{ std::chrono::steady_clock::duration{ rep } };
		}

		[[nodiscard]] inline float normalize_yaw( float yaw )
		{
			while ( yaw > 180.0f )
			{
				yaw -= 360.0f;
			}

			while ( yaw < -180.0f )
			{
				yaw += 360.0f;
			}

			return yaw;
		}

		// ─── rotacao do preview player ───────────────────────────────────────
		// CUI_Player3dPanel nao tem SetRotation continuo. A saida e escrever o yaw
		// local do CGameSceneNode capturado no construtor e marcar dirty.
		struct scene_node_rotation
		{
			std::uintptr_t scene_node{};
			float local_yaw{};
			float absolute_yaw{};
			std::uint8_t dirty{};
		};

		[[nodiscard]] bool read_scene_node_rotation( void* entity, scene_node_rotation& out )
		{
			out = {};

			const auto base = reinterpret_cast< std::uintptr_t >( entity );
			const auto node = memory::safe_read<std::uintptr_t>( base + 0x330 );
			if ( !node.has_value( ) || !*node )
			{
				return false;
			}

			const auto local_yaw = memory::safe_read<float>( *node + 0xF4 );
			const auto absolute_yaw = memory::safe_read<float>( *node + 0xD8 );
			const auto dirty = memory::safe_read<std::uint8_t>( *node + 0x110 );

			if ( !local_yaw.has_value( ) || !absolute_yaw.has_value( ) || !dirty.has_value( ) )
			{
				return false;
			}

			out.scene_node = *node;
			out.local_yaw = *local_yaw;
			out.absolute_yaw = *absolute_yaw;
			out.dirty = *dirty;
			return true;
		}

		[[nodiscard]] bool write_scene_node_yaw( std::uintptr_t scene_node, float target_yaw )
		{
			if ( !scene_node )
			{
				return false;
			}

			return memory::safe_write<float>( scene_node + 0xF4, target_yaw )
				&& memory::safe_write<std::uint8_t>( scene_node + 0x110, 1 );
		}

		void reset_preview_player_capture( )
		{
			g_preview_player.store( nullptr, std::memory_order_release );
			g_preview_player_vtable.store( nullptr, std::memory_order_release );
			g_preview_player_captured_at.store( 0, std::memory_order_release );
			g_preview_player_generation.fetch_add( 1, std::memory_order_acq_rel );
		}

		void* __fastcall hk_preview_player_ctor( void* preview_player, void* a2, void* a3, void* a4 )
		{

			auto* result = g_preview_player_ctor_hook.call<void*>( preview_player, a2, a3, a4 );

			if ( preview_player )
			{
				const auto vtable = memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( preview_player ) );

				g_preview_player_vtable.store( vtable.has_value( ) ? reinterpret_cast< void* >( *vtable ) : nullptr, std::memory_order_release );
				g_preview_player.store( preview_player, std::memory_order_release );
				g_preview_player_captured_at.store( now_rep( ), std::memory_order_release );
				g_preview_player_generation.fetch_add( 1, std::memory_order_acq_rel );
			}

			return result;
		}

		bool apply_player_scene_node_rotation( float requested_yaw )
		{
			const auto generation = g_preview_player_generation.load( std::memory_order_acquire );
			auto* entity = g_preview_player.load( std::memory_order_acquire );
			auto* expected_vtable = g_preview_player_vtable.load( std::memory_order_acquire );

			if ( generation != g_rotation_observed_generation )
			{
				g_rotation_observed_generation = generation;
				g_rotation_scene_node = nullptr;
				g_player_base_yaw = 0.0f;
				g_player_base_yaw_valid = false;
				g_rotation_stable_since = {};
				g_rotation_stable_yaw = 0.0f;
				g_rotation_stable_yaw_valid = false;
			}

			if ( !entity )
			{
				return false;
			}

			// vtable diferente = objeto aposentado/reciclado. Nunca escrever nele.
			const auto actual_vtable = memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( entity ) );
			if ( !actual_vtable.has_value( ) || !expected_vtable
				|| reinterpret_cast< void* >( *actual_vtable ) != expected_vtable )
			{
				return false;
			}

			scene_node_rotation data{};
			if ( !read_scene_node_rotation( entity, data ) )
			{
				return false;
			}

			// Valores fora do esperado indicam scene node morto.
			if ( data.dirty > 1 || !std::isfinite( data.local_yaw ) || !std::isfinite( data.absolute_yaw )
				|| std::fabs( data.local_yaw ) > 3600.0f || std::fabs( data.absolute_yaw ) > 3600.0f )
			{
				return false;
			}

			const auto now = std::chrono::steady_clock::now( );
			const auto captured_rep = g_preview_player_captured_at.load( std::memory_order_acquire );
			const auto capture_age = captured_rep ? ( now - from_rep( captured_rep ) ) : std::chrono::steady_clock::duration::zero( );

			if ( g_rotation_scene_node != reinterpret_cast< void* >( data.scene_node ) )
			{
				g_rotation_scene_node = reinterpret_cast< void* >( data.scene_node );
				g_player_base_yaw = 0.0f;
				g_player_base_yaw_valid = false;
				g_rotation_stable_since = now;
				g_rotation_stable_yaw = data.local_yaw;
				g_rotation_stable_yaw_valid = true;
			}

			// Espera o jogo assentar o facing nativo antes de tomar essa pose como
			// base do usuario — senao a primeira rotacao "pula".
			if ( !g_player_base_yaw_valid )
			{
				if ( !g_rotation_stable_yaw_valid
					|| std::fabs( normalize_yaw( data.local_yaw - g_rotation_stable_yaw ) ) >= k_rotation_stable_epsilon )
				{
					g_rotation_stable_yaw = data.local_yaw;
					g_rotation_stable_since = now;
					g_rotation_stable_yaw_valid = true;
				}

				const auto stable_for = now - g_rotation_stable_since;
				const auto constructor_zero = std::fabs( data.local_yaw ) < 0.01f && std::fabs( data.absolute_yaw ) < 0.01f;

				if ( capture_age < k_rotation_min_settle
					|| stable_for < k_rotation_stable
					|| ( constructor_zero && capture_age < k_rotation_zero_fallback ) )
				{
					return false;
				}

				g_player_base_yaw = data.local_yaw;
				g_player_base_yaw_valid = true;
			}

			return write_scene_node_yaw( data.scene_node, normalize_yaw( g_player_base_yaw + requested_yaw ) );
		}

		// ─── captura do render target ────────────────────────────────────────
		// CBufferString comeca em RT+0x08; flags/len em RT+0x0C.
		bool copy_render_target_name( void* render_target, char( &out )[ 256 ] )
		{
			out[ 0 ] = '\0';

			if ( !render_target )
			{
				return false;
			}

			const auto base = reinterpret_cast< std::uintptr_t >( render_target );

			const auto flags = memory::safe_read<std::uint32_t>( base + 0x0C );
			if ( !flags.has_value( ) )
			{
				return false;
			}

			const char* name{};

			if ( *flags & 0x40000000u )
			{
				// payload inline
				name = reinterpret_cast< const char* >( base + 0x10 );
			}
			else if ( *flags & 0x3FFFFFFFu )
			{
				const auto heap = memory::safe_read<std::uintptr_t>( base + 0x10 );
				if ( !heap.has_value( ) || !*heap )
				{
					return false;
				}

				name = reinterpret_cast< const char* >( *heap );
			}

			if ( !name )
			{
				return false;
			}

			return memory::safe_string( name, out, sizeof( out ) ) && out[ 0 ] != '\0';
		}

		[[nodiscard]] bool describe_srv( ID3D11ShaderResourceView* view, std::uint32_t& width, std::uint32_t& height )
		{
			width = 0;
			height = 0;

			if ( !view )
			{
				return false;
			}

			ID3D11Resource* resource{};
			view->GetResource( &resource );

			if ( !resource )
			{
				return false;
			}

			ID3D11Texture2D* texture{};
			const auto hr = resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &texture ) );
			resource->Release( );

			if ( FAILED( hr ) || !texture )
			{
				return false;
			}

			D3D11_TEXTURE2D_DESC desc{};
			texture->GetDesc( &desc );
			texture->Release( );

			width = desc.Width;
			height = desc.Height;
			return width != 0 && height != 0;
		}

		// Copia o RT pra uma textura nossa. Serve pra congelar o frame atual antes
		// de o candidato mexer na cena vanity compartilhada.
		[[nodiscard]] ID3D11ShaderResourceView* create_snapshot_srv( ID3D11ShaderResourceView* source )
		{
			if ( !source || !g_device || !g_context )
			{
				return nullptr;
			}

			ID3D11Resource* resource{};
			source->GetResource( &resource );

			if ( !resource )
			{
				return nullptr;
			}

			ID3D11Texture2D* source_texture{};
			const auto query = resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &source_texture ) );
			resource->Release( );

			if ( FAILED( query ) || !source_texture )
			{
				return nullptr;
			}

			D3D11_TEXTURE2D_DESC texture_desc{};
			source_texture->GetDesc( &texture_desc );

			D3D11_SHADER_RESOURCE_VIEW_DESC view_desc{};
			source->GetDesc( &view_desc );

			// Mesmo shape/formato do RT de composicao, mas so como shader resource:
			// esta textura nunca vira render target do Panorama.
			texture_desc.Usage = D3D11_USAGE_DEFAULT;
			texture_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			texture_desc.CPUAccessFlags = 0;
			texture_desc.MiscFlags = 0;

			ID3D11Texture2D* snapshot_texture{};
			if ( FAILED( g_device->CreateTexture2D( &texture_desc, nullptr, &snapshot_texture ) ) || !snapshot_texture )
			{
				source_texture->Release( );
				return nullptr;
			}

			g_context->CopyResource( snapshot_texture, source_texture );
			source_texture->Release( );

			ID3D11ShaderResourceView* snapshot_view{};
			const auto created = g_device->CreateShaderResourceView( snapshot_texture, &view_desc, &snapshot_view );
			snapshot_texture->Release( );

			return SUCCEEDED( created ) ? snapshot_view : nullptr;
		}

		// ── copia com mipmaps do RT publicado ───────────────────────────────
		// O RT do Panorama nasce sem mips e em 2x o tamanho do slot (supersample).
		// Desenhado direto, o sampler bilinear reduz 2x pulando texel e a borda
		// do modelo serrilha — era o "preview pixelado". Copiando pra uma textura
		// nossa com cadeia de mips + GenerateMips, o MIN_MAG_MIP_LINEAR do xdraw
		// faz a reducao filtrada de verdade (mesmo caminho dos icones do inventario).
		// So roda na thread de render (get_frame e chamado pelo menu).
		struct mip_copy
		{
			ID3D11Texture2D* texture{};
			ID3D11ShaderResourceView* view{};
			UINT width{};
			UINT height{};
			DXGI_FORMAT format{};
			DXGI_FORMAT view_format{};
			bool unsupported{};
		};

		mip_copy g_mip_copy{};
		mip_copy g_occluded_mip_copy{};

		// textura de leitura (GPU -> CPU) do read_frame_pixels; so thread de render
		struct readback_state
		{
			ID3D11Texture2D* staging{};
			UINT width{};
			UINT height{};
			DXGI_FORMAT format{};
		};

		readback_state g_readback{};

		[[nodiscard]] inline float half_to_float( std::uint16_t h )
		{
			const auto exponent = ( h >> 10 ) & 0x1F;
			const auto mantissa = h & 0x3FF;
			float value{};
			if ( exponent == 0 ) value = std::ldexp( static_cast< float >( mantissa ), -24 );
			else if ( exponent == 31 ) value = mantissa ? 0.0f : 65504.0f;
			else value = std::ldexp( static_cast< float >( mantissa | 0x400 ), exponent - 25 );
			return ( h & 0x8000 ) ? -value : value;
		}

		[[nodiscard]] inline std::uint8_t unit_to_byte( float v )
		{
			return static_cast< std::uint8_t >( std::clamp( v, 0.0f, 1.0f ) * 255.0f + 0.5f );
		}

		void release_mip_copy( mip_copy& copy = g_mip_copy )
		{
			if ( copy.view ) { copy.view->Release( ); }
			if ( copy.texture ) { copy.texture->Release( ); }
			copy = {};
		}

		[[nodiscard]] ID3D11ShaderResourceView* mipmapped_view( ID3D11ShaderResourceView* source, mip_copy& copy = g_mip_copy )
		{
			if ( !source || !g_device || !g_context )
			{
				return source;
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC view_desc{};
			source->GetDesc( &view_desc );

			if ( view_desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D )
			{
				return source;
			}

			ID3D11Resource* resource{};
			source->GetResource( &resource );

			if ( !resource )
			{
				return source;
			}

			ID3D11Texture2D* source_texture{};
			const auto query = resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &source_texture ) );
			resource->Release( );

			if ( FAILED( query ) || !source_texture )
			{
				return source;
			}

			D3D11_TEXTURE2D_DESC desc{};
			source_texture->GetDesc( &desc );

			const auto shape_changed = copy.width != desc.Width || copy.height != desc.Height
				|| copy.format != desc.Format || copy.view_format != view_desc.Format;

			if ( shape_changed )
			{
				release_mip_copy( copy );
				copy.width = desc.Width;
				copy.height = desc.Height;
				copy.format = desc.Format;
				copy.view_format = view_desc.Format;

				// MSAA/array nao da pra copiar direto numa textura com mips.
				copy.unsupported = desc.SampleDesc.Count != 1 || desc.ArraySize != 1;

				if ( !copy.unsupported )
				{
					D3D11_TEXTURE2D_DESC td{};
					td.Width = desc.Width;
					td.Height = desc.Height;
					td.MipLevels = 0;
					td.ArraySize = 1;
					td.Format = desc.Format;
					td.SampleDesc.Count = 1;
					td.Usage = D3D11_USAGE_DEFAULT;
					td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
					td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

					D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
					sv.Format = view_desc.Format;
					sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
					sv.Texture2D.MostDetailedMip = 0;
					sv.Texture2D.MipLevels = static_cast< UINT >( -1 );

					if ( FAILED( g_device->CreateTexture2D( &td, nullptr, &copy.texture ) ) || !copy.texture
						|| FAILED( g_device->CreateShaderResourceView( copy.texture, &sv, &copy.view ) ) || !copy.view )
					{
						// Formato sem suporte a autogen: fica no RT cru, sem retry por frame.
						if ( copy.texture ) { copy.texture->Release( ); copy.texture = nullptr; }
						copy.unsupported = true;
						logging::console::print( xs( "[preview] mipmaps indisponiveis (fmt={} view={}); usando RT direto\n" ),
							static_cast< int >( desc.Format ), static_cast< int >( view_desc.Format ) );
					}
				}
			}

			if ( copy.unsupported || !copy.texture || !copy.view )
			{
				source_texture->Release( );
				return source;
			}

			g_context->CopySubresourceRegion( copy.texture, 0, 0, 0, 0, source_texture, view_desc.Texture2D.MostDetailedMip, nullptr );
			source_texture->Release( );

			g_context->GenerateMips( copy.view );
			return copy.view;
		}

		void freeze_current_frame( )
		{
			{
				std::lock_guard lock{g_comparison_mutex};
				if (g_occluded_current.texture) {
					if (auto* snapshot = create_snapshot_srv(g_occluded_current.texture)) {
						g_occluded_current.texture->Release();
						g_occluded_current.texture = snapshot;
					}
				}
			}
			auto* current = g_current_texture.load( std::memory_order_acquire );

			if ( !current )
			{
				g_freeze_complete.store( true, std::memory_order_release );
				return;
			}

			auto* snapshot = create_snapshot_srv( current );

			if ( !snapshot )
			{
				// Falhar o snapshot nao e fatal: mantem o SRV atual e segue.
				g_freeze_complete.store( true, std::memory_order_release );
				return;
			}

			auto* previous = g_current_texture.exchange( snapshot, std::memory_order_acq_rel );

			if ( previous )
			{
				previous->Release( );
			}

			g_freeze_complete.store( true, std::memory_order_release );
		}

		// ResourceBinding_t +0x20 = refcount do strong handle da Source 2.
		// CTextureDx11: +0x10 SRV linear, +0x18 SRV sRGB.
		[[nodiscard]] ID3D11ShaderResourceView* read_srv_from_binding( void* binding, bool srgb )
		{
			if ( !binding )
			{
				return nullptr;
			}

			const auto base = reinterpret_cast< std::uintptr_t >( binding );

			const auto refcount = memory::safe_read<int>( base + 0x20 );
			if ( !refcount.has_value( ) || *refcount <= 0 )
			{
				return nullptr;
			}

			const auto texture = memory::safe_read<std::uintptr_t>( base );
			if ( !texture.has_value( ) || !*texture )
			{
				return nullptr;
			}

			const auto srv = memory::safe_read<std::uintptr_t>( *texture + ( srgb ? 0x18 : 0x10 ) );
			if ( !srv.has_value( ) )
			{
				return nullptr;
			}

			return reinterpret_cast< ID3D11ShaderResourceView* >( *srv );
		}

		void clear_staged_frame( )
		{
			clear_occluded_staged();
			auto* previous = g_staged_texture.exchange( nullptr, std::memory_order_acq_rel );

			g_staged_width.store( 0, std::memory_order_release );
			g_staged_height.store( 0, std::memory_order_release );
			g_staged_at.store( 0, std::memory_order_release );
			g_staged_generation.store( 0, std::memory_order_release );

			if ( previous )
			{
				previous->Release( );
			}
		}

		void stage_srv( ID3D11ShaderResourceView* view )
		{
			if ( !view )
			{
				return;
			}

			std::uint32_t width{};
			std::uint32_t height{};

			if ( !describe_srv( view, width, height ) )
			{
				return;
			}

			const auto generation = g_active_generation.load( std::memory_order_acquire );

			// AcquireLayerRT dispara sem parar enquanto o painel vive. Depois que
			// esta geracao ja esta na tela, ignora novas tentativas.
			if ( g_promoted_generation.load( std::memory_order_acquire ) == generation
				&& g_current_texture.load( std::memory_order_acquire ) != nullptr )
			{
				return;
			}

			if ( g_staged_texture.load( std::memory_order_acquire ) == view
				&& g_staged_generation.load( std::memory_order_acquire ) == generation )
			{
				return;
			}

			view->AddRef( );

			auto* previous = g_staged_texture.exchange( view, std::memory_order_acq_rel );

			g_staged_width.store( width, std::memory_order_release );
			g_staged_height.store( height, std::memory_order_release );

			if ( g_staged_generation.exchange( generation, std::memory_order_acq_rel ) != generation
				|| g_staged_at.load( std::memory_order_acquire ) == 0 )
			{
				g_staged_at.store( now_rep( ), std::memory_order_release );
			}

			if ( previous )
			{
				previous->Release( );
			}
		}

		void stage_srv_from_binding( )
		{
			auto* binding = g_preview_binding.load( std::memory_order_acquire );

			if ( !binding )
			{
				return;
			}

			auto* view = read_srv_from_binding( binding, false );

			if ( !view )
			{
				view = read_srv_from_binding( binding, true );
			}

			if ( view )
			{
				stage_srv( view );
			}
		}

		void promote_staged_srv_if_ready( )
		{
			if ( changer::is_update_pending( ) || !g_custom_model_ready.load(std::memory_order_acquire) )
			{
				return;
			}

			const auto build_revision = g_build_revision.load( std::memory_order_acquire );
			const auto latest_revision = item::latest_revision( );

			// Nunca publica um candidato que virou obsoleto enquanto construia.
			if ( build_revision == 0 || ( latest_revision != 0 && build_revision != latest_revision ) )
			{
				return;
			}

			auto* staged = g_staged_texture.load( std::memory_order_acquire );

			if ( !staged )
			{
				return;
			}

			const auto generation = g_active_generation.load( std::memory_order_acquire );

			if ( g_staged_generation.load( std::memory_order_acquire ) != generation )
			{
				return;
			}

			const auto staged_at = g_staged_at.load( std::memory_order_acquire );

			if ( !staged_at )
			{
				return;
			}

			const auto warmup = g_build_complex.load( std::memory_order_acquire ) ? k_complex_swap_warmup : k_simple_swap_warmup;

			if ( std::chrono::steady_clock::now( ) - from_rep( staged_at ) < warmup )
			{
				return;
			}

			// Reconfere antes de publicar: request( ) tambem roda na thread do
			// present, entao um estado novo pode ter chegado no meio.
			if ( build_revision != item::latest_revision( ) )
			{
				return;
			}

			// Publish a complete pair from one generation. Never label a visible
			// frame as invisible while the second composition layer is still loading.
			std::unique_lock comparison_lock{g_comparison_mutex};
			const bool comparison = g_build_comparison.load(std::memory_order_acquire);
			const bool weapon_pair = comparison && g_requested_mode.load(std::memory_order_acquire) == preview::presentation::weapon;

			// Par nao fechou a tempo -> publica so o lado visivel. O staged visivel ja
			// passou o warmup pra chegar aqui; e infinitamente melhor que o spinner.
			const bool fallback_single = comparison
				&& g_build_started.time_since_epoch( ).count( ) != 0
				&& std::chrono::steady_clock::now( ) - g_build_started > k_comparison_fallback;
			const bool publish_comparison = comparison && !fallback_single;

			if ( publish_comparison )
			{
				if (weapon_pair) {
					// Par de arma: sem pose compartilhada (modelo parado, balanco
					// nativo igual nos dois); basta as duas layers e as duas entidades.
					const auto hidden_entity = g_weapon_compare_entities[0].load(std::memory_order_acquire);
					const auto visible_entity = g_weapon_compare_entities[1].load(std::memory_order_acquire);
					if (!g_occluded_staged.valid || g_occluded_generation != generation
						|| g_occluded_staged.width != g_staged_width.load(std::memory_order_acquire)
						|| g_occluded_staged.height != g_staged_height.load(std::memory_order_acquire)
						|| std::chrono::steady_clock::now() - g_occluded_staged_at < warmup
						|| !hidden_entity || !visible_entity || hidden_entity == visible_entity) return;
				}
				else {
					if (!g_occluded_staged.valid || g_occluded_generation != generation
						|| g_occluded_staged.width != g_staged_width.load(std::memory_order_acquire)
						|| g_occluded_staged.height != g_staged_height.load(std::memory_order_acquire)
						|| std::chrono::steady_clock::now() - g_occluded_staged_at < warmup
						|| !g_comparison_captured_at.load(std::memory_order_acquire)
						|| std::chrono::steady_clock::now() - from_rep(g_comparison_captured_at.load(std::memory_order_acquire)) < warmup
						|| !g_comparison_entities[0].load(std::memory_order_acquire)
						|| !g_comparison_entities[1].load(std::memory_order_acquire)) return;
					if (g_comparison_entities[0].load(std::memory_order_acquire)
						== g_comparison_entities[1].load(std::memory_order_acquire)) return;
					if (!g_comparison_model.ready(comparison_primary_owner())) return;
				}
			}
			else if ( fallback_single )
			{
				static std::atomic_uint32_t fallback_logged{};
				if ( fallback_logged.exchange( generation, std::memory_order_acq_rel ) != generation )
					logging::console::print( xs( "[preview] comparison fallback -> single (par nao fechou) gen={} rev={} age_ms={}\n" ),
						generation, build_revision,
						std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ) - g_build_started ).count( ) );
			}

			staged = g_staged_texture.exchange( nullptr, std::memory_order_acq_rel );

			if ( !staged )
			{
				return;
			}

			const auto width = g_staged_width.exchange( 0, std::memory_order_acq_rel );
			const auto height = g_staged_height.exchange( 0, std::memory_order_acq_rel );

			g_staged_at.store( 0, std::memory_order_release );
			g_staged_generation.store( 0, std::memory_order_release );

			// Publica modo e textura como UM frame logico: invalida durante a troca
			// pra um get_frame( ) concorrente so ver publicacao completa (velha ou
			// nova), nunca uma mistura arma/agente.
			g_published_valid.store( false, std::memory_order_release );
			if (g_occluded_current.texture) g_occluded_current.texture->Release();
			g_occluded_current = publish_comparison ? g_occluded_staged : preview::frame{};
			if (publish_comparison) g_occluded_staged = {};
			g_published_comparison.store(publish_comparison, std::memory_order_release);

			auto* previous = g_current_texture.exchange( staged, std::memory_order_acq_rel );

			g_current_width.store( width, std::memory_order_release );
			g_current_height.store( height, std::memory_order_release );
			g_published_mode.store( g_requested_mode.load( std::memory_order_acquire ), std::memory_order_release );
			g_promoted_generation.store( generation, std::memory_order_release );
            g_presented_revision.store(build_revision, std::memory_order_release);
            auto hidden_revision = build_revision;
            g_hidden_revision.compare_exchange_strong(hidden_revision, 0, std::memory_order_acq_rel);
			g_published_valid.store( true, std::memory_order_release );
			g_status.store( preview::status::ready, std::memory_order_release );

			if ( previous )
			{
				previous->Release( );
			}

			g_build_promoted.store( true, std::memory_order_release );
		}

		// Diag: o 1o portao de promote_staged_srv_if_ready que esta segurando o
		// candidato. Antes o relatorio rt so contava RTs e o spinner eterno de
		// 2026-11-02 (RT casada centenas de vezes, nada promovido) nao dizia por que.
		[[nodiscard]] const char* promote_block_reason( )
		{
			if ( changer::is_update_pending( ) ) return "update_pending";
			if ( !g_custom_model_ready.load( std::memory_order_acquire ) ) return "custom_model";

			const auto build_revision = g_build_revision.load( std::memory_order_acquire );
			const auto latest_revision = item::latest_revision( );
			if ( build_revision == 0 || ( latest_revision != 0 && build_revision != latest_revision ) ) return "revision";
			if ( !g_staged_texture.load( std::memory_order_acquire ) ) return "no_staged";

			const auto generation = g_active_generation.load( std::memory_order_acquire );
			if ( g_staged_generation.load( std::memory_order_acquire ) != generation ) return "staged_generation";

			const auto staged_at = g_staged_at.load( std::memory_order_acquire );
			const auto warmup = g_build_complex.load( std::memory_order_acquire ) ? k_complex_swap_warmup : k_simple_swap_warmup;
			const auto now = std::chrono::steady_clock::now( );
			if ( !staged_at || now - from_rep( staged_at ) < warmup ) return "staged_warmup";

			if ( !g_build_comparison.load( std::memory_order_acquire ) ) return "none";

			std::lock_guard lock{ g_comparison_mutex };
			if ( !g_occluded_staged.valid ) return "occluded_missing";
			if ( g_occluded_generation != generation ) return "occluded_generation";
			if ( g_occluded_staged.width != g_staged_width.load( std::memory_order_acquire )
				|| g_occluded_staged.height != g_staged_height.load( std::memory_order_acquire ) ) return "occluded_size";
			if ( now - g_occluded_staged_at < warmup ) return "occluded_warmup";

			if ( g_requested_mode.load( std::memory_order_acquire ) == preview::presentation::weapon )
			{
				const auto hidden = g_weapon_compare_entities[ 0 ].load( std::memory_order_acquire );
				const auto visible = g_weapon_compare_entities[ 1 ].load( std::memory_order_acquire );
				return !hidden || !visible || hidden == visible ? "weapon_pair_entities" : "none";
			}

			const auto captured = g_comparison_captured_at.load( std::memory_order_acquire );
			if ( !captured || now - from_rep( captured ) < warmup ) return "pair_capture";
			const auto first = g_comparison_entities[ 0 ].load( std::memory_order_acquire );
			const auto second = g_comparison_entities[ 1 ].load( std::memory_order_acquire );
			if ( !first || !second || first == second ) return "pair_entities";
			if ( !g_comparison_model.ready( comparison_primary_owner( ) ) ) return "pair_model";
			return "none";
		}

        // CUI_Item3dPanel, client.dll 2026-10-03: its native mouse/sticker
        // handlers read a DIRECT handle at +0x8F8 (RVA e4f333/e4e56d).
        // +0x8D0 is CUtlString (RVA e35018 calls CUtlString::Set), not a handle.
        // Player panels instead use the render-entry array below.
		constexpr std::ptrdiff_t k_panel_render_handle_offset{ 0x8F8 };
		constexpr std::ptrdiff_t k_composite_owner_offset{ 0x610 };

		// CCompositeMaterialOwner e base SECUNDARIA de C_BaseModelEntity, e as
		// classes de arma sobrescrevem virtuais dela — cada derivada tem vtable
		// propria da base secundaria. O Complete Object Locator e o jeito confiavel
		// de validar que +0x610 e mesmo o owner, e nao lixo.
		[[nodiscard]] bool has_composite_material_owner( std::uintptr_t entity )
		{
			if ( !entity )
			{
				return false;
			}

			const auto entity_vtable = memory::safe_read<std::uintptr_t>( entity );
			const auto owner_vtable = memory::safe_read<std::uintptr_t>( entity + k_composite_owner_offset );

			if ( !entity_vtable.has_value( ) || !owner_vtable.has_value( ) || !*entity_vtable || !*owner_vtable )
			{
				return false;
			}

			const auto entity_col = memory::safe_read<std::uintptr_t>( *entity_vtable - sizeof( std::uintptr_t ) );
			const auto owner_col = memory::safe_read<std::uintptr_t>( *owner_vtable - sizeof( std::uintptr_t ) );

			if ( !entity_col.has_value( ) || !owner_col.has_value( ) || !*entity_col || !*owner_col )
			{
				return false;
			}

			const auto entity_signature = memory::safe_read<std::uint32_t>( *entity_col + 0x00 );
			const auto entity_offset = memory::safe_read<std::uint32_t>( *entity_col + 0x04 );
			const auto entity_type_rva = memory::safe_read<std::uint32_t>( *entity_col + 0x0C );
			const auto owner_signature = memory::safe_read<std::uint32_t>( *owner_col + 0x00 );
			const auto owner_offset = memory::safe_read<std::uint32_t>( *owner_col + 0x04 );
			const auto owner_type_rva = memory::safe_read<std::uint32_t>( *owner_col + 0x0C );

			if ( !entity_signature.has_value( ) || !entity_offset.has_value( ) || !entity_type_rva.has_value( )
				|| !owner_signature.has_value( ) || !owner_offset.has_value( ) || !owner_type_rva.has_value( ) )
			{
				return false;
			}

			return *entity_signature == 1 && *owner_signature == 1
				&& *entity_offset == 0 && *owner_offset == k_composite_owner_offset
				&& *entity_type_rva != 0 && *entity_type_rva == *owner_type_rva;
		}

		[[nodiscard]] std::uintptr_t resolve_preview_entity_from_panel( void* panel )
		{
			if ( !panel )
			{
				return 0;
			}

			const auto raw_handle = memory::safe_read<std::int32_t>(
				reinterpret_cast< std::uintptr_t >( panel ) + k_panel_render_handle_offset );

			if ( !raw_handle.has_value( ) || *raw_handle == -1 || *raw_handle == -2 )
			{
				return 0;
			}

			return systems::g_entities.lookup( static_cast< std::uint32_t >( *raw_handle ) );
		}

        struct panel_entity_snapshot {
            std::uint32_t handle{0xFFFFFFFFu};
            std::uintptr_t lookup_entity{};
            std::uint32_t identity_handle{0xFFFFFFFFu};
        };

        std::uintptr_t custom_panel_entity(void* panel, preview::presentation mode, panel_entity_snapshot* snapshot = nullptr) {
            if (snapshot) *snapshot = {};
            if (!panel) return 0;
            const auto base = reinterpret_cast<std::uintptr_t>(panel);
            std::uint32_t handle{0xFFFFFFFFu};
            if (mode == preview::presentation::player) {
                // Same render-entry layout verified by the native bone accessor above.
                const auto index = memory::safe_read<int>(base + 0x8EC).value_or(-1);
                const auto entries = memory::safe_read<std::uintptr_t>(base + 0x8F8).value_or(0);
                if (entries && index >= 0 && index < 64)
                    handle = memory::safe_read<std::uint32_t>(entries + index * 0xA0).value_or(handle);
            } else handle = memory::safe_read<std::uint32_t>(base + k_panel_render_handle_offset).value_or(handle);
            if (snapshot) snapshot->handle = handle;
            if (handle == 0xFFFFFFFFu || handle == 0xFFFFFFFEu) return 0;
            const auto entity = systems::g_entities.lookup(handle);
            const auto identity = entity ? memory::safe_read<std::uintptr_t>(entity + 0x10).value_or(0) : 0;
            const auto identity_handle = identity ? memory::safe_read<std::uint32_t>(identity + 0x10).value_or(0xFFFFFFFFu) : 0xFFFFFFFFu;
            if (snapshot) {
                snapshot->lookup_entity = entity;
                snapshot->identity_handle = identity_handle;
            }
            if (!identity || identity_handle != handle) return 0;
            return entity;
        }

        std::string entity_model_path(std::uintptr_t entity) {
            const auto node = memory::safe_read<std::uintptr_t>(entity + SCHEMA("C_BaseEntity", "m_pGameSceneNode"_hash)).value_or(0);
            const auto name = node ? memory::safe_read<std::uintptr_t>(node + SCHEMA("CSkeletonInstance", "m_modelState"_hash)
                + SCHEMA("CModelState", "m_ModelName"_hash)).value_or(0) : 0;
            char path[512]{};
            return name && memory::safe_string(reinterpret_cast<const char*>(name), path, sizeof(path)) ? path : std::string{};
        }

        void tick_custom_model(bool context_valid) {
            if (!g_build_active.load(std::memory_order_acquire) || !g_build_custom_model
                || g_build_revision.load(std::memory_order_acquire) != item::latest_revision()) return;
            const auto now = std::chrono::steady_clock::now();
            panel_entity_snapshot resolved{};
            const auto entity = context_valid ? custom_panel_entity(g_custom_panel.load(std::memory_order_acquire), g_build_mode, &resolved) : 0;
            bool owned = entity != 0;
            if (owned && g_build_mode == preview::presentation::player) {
                char schema[64]{};
                owned = memory::safe_string(systems::g_entities.get_schema_name(entity), schema, sizeof(schema))
                    && fnv1a::runtime_hash(schema) == "C_CSGO_PreviewPlayer"_hash;
            } else if (owned) {
                // Installed client.dll RTTI (2026-10-03): C_CSGO_PreviewModel
                // derives CBaseAnimGraph/C_BaseModelEntity, NOT C_EconEntity.
                // Reading its memory as an embedded C_AttributeContainer rejects
                // valid previews (and is not a valid ownership check).
                // Our panel is captured only AFTER SetItemItemId succeeds with
                // the matching generation + item token. Require its full entity
                // handle serial, exact preview class and composite-owner RTTI.
                char schema[96]{};
                owned = has_composite_material_owner(entity)
                    && memory::safe_string(systems::g_entities.get_schema_name(entity), schema, sizeof(schema))
                    && (fnv1a::runtime_hash(schema) == "C_CSGO_PreviewModel"_hash
                        || fnv1a::runtime_hash(schema) == "C_CSGO_PreviewModelAlias_csgo_item_previewmodel"_hash);
            }
            if (owned && g_build_mode == preview::presentation::weapon && g_custom_applied_entity != entity) {
                if (const auto set_model = PATTERN(patterns::set_player_model)) {
                    memory::call<void>(set_model, entity, g_build_model_path.c_str());
                    g_custom_applied_entity = entity;
                    logging::console::print(xs("[preview custom weapon] applied rev={} def={} entity={:#x} model={}"),
                        g_build_revision.load(std::memory_order_acquire), g_build_def, entity, g_build_model_path);
                }
            }
            const auto actual_model = entity ? entity_model_path(entity) : std::string{};
            if (owned && actual_model == g_build_model_path) {
                if (g_custom_confirmed_at.time_since_epoch().count() == 0) g_custom_confirmed_at = now;
                // Require a render interval AFTER the native model name matches.
                if (now - g_custom_confirmed_at >= k_complex_swap_warmup) {
                    const auto already_ready = g_custom_model_ready.exchange(true, std::memory_order_acq_rel);
                    if (!already_ready && g_build_mode == preview::presentation::weapon)
                        logging::console::print(xs("[preview custom weapon] confirmed rev={} model={}"),
                            g_build_revision.load(std::memory_order_acquire), actual_model);
                }
                return;
            }
            g_custom_confirmed_at = {};
            g_custom_model_ready.store(false, std::memory_order_release);
            const auto elapsed = now - g_build_started;
            const auto log_stage = elapsed > std::chrono::seconds{8} ? 3u
                : elapsed > std::chrono::seconds{3} ? 2u
                : elapsed > std::chrono::milliseconds{800} ? 1u : 0u;
            if (g_build_mode == preview::presentation::weapon && log_stage > g_custom_weapon_log_stage) {
                g_custom_weapon_log_stage = log_stage;
                char schema[96]{};
                if (entity) (void)memory::safe_string(systems::g_entities.get_schema_name(entity), schema, sizeof(schema));
                logging::console::print(xs("[preview custom weapon] wait rev={} stage={} context={} panel={} handle={:#x} lookup={:#x} serial={:#x} entity={:#x} schema={} owned={} applied={} actual={} wanted={}"),
                    g_build_revision.load(std::memory_order_acquire), log_stage, context_valid,
                    g_custom_panel.load(std::memory_order_acquire), resolved.handle, resolved.lookup_entity, resolved.identity_handle, entity, schema, owned,
                    g_custom_applied_entity == entity && entity != 0, actual_model, g_build_model_path);
            }
            if (elapsed > std::chrono::seconds{8}) {
                g_custom_failure.store(preview::status::custom_model_unavailable, std::memory_order_release);
                g_custom_failure_revision.store(g_build_revision.load(std::memory_order_acquire), std::memory_order_release);
            }
        }

		// O builder de sticker do CS2 NAO substitui o composite quando a lista fica
		// vazia. Numa transicao N -> 0 o material antigo (com sticker) continuaria
		// na tela; liberar os composites do owner atual deixa o callback da arma
		// remontar o material limpo.
		void release_preview_composite_for_zero_sticker( )
		{
			if ( !g_zero_sticker_release_pending.exchange( false, std::memory_order_acq_rel ) )
			{
				return;
			}

			const auto entity = resolve_preview_entity_from_panel( g_item_3d_panel.load( std::memory_order_acquire ) );

			if ( !entity || !g_release_composite_materials || !has_composite_material_owner( entity ) )
			{
				return;
			}

			g_release_composite_materials( reinterpret_cast< void* >( entity + k_composite_owner_offset ), true );
		}

		void* __fastcall hk_get_bone_position_in_panel_space( void* panel, float* out_xy, const char* bone )
		{

			// Generation-tagged sentinels identify both OUR panels. A late probe
			// from a retired panel must not steal the new pair's entity pointers.
			if (panel && bone && g_build_comparison.load(std::memory_order_acquire))
			{
				char probe[64]{};
				unsigned generation{}, side{};
				if (memory::safe_string(bone, probe, sizeof(probe))
					&& std::sscanf(probe, "amphs_compare_%u_%u", &generation, &side) == 2
					&& side < 2 && generation == g_active_generation.load(std::memory_order_acquire))
				{
					// Player panels select a handle from their render-entry array.
					// Verified in both native bone accessors; the item panel uses a direct handle at +0x8F8.
					const auto base = reinterpret_cast<std::uintptr_t>(panel);
					const auto index = memory::safe_read<int>(base + 0x8EC).value_or(-1);
					const auto entries = memory::safe_read<std::uintptr_t>(base + 0x8F8).value_or(0);
					const auto handle = entries && index >= 0 && index < 64
						? memory::safe_read<std::uint32_t>(entries + index * 0xA0).value_or(0xFFFFFFFFu) : 0xFFFFFFFFu;
					// Use the same handle table as the native accessor, validating the
					// full serial as well as the slot before claiming a preview entity.
					const auto list = memory::safe_read<std::uintptr_t>(addresses::globals::entity_list).value_or(0);
					const auto chunk = list && handle != 0xFFFFFFFFu && handle != 0xFFFFFFFEu
						? memory::safe_read<std::uintptr_t>(list + 0x10 + ((handle & 0x7FFFu) >> 9) * 8).value_or(0) : 0;
					const auto identity = chunk ? chunk + (handle & 0x1FFu) * 0x70 : 0;
					const auto entity = identity && memory::safe_read<std::uint32_t>(identity + 0x10).value_or(0xFFFFFFFFu) == handle
						? memory::safe_read<std::uintptr_t>(identity).value_or(0) : 0;
					char schema[64]{};
					if (entity && memory::safe_string(systems::g_entities.get_schema_name(entity), schema, sizeof(schema))
						&& fnv1a::runtime_hash(schema) == "C_CSGO_PreviewPlayer"_hash)
					{
						g_comparison_handles[side].store(handle, std::memory_order_release);
						if (g_comparison_entities[side].exchange(entity, std::memory_order_acq_rel) != entity)
							g_comparison_captured_at.store(now_rep(), std::memory_order_release);
						if (side == 1) g_player_panel.store(panel, std::memory_order_release);
					}
				}
			}
			// Captura pelo nome SENTINELA que so a nossa sonda usa. O flag armado
			// sozinho nao servia: o jogo chama essa funcao pros paineis dele o tempo
			// todo, entao o exchange pegava o primeiro que passasse — um painel
			// valido, mas de outro modelo, que devolvia lixo pra todo osso.
			if ( panel && bone )
			{
				char name[ 32 ]{};

				if ( memory::safe_string( bone, name, sizeof( name ) )
					&& std::string_view{ name } == xs( "amphs_probe_bone" ) )
				{
					g_player_panel_armed.store( false, std::memory_order_release );

					if ( g_player_panel.exchange( panel, std::memory_order_acq_rel ) != panel )
					{
						logging::console::print( xs( "[preview] painel de player capturado ({})\n" ), panel );
					}
				}
			}

			return g_bone_position_hook.call<void*>( panel, out_xy, bone );
		}

		void __fastcall hk_preview_sticker_in_model_panel( void* inventory_api, const char* item_id, int slot, void* panel )
		{

            // Only the generation-tagged call emitted by OUR panel creation
            // captures this pointer. Never steal the game's inventory panel.
            if (slot == -424243) {
                char probe[96]{};
                unsigned generation{};
                unsigned long long bound_item{};
                if (panel && g_build_active.load(std::memory_order_acquire)
                    && memory::safe_string(item_id, probe, sizeof(probe))) {
                    const bool player_probe = g_build_mode == preview::presentation::player
                        && std::sscanf(probe, "amphs_model:%u", &generation) == 1;
                    const bool weapon_probe = g_build_mode == preview::presentation::weapon
                        && std::sscanf(probe, "amphs_weapon:%u:%llu", &generation, &bound_item) == 2
                        && bound_item == g_build_item_id;
                    if ((player_probe || weapon_probe)
                        && generation == g_active_generation.load(std::memory_order_acquire))
                        g_custom_panel.store(panel, std::memory_order_release);
                    unsigned side{};
                    if (g_build_mode == preview::presentation::weapon && g_build_comparison.load(std::memory_order_acquire)
                        && std::sscanf(probe, "amphs_wcompare:%u:%u", &generation, &side) == 2 && side < 2
                        && generation == g_active_generation.load(std::memory_order_acquire))
                        g_weapon_compare_panels[side].store(panel, std::memory_order_release);
                }
                return;
            }
			if (g_loadout_bridge_armed && slot == -424242) {
				std::array<char, 65552> message{};
				if (memory::safe_string(item_id, message.data(), message.size())) {
					const std::string_view text{message.data()};
					if (text.starts_with("amphs_loadout:"))
						changer::loadout::ingest(text.substr(14));
                    else if(text.starts_with("amphs_vote:"))
                        player_vote::receive(text);
					else if ( text.starts_with( "amphs_log:" ) )
					{
						static std::string last_log{};
						const auto msg = text.substr( 10 );
						if ( msg != last_log )
						{
							last_log.assign( msg );
							logging::console::print( "[panorama] {}", last_log );
						}
					}
				}
				return;
			}

			if ( panel && g_capture_armed.exchange( false, std::memory_order_acq_rel ) )
			{
				g_item_3d_panel.store( panel, std::memory_order_release );
				g_item_3d_panel_serial.fetch_add( 1, std::memory_order_acq_rel );
			}

			g_preview_sticker_hook.call<void>( inventory_api, item_id, slot, panel );
		}

		void capture_panorama_render_target( void* render_target )
		{
			const auto building = g_build_active.load( std::memory_order_acquire );
			const auto probing = g_root_probe_armed.load( std::memory_order_relaxed );

			if ( !render_target || ( !building && !probing ) )
			{
				return;
			}

			if ( building )
			{
				g_rt_calls.fetch_add( 1, std::memory_order_relaxed );
			}

			char name[ 256 ]{};

			if ( !copy_render_target_name( render_target, name ) )
			{
				return;
			}

			if ( probing && std::strncmp( name, "amphs_root_probe_", 17 ) == 0 )
			{
				if ( std::strcmp( name, k_root_probe_hud ) == 0 )
				{
					g_root_probe_beat[ 0 ].store( now_rep( ), std::memory_order_release );
				}
				else if ( std::strcmp( name, k_root_probe_menu ) == 0 )
				{
					g_root_probe_beat[ 1 ].store( now_rep( ), std::memory_order_release );
				}
				return;
			}

			if ( !building )
			{
				return;
			}

			g_rt_named.fetch_add( 1, std::memory_order_relaxed );

			// guarda os primeiros nomes distintos vistos enquanto construimos
			{
				std::lock_guard lock{ g_rt_names_mutex };
				if ( g_rt_names.size( ) < 12
					&& std::find( g_rt_names.begin( ), g_rt_names.end( ), name ) == g_rt_names.end( ) )
				{
					g_rt_names.emplace_back( name );
				}
			}

			// A panorama.dll guarda exatamente o valor passado em
			// composition-layer-texture-name nessa CBufferString. Nome unico por
			// geracao: o Panorama cacheia o binding por nome, e reusar um nome
			// prende o painel novo na composicao do anterior enquanto o DeleteAsync
			// ainda esta aposentando aquele.
			const bool occluded = g_build_comparison.load(std::memory_order_acquire)
				&& std::string{name} == std::string{g_build_texture_name} + "_occluded";
			if ( g_build_texture_name[ 0 ] == '\0' || (!occluded && std::strcmp( name, g_build_texture_name ) != 0) )
			{
				return;
			}

			g_rt_matched.fetch_add( 1, std::memory_order_relaxed );

			const auto base = reinterpret_cast< std::uintptr_t >( render_target );

			const auto flags = memory::safe_read<std::uint32_t>( base + 0x18 );
			const auto color_binding = memory::safe_read<std::uintptr_t>( base + 0x98 );
			const auto post_process_binding = memory::safe_read<std::uintptr_t>( base + 0xA0 );

			if ( !flags.has_value( ) || !color_binding.has_value( ) || !post_process_binding.has_value( ) )
			{
				return;
			}

			// bit 1 = a layer pediu RT de pos-processamento; quando existe, ele e a
			// saida de cor final.
			const auto binding = ( ( *flags & 0x2u ) && *post_process_binding ) ? *post_process_binding : *color_binding;

			if ( !binding )
			{
				return;
			}

			if (occluded)
			{
				auto* view = read_srv_from_binding(reinterpret_cast<void*>(binding), false);
				if (!view) view = read_srv_from_binding(reinterpret_cast<void*>(binding), true);
				std::uint32_t width{}, height{};
				if (view && describe_srv(view, width, height))
				{
					std::lock_guard lock{g_comparison_mutex};
					if (g_occluded_staged.texture != view) {
						view->AddRef();
						if (g_occluded_staged.texture) g_occluded_staged.texture->Release();
						g_occluded_staged = {view, width, height, true};
						// O warmup conta da 1a SRV da geracao, igual ao stage_srv. Com a
						// RT recriada todo frame (HUD vivo, log 11-02: matched ~170/s) o
						// carimbo por SRV nunca envelhecia 170 ms e a comparacao ficava
						// no spinner pra sempre.
						const auto generation = g_active_generation.load(std::memory_order_acquire);
						if (g_occluded_generation != generation
							|| g_occluded_staged_at.time_since_epoch().count() == 0) {
							g_occluded_generation = generation;
							g_occluded_staged_at = std::chrono::steady_clock::now();
						}
					}
				}
				return;
			}
			g_preview_binding.store( reinterpret_cast< void* >( binding ), std::memory_order_release );
			stage_srv_from_binding( );
		}

		void __fastcall hk_create_panorama_render_targets( void* render_target )
		{

			g_create_render_targets_hook.call<void>( render_target );
			capture_panorama_render_target( render_target );
		}

		void* __fastcall hk_acquire_panorama_layer_rt( void* cache, void* layer_desc )
		{

			auto* render_target = g_acquire_layer_rt_hook.call<void*>( cache, layer_desc );
			capture_panorama_render_target( render_target );
			return render_target;
		}

		[[nodiscard]] panorama_ui_panel* safe_get_ui_panel( panorama_panel_2d** panel_pointer )
		{
			if ( !panel_pointer )
			{
				return nullptr;
			}

			const auto panel = memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( panel_pointer ) );
			if ( !panel.has_value( ) || !*panel )
			{
				return nullptr;
			}

			const auto ui_panel = memory::safe_read<std::uintptr_t>( *panel + offsetof( panorama_panel_2d, ui_panel ) );
			if ( !ui_panel.has_value( ) )
			{
				return nullptr;
			}

			return reinterpret_cast< panorama_ui_panel* >( *ui_panel );
		}

		// Raiz que a sonda viu pintando: 1 hud, 2 menu, 0 = sonda sem dado (cai no
		// criterio antigo). Indecisa (as duas ou nenhuma batendo agora) mantem a
		// ultima decisao — evita trocar de raiz por um frame engasgado.
		[[nodiscard]] int root_probe_choice( )
		{
			if ( !g_root_probe_armed.load( std::memory_order_acquire ) )
			{
				return 0;
			}

			const auto now = std::chrono::steady_clock::now( );
			bool fresh[ 2 ]{};
			bool alive{};

			for ( int i = 0; i < 2; ++i )
			{
				const auto beat = g_root_probe_beat[ i ].load( std::memory_order_acquire );
				if ( !beat )
				{
					continue;
				}

				const auto age = now - from_rep( beat );
				fresh[ i ] = age <= k_root_probe_fresh;
				alive |= age <= k_root_probe_alive;
			}

			if ( !alive )
			{
				return 0;
			}

			if ( fresh[ 0 ] != fresh[ 1 ] )
			{
				const auto choice = fresh[ 0 ] ? 1 : 2;
				if ( g_root_probe_choice.exchange( choice, std::memory_order_acq_rel ) != choice )
				{
					logging::console::print( xs( "[preview] sonda: raiz pintando = {}\n" ), choice == 1 ? "hud" : "menu" );
				}
				return choice;
			}

			return g_root_probe_choice.load( std::memory_order_acquire );
		}

		[[nodiscard]] panorama_ui_panel* get_active_context( )
		{
			if ( const auto probed = root_probe_choice( ); probed != 0 )
			{
				if ( auto* root = ( probed == 1 ) ? safe_get_ui_panel( g_hud_panel ) : safe_get_ui_panel( g_main_menu_panel ) )
				{
					return root;
				}
			}

			// Em partida a raiz e o HUD; no menu principal e o main menu. Sem
			// engine client aqui, "tem local pawn" e o sinal equivalente.
			const auto preference = g_root_preference.load( std::memory_order_acquire );

			if ( preference == 1 )
			{
				return safe_get_ui_panel( g_hud_panel );
			}

			if ( preference == 2 )
			{
				return safe_get_ui_panel( g_main_menu_panel );
			}

			if ( const auto known = g_root_known_good.load( std::memory_order_acquire ); known != 0 )
			{
				if ( auto* root = ( known == 1 ) ? safe_get_ui_panel( g_hud_panel ) : safe_get_ui_panel( g_main_menu_panel ) )
				{
					return root;
				}
			}

			const auto in_game = systems::g_local.get( ).is_valid( );

			panorama_ui_panel* root{};

			if ( in_game )
			{
				root = safe_get_ui_panel( g_hud_panel );
			}

			if ( !root )
			{
				root = safe_get_ui_panel( g_main_menu_panel );
			}

			if ( !root )
			{
				root = safe_get_ui_panel( g_hud_panel );
			}

			return root;
		}

		bool run_script( panorama_ui_panel* context, const char* script )
		{
			if ( !context || !script || !g_ui_engine || !g_run_script )
			{
				return false;
			}

			const auto engine = memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( g_ui_engine ) );
			if ( !engine.has_value( ) || !*engine )
			{
				return false;
			}

			static const char origin_file{ '\0' };
			g_run_script( reinterpret_cast< panorama_ui_engine* >( *engine ), context, script, &origin_file, 1 );
			return true;
		}

		// Raiz ainda existe (HUD/menu atual). Painel criado numa raiz que deixou de
		// ser a ativa precisa ser apagado LA — antes o delete so rodava se a raiz
		// dele fosse a ativa, e cada troca HUD<->menu deixava um painel 3d vivo
		// pra tras, renderizando escondido toda vez que aquela raiz voltava.
		[[nodiscard]] bool context_alive( panorama_ui_panel* context )
		{
			return context
				&& ( context == safe_get_ui_panel( g_hud_panel ) || context == safe_get_ui_panel( g_main_menu_panel ) );
		}

		// ⚠️ SO NA MAIN THREAD. Garante o painel-sonda nas duas raizes (idempotente:
		// FindChild antes de criar) e arma a leitura de nome no hook de RT.
		void ensure_root_probes( std::chrono::steady_clock::time_point now )
		{
			if ( !g_root_probe_armed.exchange( true, std::memory_order_acq_rel ) )
			{
				g_root_probe_armed_at = now;
				g_root_probe_refresh = {};
			}

			if ( now - g_root_probe_refresh < std::chrono::seconds{ 1 } )
			{
				return;
			}

			g_root_probe_refresh = now;

			const auto plant = [ ]( panorama_ui_panel* context, const char* name )
			{
				if ( !context )
				{
					return;
				}

				char script[ 1024 ]{};
				const auto written = std::snprintf( script, sizeof( script ),
					R"JS((function(){
const root=$.GetContextPanel();
if(!root||!root.IsValid())return;
const old=root.FindChild('%s');
if(old&&old.IsValid())return;
const p=$.CreatePanel('Panel',root,'%s',{
    hittest:false,
    'require-composition-layer':'true',
    'never-cache-composition-layer':'true',
    'composition-layer-texture-name':'%s',
    style:'position: 0px 0px 0px; align: start start; width: 4px; height: 4px; opacity: 0.01; background-color: #ffffffff; z-index: -99999;'
});
if(p){p.hittest=false;p.hittestchildren=false;}
})();)JS",
					name, name, name );

				if ( written > 0 && static_cast< std::size_t >( written ) < sizeof( script ) )
				{
					run_script( context, script );
				}
			};

			auto* hud = safe_get_ui_panel( g_hud_panel );
			auto* menu = safe_get_ui_panel( g_main_menu_panel );

			plant( hud, k_root_probe_hud );
			if ( menu != hud )
			{
				plant( menu, k_root_probe_menu );
			}
		}

		void disarm_root_probes( )
		{
			g_root_probe_armed.store( false, std::memory_order_release );
			g_root_probe_beat[ 0 ].store( 0, std::memory_order_release );
			g_root_probe_beat[ 1 ].store( 0, std::memory_order_release );
			g_root_probe_choice.store( 0, std::memory_order_release );
		}

		// Recem-armada e ainda sem batida: segura a criacao do candidato um pouco
		// em vez de chutar a raiz e pagar 3 s de recuo se errar.
		[[nodiscard]] bool root_probe_settling( std::chrono::steady_clock::time_point now )
		{
			return g_root_probe_armed.load( std::memory_order_acquire )
				&& root_probe_choice( ) == 0
				&& now - g_root_probe_armed_at < k_root_probe_settle;
		}

		// ⚠️ SO NA MAIN THREAD. Projeta os ossos do painel de player e publica o
		// resultado; ver o comentario de g_bone_snapshot pro porque.
		void refresh_bone_snapshot( )
		{
			auto* panel = g_player_panel.load( std::memory_order_acquire );

			// Normaliza pelo tamanho REAL do painel, nao pelo pedido. O Panorama
			// prende o painel na tela: pedimos 951x2048 (supersample 4x) e ele sai
			// 951x1080 (log de 2026-10-04: "requested=951x2048 captured=951x1080").
			// GetBonePositionInPanelSpace devolve pixel desse painel preso, entao
			// dividir pelo pedido achatava o esqueleto na vertical e ele nao
			// acompanhava o modelo. A textura capturada tem o tamanho real.
			//
			// ⚠️ Escala do Panorama (bug de 2026-10-06, usuario em 2560x1440): o
			// osso volta em pixel de LAYOUT (base 1080p), mas a textura capturada
			// esta em pixel REAL = layout * (altura da tela / 1080). Em 1080p a
			// escala e 1 e ninguem via; em 1440p o esqueleto/caixa saiam a 0,75 do
			// tamanho, encolhidos pro canto de cima-esquerda da textura. A escala
			// sai do proprio painel: o estilo pede vp_w x vp_h em px de layout e a
			// textura tem o tamanho real. Um eixo pode ter sido preso pela tela
			// (a altura quase sempre), entao vale o MAIOR dos dois quocientes.
			auto width = static_cast< float >( g_applied_vp_w );
			auto height = static_cast< float >( g_applied_vp_h );

			if ( g_published_mode.load( std::memory_order_acquire ) == preview::presentation::player )
			{
				const auto captured_w = g_current_width.load( std::memory_order_acquire );
				const auto captured_h = g_current_height.load( std::memory_order_acquire );

				if ( captured_w && captured_h )
				{
					auto ui_scale = 1.0f;

					if ( g_applied_vp_w && g_applied_vp_h )
					{
						ui_scale = std::max(
							static_cast< float >( captured_w ) / static_cast< float >( g_applied_vp_w ),
							static_cast< float >( captured_h ) / static_cast< float >( g_applied_vp_h ) );

						// Quociente absurdo = tamanhos de geracoes diferentes no meio
						// de uma troca; melhor nao escalar do que espalhar o esqueleto.
						if ( !std::isfinite( ui_scale ) || ui_scale < 0.25f || ui_scale > 4.0f )
						{
							ui_scale = 1.0f;
						}
					}

					// pixel_layout * ui_scale / captured == pixel_layout / ( captured / ui_scale )
					width = static_cast< float >( captured_w ) / ui_scale;
					height = static_cast< float >( captured_h ) / ui_scale;
				}
			}

			if ( !panel
				|| !g_bone_hook_ready.load( std::memory_order_acquire )
				|| width < 1.0f
				|| height < 1.0f )
			{
				for ( auto& slot : g_bone_snapshot )
				{
					slot.store( k_bone_invalid, std::memory_order_release );
				}

				return;
			}

			for ( std::size_t i = 0; i < k_esp_bone_count; ++i )
			{
				float out[ 2 ]{};

				// NAO usar PATTERN( ) aqui: a funcao esta hookada e o padrao ja
				// nao existe mais na memoria.
				g_bone_position_hook.call<void*>( panel, out, k_esp_bones[ i ] );

				auto u = out[ 0 ];
				auto v = out[ 1 ];

				// A funcao devolve PIXEL do painel neste build (medido: head_0 em
				// 142,5 x 234,9 num painel 384x832), embora a documentacao diga
				// "normally 0.0-1.0". Aceita os dois e normaliza.
				if ( std::fabs( u ) > 2.0f || std::fabs( v ) > 2.0f )
				{
					u /= width;
					v /= height;
				}

				const auto usable = std::isfinite( u ) && std::isfinite( v )
					&& !( u == 0.0f && v == 0.0f )
					&& u > -0.5f && u < 1.5f
					&& v > -0.5f && v < 1.5f;

				if ( !usable )
				{
					g_bone_snapshot[ i ].store( k_bone_invalid, std::memory_order_release );
					continue;
				}

				std::uint32_t bits_u{};
				std::uint32_t bits_v{};
				std::memcpy( &bits_u, &u, sizeof( bits_u ) );
				std::memcpy( &bits_v, &v, sizeof( bits_v ) );

				const auto packed = ( static_cast< std::uint64_t >( bits_u ) << 32 )
					| static_cast< std::uint64_t >( bits_v );

				g_bone_snapshot[ i ].store(
					packed == k_bone_invalid ? k_bone_invalid - 1 : packed,
					std::memory_order_release );
			}
		}

		[[nodiscard]] inline const char* status_name( preview::status status )
		{
			switch ( status )
			{
			case preview::status::missing_patterns:    return "assinaturas do panorama desatualizadas";
			case preview::status::waiting_for_request: return "aguardando selecao";
			case preview::status::waiting_for_item:   return "montando item nativo";
			case preview::status::waiting_for_panel:  return "sem raiz do panorama (hud/menu)";
			case preview::status::waiting_for_texture:return "aguardando textura de composicao";
			case preview::status::invalid_custom_model: return "modelo custom invalido ou materiais ausentes";
			case preview::status::custom_model_unavailable: return "modelo custom nao carregou no preview";
			case preview::status::waiting_for_model: return "carregando modelo custom";
			case preview::status::ready:              return "pronto";
			default:                                  return "nao inicializado";
			}
		}

	} // namespace detail

} // namespace features::preview::panorama

// O JS do painel fica fora do namespace so pra nao virar uma parede de
// indentacao — e uma string, nao codigo C++.
namespace features::preview::panorama::detail {

	// ─── criacao do painel ───────────────────────────────────────────────────
	// Cria um container invisivel (opacity 0.01, z-index -99999, hittest off) e
	// dentro dele o painel de preview do jogo pedindo composition layer com o
	// NOSSO nome de textura. O jogo desenha nele normalmente; a gente so le.
	bool create_panel(
		panorama_ui_panel* context,
		const char* panel_id,
		const char* texture_name,
		std::uint64_t item_id,
		preview::presentation mode,
		const std::string& model_path,
		bool custom_model,
		bool counter_terrorist,
		bool loadout_player,
		int capture_sticker_slot,
		std::uint32_t viewport_w,
		std::uint32_t viewport_h,
		bool comparison,
		int placement_mode )
	{
		if ( mode == preview::presentation::player )
		{
			reset_preview_player_capture( );

			// Arma a captura do ponteiro do painel: o JS logo abaixo chama um
			// metodo nativo passando o painel, e o hook fica com ele.
			g_player_panel.store( nullptr, std::memory_order_release );
			g_player_panel_armed.store( true, std::memory_order_release );
		}

        const auto escaped_model = preview::custom_model::js_escape(model_path);
		static std::array<char, 18432> script{};

		const auto rotation_x = g_rotation_x.load( std::memory_order_acquire );
		const auto rotation_y = g_rotation_y.load( std::memory_order_acquire );

		// O MapPlayerPreviewPanel atual usa a camera de loadout CT pros dois lados;
		// a camera T nao produz composition layer confiavel neste build.
		( void ) counter_terrorist;
		constexpr const char* player_camera{ "cam_loadoutmenu_ct" };

		const auto written = std::snprintf(
			script.data( ),
			script.size( ),
			R"JS((function(){
const root=$.GetContextPanel();

if(typeof InventoryAPI==='undefined'){
    return;
}


const panelId='%s';
const containerId=panelId+'_container';
const textureName='%s';
const itemId=BigInt('%llu');
const rotationX=%f;
const rotationY=%f;
const playerPreview=%s;
const playerModel='%s';
const customModel=%s;
const playerCamera='%s';
const captureStickerSlot=%d;
const loadoutPlayer=%s;
const loadoutTeam='%s';
const comparison=%s;
const comparisonGeneration=%u;
const placementMode=%d;


function createContainer(){
    // 'position' + 'align', NAO 'x'/'y': x/y nao existem como propriedade de
    // estilo no Panorama e eram ignoradas silenciosamente. Sem posicionamento
    // explicito o container dependia do flow do pai — na raiz do HUD isso ainda
    // dava uma caixa valida, mas na raiz do MENU INICIAL nao, e nenhuma
    // composition layer era realizada (log: matched=0 e so as layers internas do
    // Panorama em `vistos`).
    const container=$.CreatePanel('Panel',root,containerId,{
        hittest:false,
        style:'position: 0px 0px 0px; align: start start; width: %upx; height: %upx; opacity: 0.01; brightness: 0.0; wash-color: #00000000; z-index: -99999;'
    });

    if(container){
        container.hittest=false;
        container.hittestchildren=false;
    }

    return container;
}

function configurePanel(panel){
    if(!panel){
        return;
    }

    panel.hittest=false;
    panel.hittestchildren=false;

    try{
        if(typeof panel.SetRenderInterval==='function'){
            panel.SetRenderInterval(1);
        }
    }catch(e){
    }

    panel.SetAttributeString('amphs_model_preview_source','native-model-preview');
    if(customModel && playerPreview){
        try{InventoryAPI.PreviewStickerInModelPanel('amphs_model:'+comparisonGeneration,-424243,panel);}catch(e){}
    }

    try{
        panel.SetHideStaticGeometry(true);
        panel.SetHideParticles(true);
        panel.SetTransparentBackground(true);
    }catch(e){
    }
}

function applyRotation(panel,entityName){
    if(!panel){
        return;
    }

    try{panel.SetRotation(rotationX,rotationY,0.0);}catch(e){}

    if(entityName){
        try{
            panel.FireEntityInput(entityName,'SetAngles',String(rotationY)+' '+String(rotationX)+' 0');
        }catch(e){
        }
    }
}

function createPlayerPreview(occluded, sharedContainer){
    if(!playerModel){
        return;
    }

    const container=sharedContainer || createContainer();

    if(!container){
        return;
    }

    // ⚠️ Cena de INSPECT, nao 'ui/buy_menu'.
    //
    // O buy_menu so existe em partida: no MENU INICIAL o painel era criado mas a
    // cena nunca carregava, entao nenhuma composition layer com o nosso nome
    // aparecia (log: vistos=[panel, imgshadow_outset, textshadow_blur, base] e
    // matched=0, so as layers internas do Panorama). Era por isso que a arma
    // funcionava no menu e o AGENTE nao — a arma ja usa mapa vanity.
    //
    // O vanity + camera de inspect e o que o proprio jogo usa pra inspecionar
    // personagem fora de partida, e e o que o vixy antigo usava.
    const playerMap=getMapName();

    const panel=$.CreatePanel('MapPlayerPreviewPanel',container,panelId+(occluded?'_occluded':''),{
        'require-composition-layer':'true',
        'composition-layer-texture-name':textureName+(occluded?'_occluded':''),
        'transparent-background':'false',
        'disable-depth-of-field':'false',
        map:playerMap,
        camera:'cam_char_inspect_wide_intro',
        playermodel:playerModel,
        playername:'vanity_character',
        initial_entity:'vanity_character',
        animgraphcharactermode:'inventory-inspect',
        animgraphturns:'false',
        player:'true',
        mouse_rotate:'true',
        sync_spawn_addons:'true',
        'pin-fov':'vertical',
        csm_split_plane0_distance_override:'250.0',
        style:'position: 0px 0px 0px; width: 100%%; height: 100%%; opacity: 1.0;'
    });

    if(!panel){
        try{container.DeleteAsync(0.0);}catch(e){}
        return;
    }

    configurePanel(panel);
    panel.Data().loadedMap=playerMap;

    try{
        if(!customModel && typeof panel.EquipPlayerWithItem==='function'){
            panel.SetPlayerCharacterItemID(String(itemId));
            if(loadoutPlayer && typeof LoadoutAPI!=='undefined') {
                panel.EquipPlayerWithItem(LoadoutAPI.GetItemID(loadoutTeam,'secondary0'));
                panel.EquipPlayerWithItem(LoadoutAPI.GetItemID(loadoutTeam,'clothing_hands'));
            } else {
                panel.EquipPlayerWithItem(itemId);
            }
        }
    }catch(e){
    }

    try{panel.SetReadyForDisplay(true);}catch(e){}

    // Sonda pra capturar o ponteiro do painel no lado nativo. Nao sei qual nome
    // o Panorama expoe pro GetBonePositionInPanelSpace, entao tenta varios: o
    // try/catch faz o nome errado nao custar nada, e o certo dispara o hook.
    // Repetida algumas vezes porque o pawn e o esqueleto nascem assincronos.
    let probes=0;
    const probe=function(){
        try{
            if(!panel || (panel.IsValid && !panel.IsValid())){
                return;
            }

            // Fixed, identical framing for the two material views. Keep model
            // animation, but do not blend two independent camera timelines.
            if(comparison){
                try{panel.TransitionToCamera('cam_char_inspect_wide_intro',0);}catch(e){}
            }

            const names=['GetBonePositionInPanelSpace','GetBonePosition','BonePositionInPanelSpace'];

            for(let i=0;i<names.length;i++){
                try{
                    if(typeof panel[names[i]]==='function'){
                        panel[names[i]](comparison ? 'amphs_compare_'+comparisonGeneration+'_'+(occluded?'0':'1') : 'amphs_probe_bone');
                    }
                }catch(e){}
            }

            if(++probes<10 || comparison){
                $.Schedule(0.30,probe);
            }
        }catch(e){}
    };

    $.Schedule(0.30,probe);
    if(comparison && !occluded) createPlayerPreview(true,container);
}

function getMapName(){
    // No MENU INICIAL o GameInterfaceAPI pode nao estar no contexto, e o convar
    // pode devolver um mapa sem variante _vanity. Antes um return aqui abortava
    // a criacao do painel inteiro e nenhuma layer era criada — o log mostrava
    // so as layers internas do Panorama.
    let mapName='';

    try{
        if(typeof GameInterfaceAPI!=='undefined' && typeof GameInterfaceAPI.GetSettingString==='function'){
            mapName=GameInterfaceAPI.GetSettingString('ui_inspect_bkgnd_map');

            if(!mapName || mapName==='mainmenu'){
                mapName=GameInterfaceAPI.GetSettingString('ui_mainmenu_bkgnd_movie');
            }
        }
    }catch(e){
    }

    if(!mapName || mapName==='mainmenu'){
        mapName='de_mirage';
    }

    if(!mapName.endsWith('_vanity')){
        mapName=mapName+'_vanity';
    }

    return mapName;
}

function bindItem(panel,ready){
    if(!panel || !panel.IsValid()){
        return false;
    }

    panel.Data().itemId=itemId;
    panel.Data().active_item_idx=0;

    try{
        panel.SetActiveItem(0);
        if(panel.SetItemItemId(itemId,'')===false) return false;
    }catch(e){
        return false;
    }

    applyRotation(panel,'item');

    try{panel.SetReadyForDisplay(ready);}catch(e){}
    return true;
}

function createWeaponPreview(occluded, sharedContainer){
    const mapName=getMapName();
    const container=sharedContainer||createContainer();

    if(!container){
        return;
    }

    const panel=$.CreatePanel('MapItemPreviewPanel',container,panelId+(occluded?'_occluded':''),{
        'require-composition-layer':'true',
        'composition-layer-texture-name':textureName+(occluded?'_occluded':''),
        'transparent-background':'false',
        'disable-depth-of-field':'true',
        hide_while_waiting_for_composite_materials:'true',
        'pin-fov':'vertical',
        camera:'cam_default',
        player:'true',
        map:mapName,
        initial_entity:'item',
        mouse_rotate:'false',
        rotation_limit_x:'360',
        rotation_limit_y:'90',
        auto_rotate_x:comparison?'35':'0',
        auto_rotate_y:comparison?'6':'0',
        auto_rotate_period_x:'15',
        auto_rotate_period_y:'25',
        auto_recenter:false,
        panzoom_enabled:'true',
        tabindex:'auto',
        selectionpos:'auto',
        sticker_application_mode:placementMode===1&&!occluded?'true':'false',
        keychain_application_mode:placementMode===2&&!occluded?'true':'false',
        style:'width: 100%%; height: 100%%; opacity: 1.0;'
    });

    if(!panel){
        if(!sharedContainer){try{container.DeleteAsync(0.0);}catch(e){}}
        return;
    }

    configurePanel(panel);
    panel.Data().loadedMap=mapName;

    try{panel.SetReadyForDisplay(false);}catch(e){}

    // Captura o CUI_Item3dPanel nativo ANTES de bindar o item: uma vez bindado, o
    // CS2 pode pular o PreviewStickerInModelPanel quando o kit cacheado ja bate, e
    // ai o ponteiro do painel nunca chega ate nos.
    if(captureStickerSlot>=0 && !occluded){
        try{
            if(typeof InventoryAPI.PreviewStickerInModelPanel==='function'){
                InventoryAPI.PreviewStickerInModelPanel(String(itemId),captureStickerSlot,panel);
            }
        }catch(e){
        }
    }

    // Bind UMA vez so. SetItemItemId repetido reinicia/sobrepoe o trabalho
    // assincrono de composite material e chega a derrubar stickers ou mostrar a
    // arma base. A flag nativa de espera cobre o periodo inacabado.
    const bound=bindItem(panel,true);
    if(bound){
        // Bind token and generation together. The native preview model is NOT
        // C_EconEntity; its ownership comes from this exact dedicated panel.
        if(!occluded){try{InventoryAPI.PreviewStickerInModelPanel('amphs_weapon:'+comparisonGeneration+':'+String(itemId),-424243,panel);}catch(e){}}
        // Par do card PREVIEW: cada painel se identifica com o lado dele.
        if(comparison){try{InventoryAPI.PreviewStickerInModelPanel('amphs_wcompare:'+comparisonGeneration+':'+(occluded?'0':'1'),-424243,panel);}catch(e){}}
    }

    for(let i=0;i<=10;i++){
        const suffix=i===0?'':String(i);

        if(i!==0){
            panel.FireEntityInput('light_item'+suffix,'Disable');
            panel.FireEntityInput('light_item_new'+suffix,'Disable');
        }else{
            panel.FireEntityInput('light_item_new','Disable');
        }
    }

    try{
        const category=InventoryAPI.GetLoadoutCategory(itemId);

        if(category==='secondary'){
            panel.SetCSMSplitPlane0DistanceOverride(30.0);
        }else if(category==='smg'){
            panel.SetCSMSplitPlane0DistanceOverride(40.0);
        }else if(category==='rifle'){
            panel.SetCSMSplitPlane0DistanceOverride(55.0);
        }

        if(mapName==='warehouse_vanity' || mapName==='de_train_vanity' || mapName==='ui/acknowledge_item'){
            panel.SetBarnlightShadowScaleOverride(1.0);
        }else{
            panel.SetBarnlightShadowScaleOverride(4.0);
        }
    }catch(e){
    }

    function getWeaponCamera(){
        let defName='';

        try{defName=InventoryAPI.GetItemDefinitionName(itemId);}catch(e){}

        const cameras={
            weapon_awp:'7',
            weapon_aug:'3',
            weapon_sg556:'4',
            weapon_ssg08:'6',
            weapon_ak47:'4',
            weapon_m4a1_silencer:'6',
            weapon_famas:'4',
            weapon_g3sg1:'5',
            weapon_galilar:'3',
            weapon_m4a1:'4',
            weapon_scar20:'5',
            weapon_mp5sd:'3',
            weapon_xm1014:'4',
            weapon_m249:'6',
            weapon_ump45:'3',
            weapon_bizon:'3',
            weapon_mag7:'3',
            weapon_nova:'5',
            weapon_sawedoff:'3',
            weapon_negev:'5',
            weapon_usp_silencer:'2',
            weapon_elite:'2',
            weapon_tec9:'2',
            weapon_revolver:'2',
            weapon_c4:'3',
            weapon_taser:'0'
        };

        if(cameras[defName]!==undefined){
            return cameras[defName];
        }

        // Faca nao esta no mapa acima e cai no default '3'. A camera '0' (a de
        // pistola) chegou perto demais e a lamina saia cortada; '2' e o meio
        // termo que cabe inteira no slot.
        if(defName.indexOf('weapon_knife')===0 || defName==='weapon_bayonet'){
            return '2';
        }

        let category='';

        try{category=InventoryAPI.GetLoadoutCategory(itemId);}catch(e){}

        if(category==='secondary'){
            return '0';
        }

        if(category==='smg'){
            return '2';
        }

        return '3';
    }

    try{panel.TransitionToCamera('cam_'+getWeaponCamera(),0);}catch(e){}
    if(comparison && !occluded) createWeaponPreview(true,container);
}

function createNow(){
    if(root.FindChildTraverse(panelId) || root.FindChildTraverse(containerId)){
        return;
    }

    if(playerPreview){
        createPlayerPreview();
    }else{
        createWeaponPreview();
    }
}

createNow();
})();)JS",
			panel_id,
			texture_name,
			static_cast< unsigned long long >( item_id ),
			rotation_x,
			rotation_y,
			mode == preview::presentation::player ? "true" : "false",
			escaped_model.c_str( ),
			custom_model ? "true" : "false",
			player_camera,
			capture_sticker_slot,
			loadout_player ? "true" : "false",
			counter_terrorist ? "ct" : "t",
			comparison ? "true" : "false",
			g_active_generation.load(std::memory_order_acquire),
			placement_mode,
			viewport_w,
			viewport_h );

		if ( written <= 0 || static_cast< std::size_t >( written ) >= script.size( ) )
		{
			return false;
		}

		return run_script( context, script.data( ) );
	}

	bool apply_rotation( panorama_ui_panel* context, const char* panel_id, preview::presentation mode, float rotation_x, float rotation_y )
	{
		if ( !context || !panel_id || !*panel_id )
		{
			return false;
		}

		if ( mode == preview::presentation::player )
		{
			// The comparison pair uses the same native camera and default facing.
			// The single-player rotation cache belongs to inventory inspection.
			return g_requested_comparison.load(std::memory_order_acquire) || apply_player_scene_node_rotation( rotation_x );
		}

		char script[ 1536 ]{};

		const auto written = std::snprintf(
			script,
			sizeof( script ),
			R"JS((function(){
const p=$.GetContextPanel().FindChildTraverse('%s');
if(!p||!p.IsValid())return;
const yaw=%f;
const pitch=%f;
try{p.SetRotation(yaw,pitch,0.0);}catch(e){}
try{p.SetRotation(yaw,pitch);}catch(e){}
try{p.FireEntityInput('item','SetAngles',String(pitch)+' '+String(yaw)+' 0');}catch(e){}
})();)JS",
			panel_id,
			rotation_x,
			rotation_y );

		if ( written <= 0 || static_cast< std::size_t >( written ) >= sizeof( script ) )
		{
			return false;
		}

		return run_script( context, script );
	}

	// "Estaciona" o painel: para de desenhar e some, mas nao morre. Usado enquanto
	// o candidato constroi, pra manter o frame congelado na tela.
	bool park_panel( panorama_ui_panel* context, const char* panel_id )
	{
		if ( !context || !panel_id || !*panel_id )
		{
			return false;
		}

		char script[ 1024 ]{};

		const auto written = std::snprintf(
			script,
			sizeof( script ),
			R"JS((function(){
const root=$.GetContextPanel();
const panelId='%s';
const p=root.FindChildTraverse(panelId);
const c=root.FindChildTraverse(panelId+'_container');
if(p && p.IsValid()){
    try{p.SetReadyForDisplay(false);}catch(e){}
}
if(c && c.IsValid()){
    try{c.style.visibility='collapse';}catch(e){}
}else if(p && p.IsValid()){
    try{p.style.visibility='collapse';}catch(e){}
}
})();)JS",
			panel_id );

		if ( written <= 0 || static_cast< std::size_t >( written ) >= sizeof( script ) )
		{
			return false;
		}

		return run_script( context, script );
	}

	void delete_panel( panorama_ui_panel* context, const char* panel_id )
	{
		// O painel que morre pode ser o de player que o ESP esta lendo. Soltar o
		// ponteiro aqui fecha a janela entre a destruicao e a proxima captura.
		g_player_panel.store( nullptr, std::memory_order_release );

		for ( auto& slot : g_bone_snapshot )
		{
			slot.store( k_bone_invalid, std::memory_order_release );
		}

		if ( !context || !panel_id || !*panel_id )
		{
			return;
		}

		char script[ 512 ]{};

		const auto written = std::snprintf(
			script,
			sizeof( script ),
			R"JS((function(){
const root=$.GetContextPanel();
const panelId='%s';
const c=root.FindChildTraverse(panelId+'_container');
if(c){
    c.DeleteAsync(0.0);
    return;
}
const p=root.FindChildTraverse(panelId);
if(p)p.DeleteAsync(0.0);
})();)JS",
			panel_id );

		if ( written > 0 && static_cast< std::size_t >( written ) < sizeof( script ) )
		{
			run_script( context, script );
		}
	}

	void reset_active_frame( )
	{
		// Invalida a publicacao ANTES: assim o get_frame( ) nunca associa a textura
		// de um modo antigo a um modo recem-pedido.
		g_published_valid.store( false, std::memory_order_release );
		g_published_comparison.store(false, std::memory_order_release);
		{
			std::lock_guard lock{g_comparison_mutex};
			if (g_occluded_current.texture) g_occluded_current.texture->Release();
			g_occluded_current = {};
		}
		g_preview_binding.store( nullptr, std::memory_order_release );
		clear_staged_frame( );

		auto* previous = g_current_texture.exchange( nullptr, std::memory_order_acq_rel );

		g_current_width.store( 0, std::memory_order_release );
		g_current_height.store( 0, std::memory_order_release );
		g_promoted_generation.store( 0, std::memory_order_release );

		if ( previous )
		{
			previous->Release( );
		}
	}

	void reset_panel_state( )
	{
		g_comparison_model.clear();
		for (auto& handle : g_comparison_handles) handle.store(0xFFFFFFFFu, std::memory_order_release);
		g_build_comparison.store(false, std::memory_order_release);
		g_applied_comparison = false;
		g_build_placement.store( 0, std::memory_order_release );
		g_applied_placement = 0;
		for (auto& entity : g_comparison_entities) entity.store(0, std::memory_order_release);
		g_build_promoted.store( false, std::memory_order_release );
		g_build_complex.store( false, std::memory_order_release );
		g_current_panel_parked.store( false, std::memory_order_release );

		g_current_context = nullptr;
		g_build_context = nullptr;

		g_applied_def = 0;
		g_applied_item_id = 0;
		g_applied_revision = 0;
		g_edit_in_flight.store(false, std::memory_order_release);
		g_applied_complex = false;
		g_applied_mode = preview::presentation::weapon;

		g_build_def = 0;
		g_build_item_id = 0;
		g_build_revision.store( 0, std::memory_order_release );
		g_build_complex_value = false;
		g_build_mode = preview::presentation::weapon;

		g_current_panel_id[ 0 ] = '\0';
		g_build_panel_id[ 0 ] = '\0';
		g_build_texture_name[ 0 ] = '\0';

		g_retire_release_at = {};
		g_preview_binding.store( nullptr, std::memory_order_release );
		g_item_3d_panel.store( nullptr, std::memory_order_release );
		g_capture_sticker_slot.store( -1, std::memory_order_release );
		g_capture_armed.store( false, std::memory_order_release );
		g_zero_sticker_release_pending.store( false, std::memory_order_release );
		g_last_effective_sticker_count.store( 0, std::memory_order_release );
		g_last_sticker_def.store( 0, std::memory_order_release );
	}

	void remove_hook( hooking::jmp& hook )
	{
		if ( hook.is_enabled( ) )
		{
			hook.disable( );
		}

		hook.reset( );
	}

	std::uintptr_t __fastcall hk_input_cursor_pos( void* self, float* x, float* y, void* window )
	{
		const auto result = g_pick_cursor_hook.call<std::uintptr_t>( self, x, y, window );
		if ( reinterpret_cast< std::uintptr_t >( _ReturnAddress( ) ) == g_pick_cursor_return
			&& ( g_requested_placement.load( std::memory_order_acquire ) & 0xff ) == static_cast< int >( preview::placement::keychain )
			&& g_pick_valid.load( std::memory_order_acquire ) && x && y )
		{
			*x = g_pick_px.load( std::memory_order_acquire );
			*y = g_pick_py.load( std::memory_order_acquire );
			g_pick_overrides.fetch_add( 1, std::memory_order_relaxed );
		}
		return result;
	}

	// ── posicionamento nativo: thread do jogo ────────────────────────────────
	// SEH puro (sem objeto C++ no frame): os handlers sao virtuais do
	// CUI_Item3dPanel e os indices andam por build.
	std::uintptr_t seh_panel_event( void* panel, int index, void* event )
	{
		__try
		{
			const auto vtable = *reinterpret_cast< std::uintptr_t** >( panel );
			using fn_t = std::uintptr_t( __fastcall* )( void*, void* );
			return reinterpret_cast< fn_t >( vtable[ index ] )( panel, event ) | 0x100;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return 0;
		}
	}

	bool seh_panel_move( void* panel, float x, float y )
	{
		__try
		{
			const auto vtable = *reinterpret_cast< std::uintptr_t** >( panel );
			using fn_t = void( __fastcall* )( void*, float, float );
			reinterpret_cast< fn_t >( vtable[ k_item_panel_vt_mouse_move ] )( panel, x, y );
			return true;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return false;
		}
	}

	// vtable dentro do client.dll = ainda e um painel vivo nosso conhecido
	[[nodiscard]] bool plausible_item_panel( void* panel )
	{
		if ( !panel )
			return false;
		static std::uintptr_t client_lo{}, client_hi{};
		if ( !client_lo )
		{
			client_lo = memory::get_module_base( "client.dll" );
			client_hi = client_lo ? client_lo + memory::get_module_size( client_lo ) : 0;
		}
		const auto vtable = memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( panel ) ).value_or( 0 );
		return client_lo && vtable >= client_lo && vtable < client_hi;
	}

	void publish_placement( bool active, int slot, float x, float y, float rotation, float scale )
	{
		std::lock_guard lock{ g_placement_mutex };
		g_placement_out.active = active;
		g_placement_out.touched = active && g_placement_touched;
		g_placement_out.slot = slot;
		g_placement_out.offset_x = x;
		g_placement_out.offset_y = y;
		g_placement_out.rotation = rotation;
		g_placement_out.scale = scale;
	}

	void tick_placement( )
	{
		const auto encoded = g_requested_placement.load( std::memory_order_acquire );
		const auto mode = encoded & 0xff;
		// slot/modo novo = sessao nova: o "ja mexeu" da anterior nao vale
		if ( encoded != g_placement_last_encoded )
		{
			g_placement_last_encoded = encoded;
			g_placement_touched = false;
			g_placement_dragging = false;
		}

		std::vector<placement_event_t> events{};
		{
			std::lock_guard lock{ g_placement_mutex };
			events.swap( g_placement_events );
		}

		if ( mode == 0 )
		{
			if ( g_placement_seeded_panel )
			{
				g_placement_seeded_panel = nullptr;
				g_placement_touched = false;
				publish_placement( false, -1, 0.f, 0.f, 0.f, 0.f );
				// devolve as globais da ferramenta ao estado "sem aplicacao"
				if ( const auto slot_ptr = PATTERN( patterns::sticker_tool_slot ) )
					(void) memory::safe_write<int>( slot_ptr, -1 );
				if ( const auto index_ptr = PATTERN( patterns::sticker_tool_index ) )
					(void) memory::safe_write<int>( index_ptr, -1 );
			}
			return;
		}

		auto* const panel = g_item_3d_panel.load( std::memory_order_acquire );
		const auto now = std::chrono::steady_clock::now( );
		const auto log_due = now - g_placement_last_log >= std::chrono::seconds( 1 );

		if ( !plausible_item_panel( panel ) )
		{
			if ( log_due )
			{
				g_placement_last_log = now;
				logging::console::print( xs( "[placement] sem painel de item valido (panel={:#x})" ), reinterpret_cast< std::uintptr_t >( panel ) );
			}
			publish_placement( false, -1, 0.f, 0.f, 0.f, 0.f );
			return;
		}

		const auto base = reinterpret_cast< std::uintptr_t >( panel );
		const auto sticker_mode = memory::safe_read<std::uint8_t>( base + k_item_panel_sticker_mode ).value_or( 0 );
		const auto any_mode = memory::safe_read<std::uint8_t>( base + k_item_panel_any_apply_mode ).value_or( 0 );

		const auto slot_ptr = PATTERN( patterns::sticker_tool_slot );
		const auto offset_ptr = PATTERN( patterns::sticker_tool_offset );
		const auto rotation_ptr = PATTERN( patterns::sticker_tool_rotation );
		const auto scale_ptr = PATTERN( patterns::sticker_tool_scale );
		const auto pick_ptr = PATTERN( patterns::item_panel_pick_hit );

		// O setup nativo so escolhe slot/indice quando o item do painel e uma
		// FERRAMENTA de adesivo (inventario real). O nosso e a arma com o adesivo
		// ja no slot: sem isto as duas globais ficam -1 e a projecao nao roda.
		//
		// As duas NAO sao a mesma coisa (RE 2026-11-11, changer/sticker_markup.hpp):
		//  - "slot"  = Index do StickerMarkup do modelo: a referencia do offset. A
		//    projecao (sub_180E6FE50) procura a marcacao com esse Index na malha em
		//    uso e, se nao acha, retorna sem publicar nada (o arraste morria);
		//  - "index" = qual dos 5 adesivos do material esta sendo movido.
		// Antes as duas recebiam o slot: o 5o adesivo travava em toda arma cujo
		// modelo nao tem a marcacao 4 (AK, AWP, M4A4, Glock... e Deagle legacy).
		const auto index_ptr = PATTERN( patterns::sticker_tool_index );
		const auto wanted_slot = ( ( encoded >> 8 ) & 0xff ) - 1;
		const auto wanted_ref = ( ( encoded >> 16 ) & 0xff ) > 0 ? ( ( encoded >> 16 ) & 0xff ) - 1 : wanted_slot;
		if ( mode == static_cast< int >( preview::placement::sticker ) && wanted_slot >= 0 && slot_ptr && index_ptr && any_mode )
		{
			if ( memory::safe_read<int>( slot_ptr ).value_or( -2 ) != wanted_ref )
				(void) memory::safe_write<int>( slot_ptr, wanted_ref );
			if ( memory::safe_read<int>( index_ptr ).value_or( -2 ) != wanted_slot )
				(void) memory::safe_write<int>( index_ptr, wanted_slot );
		}

		const auto tool_slot = slot_ptr ? memory::safe_read<int>( slot_ptr ).value_or( -1 ) : -1;

		if ( !any_mode )
		{
			if ( log_due )
			{
				g_placement_last_log = now;
				logging::console::print( xs( "[placement] painel {:#x} ainda sem modo de aplicacao (0x810={} 0x812={})" ), base, sticker_mode, any_mode );
			}
			publish_placement( false, -1, 0.f, 0.f, 0.f, 0.f );
			return;
		}

		// ponto de partida: os valores atuais do slot, uma vez por painel
		{
			bool seed_now{};
			float seed[ 3 ]{};
			const auto serial = g_item_3d_panel_serial.load( std::memory_order_acquire );
			{
				std::lock_guard lock{ g_placement_mutex };
				if ( g_placement_seeded_panel != panel || g_placement_seeded_serial != serial )
					g_placement_seed_pending = true;
				if ( g_placement_seed_pending && tool_slot >= 0 && mode == static_cast< int >( preview::placement::sticker ) )
				{
					seed_now = true;
					g_placement_seed_pending = false;
					std::memcpy( seed, g_placement_seed, sizeof( seed ) );
				}
			}
			if ( seed_now )
			{
				(void) memory::safe_write<float>( base + k_item_panel_place_offset, seed[ 0 ] );
				(void) memory::safe_write<float>( base + k_item_panel_place_offset + 4, seed[ 1 ] );
				(void) memory::safe_write<float>( base + k_item_panel_place_rotation, seed[ 2 ] );
				g_placement_seeded_panel = panel;
				g_placement_seeded_serial = serial;
				g_placement_touched = false;
				g_placement_dragging = false;
				logging::console::print( xs( "[placement] semente aplicada no painel {:#x}: slot={} ref={} x={:.3f} y={:.3f} rot={:.1f}" ),
					base, wanted_slot, tool_slot, seed[ 0 ], seed[ 1 ], seed[ 2 ] );
			}
		}

		for ( const auto& ev : events )
		{
			// o picking da render nao enxerga o painel escondido: "cursor sobre
			// o item" vem do nosso retangulo de preview (so chega evento de la)
			if ( pick_ptr )
				(void) memory::safe_write<std::uint8_t>( pick_ptr, 1 );

			alignas( 16 ) std::uint8_t data[ 64 ]{};
			std::uintptr_t ok{ 1 };
			switch ( ev.type )
			{
			case preview::pointer_event::down:
				ok = seh_panel_event( panel, k_item_panel_vt_mouse_down, data );
				g_placement_touched = true;
				g_placement_dragging = true;
				g_placement_drag_start[ 0 ] = ev.x;
				g_placement_drag_start[ 1 ] = ev.y;
				break;
			case preview::pointer_event::up:
				// o handler soma o +0x81C no +0x824: entrega o delta final antes
				if ( g_placement_dragging )
				{
					(void) memory::safe_write<float>( base + k_item_panel_drag_delta, ev.x - g_placement_drag_start[ 0 ] );
					(void) memory::safe_write<float>( base + k_item_panel_drag_delta + 4, ev.y - g_placement_drag_start[ 1 ] );
				}
				ok = seh_panel_event( panel, k_item_panel_vt_mouse_up, data );
				g_placement_dragging = false;
				break;
			case preview::pointer_event::wheel:
				*reinterpret_cast< int* >( data + 16 ) = ev.wheel;
				ok = seh_panel_event( panel, k_item_panel_vt_mouse_wheel, data );
				g_placement_touched = true;
				break;
			case preview::pointer_event::move:
				ok = seh_panel_move( panel, ev.x, ev.y ) ? 1 : 0;
				// O nativo mede o arrasto pelo cursor do INPUT do jogo, que fica
				// parado com o menu aberto (o menu segura o mouse): o delta dele
				// sai 0. O nosso vem do preview, ja normalizado pela largura e
				// zoom — mesma escala do nativo (fracao da largura da tela).
				if ( g_placement_dragging )
				{
					(void) memory::safe_write<float>( base + k_item_panel_drag_delta, ev.x - g_placement_drag_start[ 0 ] );
					(void) memory::safe_write<float>( base + k_item_panel_drag_delta + 4, ev.y - g_placement_drag_start[ 1 ] );
				}
				break;
			}
			if ( !ok )
			{
				logging::console::print( xs( "[placement] handler {} do painel {:#x} falhou (SEH)" ), static_cast< int >( ev.type ), base );
				break;
			}
		}

		const bool keychain = mode == static_cast< int >( preview::placement::keychain );
		const auto kc_ptr = keychain ? PATTERN( patterns::keychain_tool_offset ) : 0;
		const auto src = keychain ? kc_ptr : offset_ptr;
		const auto x = src ? memory::safe_read<float>( src ).value_or( 0.f ) : 0.f;
		const auto y = src ? memory::safe_read<float>( src + 4 ).value_or( 0.f ) : 0.f;
		const auto z = keychain && kc_ptr ? memory::safe_read<float>( kc_ptr + 8 ).value_or( 0.f ) : 0.f;
		const auto rotation = !keychain && rotation_ptr ? memory::safe_read<float>( rotation_ptr ).value_or( 0.f ) : 0.f;
		const auto scale = !keychain && scale_ptr ? memory::safe_read<float>( scale_ptr ).value_or( 0.f ) : 0.f;
		// pro menu vai o SLOT do adesivo (a global "slot" do jogo e a referencia)
		publish_placement( true, keychain ? 0 : ( tool_slot == wanted_ref ? wanted_slot : -1 ), x, y, rotation, scale );
		{
			std::lock_guard lock{ g_placement_mutex };
			g_placement_out.offset_z = z;
		}

		if ( log_due && keychain )
		{
			g_placement_last_log = now;
			logging::console::print( xs( "[placement] chaveiro painel={:#x} 0x811={} kc x={:.3f} y={:.3f} z={:.3f} | pick valido={} px={:.0f},{:.0f} overrides={} hook={} ret={:#x} pickhit={}" ),
				base, memory::safe_read<std::uint8_t>( base + k_item_panel_sticker_mode + 1 ).value_or( 0 ), x, y, z,
				g_pick_valid.load( ), g_pick_px.load( ), g_pick_py.load( ), g_pick_overrides.load( ), g_pick_cursor_hook.is_enabled( ), g_pick_cursor_return,
				pick_ptr ? memory::safe_read<std::uint8_t>( pick_ptr ).value_or( 0 ) : 0 );
		}
		else if ( log_due )
		{
			g_placement_last_log = now;
			logging::console::print( xs( "[placement] painel={:#x} 0x810={} slot={} ref={} tool x={:.3f} y={:.3f} rot={:.1f} scale={:.2f} | painel x={:.3f} y={:.3f} rot={:.1f} | pats slot={} off={} rot={} scale={} pick={}" ),
				base, sticker_mode, wanted_slot, tool_slot, x, y, rotation, scale,
				memory::safe_read<float>( base + k_item_panel_place_offset ).value_or( -99.f ),
				memory::safe_read<float>( base + k_item_panel_place_offset + 4 ).value_or( -99.f ),
				memory::safe_read<float>( base + k_item_panel_place_rotation ).value_or( -99.f ),
				slot_ptr != 0, offset_ptr != 0, rotation_ptr != 0, scale_ptr != 0, pick_ptr != 0 );
		}
	}

} // namespace features::preview::panorama::detail

namespace features::preview::panorama {

	bool initialize( ID3D11Device* device, ID3D11DeviceContext* context )
	{
		using namespace detail;

		if ( !device || !context )
		{
			return false;
		}

		shutdown( );

		g_panel_session_id = ( static_cast< std::uint64_t >( now_rep( ) ) << 16 )
			^ static_cast< std::uint64_t >( GetCurrentProcessId( ) );

		g_device = device;
		g_context = context;
		g_device->AddRef( );
		g_context->AddRef( );

		g_ui_engine = reinterpret_cast< panorama_ui_engine** >( PATTERN( patterns::panorama_ui_engine ) );
		g_main_menu_panel = reinterpret_cast< panorama_panel_2d** >( PATTERN( patterns::panorama_main_menu_panel ) );
		g_hud_panel = reinterpret_cast< panorama_panel_2d** >( PATTERN( patterns::panorama_hud_panel ) );
		g_run_script = reinterpret_cast< run_script_t >( PATTERN( patterns::panorama_run_script ) );

		if ( !g_ui_engine || !g_run_script || ( !g_main_menu_panel && !g_hud_panel ) )
		{
			logging::console::print( xs( "[preview] panorama: pattern base faltando\n" ) );
			g_status.store( preview::status::missing_patterns, std::memory_order_release );
			return false;
		}

		if ( !item::initialize( ) )
		{
			g_status.store( preview::status::missing_patterns, std::memory_order_release );
			return false;
		}

		// Rotacao do agente depende de capturar o preview player no construtor.
		// Falhar aqui NAO e fatal: o preview de arma continua funcionando.
		if ( const auto ctor = PATTERN( patterns::preview_player_ctor ) )
		{
			MEMORY_BASIC_INFORMATION info{};
			const auto executable = VirtualQuery( reinterpret_cast< void* >( ctor ), &info, sizeof( info ) ) == sizeof( info )
				&& info.State == MEM_COMMIT
				&& ( info.Protect & ( PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY ) ) != 0;

			if ( executable && g_preview_player_ctor_hook.create( reinterpret_cast< void* >( ctor ), &hk_preview_player_ctor ) )
			{
				g_preview_player_ctor_hook.enable( );
			}
		}

		g_release_composite_materials = reinterpret_cast< release_composite_materials_t >(
			PATTERN( patterns::release_composite_materials ) );

		// Captura do painel de player. Falhar aqui NAO e fatal: o preview continua
		// funcionando, so o ESP em cima dele fica sem os ossos reais.
		if ( const auto bone_position = PATTERN( patterns::get_bone_position_in_panel_space ) )
		{
			if ( g_bone_position_hook.create( reinterpret_cast< void* >( bone_position ), &hk_get_bone_position_in_panel_space ) )
			{
				g_bone_position_hook.enable( );
				g_bone_hook_ready.store( true, std::memory_order_release );
			}
		}

		if ( const auto sticker_panel = PATTERN( patterns::preview_sticker_in_model_panel ) )
		{
			if ( g_preview_sticker_hook.create( reinterpret_cast< void* >( sticker_panel ), &hk_preview_sticker_in_model_panel ) )
			{
				g_preview_sticker_hook.enable( );
				g_loadout_bridge_available = true;
			}
		}

		// cursor do picking (charm): GetCursorPos = vtable do input system +0x178
		{
			const auto owner = PATTERN( patterns::input_system_cursor_owner );
			g_pick_cursor_return = PATTERN( patterns::pick_cursor_return );
			const auto input = owner ? memory::safe_read<std::uintptr_t>( owner ).value_or( 0 ) : 0;
			const auto vtable = input ? memory::safe_read<std::uintptr_t>( input ).value_or( 0 ) : 0;
			const auto cursor_fn = vtable ? memory::safe_read<std::uintptr_t>( vtable + 0x178 ).value_or( 0 ) : 0;
			if ( cursor_fn && g_pick_cursor_return
				&& g_pick_cursor_hook.create( reinterpret_cast< void* >( cursor_fn ), &hk_input_cursor_pos ) )
			{
				g_pick_cursor_hook.enable( );
			}
			logging::console::print( xs( "[placement] gancho do cursor do picking: owner={:#x} input={:#x} fn={:#x} ret={:#x} ativo={}" ),
				owner, input, cursor_fn, g_pick_cursor_return, g_pick_cursor_hook.is_enabled( ) );
		}

		const auto create_render_targets = PATTERN( patterns::panorama_create_render_targets );

		if ( !create_render_targets
			|| !g_create_render_targets_hook.create( reinterpret_cast< void* >( create_render_targets ), &hk_create_panorama_render_targets ) )
		{
			logging::console::print( xs( "[preview] panorama: hook de create render targets falhou\n" ) );
			g_status.store( preview::status::missing_patterns, std::memory_order_release );
			return false;
		}

		g_create_render_targets_hook.enable( );

		// Hook opcional de cache hit: o de criacao ja basta se este faltar.
		if ( const auto acquire = PATTERN( patterns::panorama_acquire_layer_rt ) )
		{
			if ( g_acquire_layer_rt_hook.create( reinterpret_cast< void* >( acquire ), &hk_acquire_panorama_layer_rt ) )
			{
				g_acquire_layer_rt_hook.enable( );
			}
		}

		g_initialized.store( true, std::memory_order_release );
		g_status.store( preview::status::waiting_for_request, std::memory_order_release );

		// Loga os ponteiros resolvidos: se a raiz do menu vier nula ou absurda, o
		// pattern pegou o global errado e nenhum painel vai nascer la.
		{
			const auto engine = g_ui_engine ? memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( g_ui_engine ) ).value_or( 0 ) : 0;
			const auto menu = g_main_menu_panel ? memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( g_main_menu_panel ) ).value_or( 0 ) : 0;
			const auto hud = g_hud_panel ? memory::safe_read<std::uintptr_t>( reinterpret_cast< std::uintptr_t >( g_hud_panel ) ).value_or( 0 ) : 0;

			logging::console::print(
				xs( "[preview] panorama: pronto | engine={:#x} menu_panel={:#x} hud_panel={:#x}\n" ),
				engine, menu, hud );
		}
		return true;
	}

	void shutdown( )
	{
		using namespace detail;

		g_initialized.store( false, std::memory_order_release );
		disarm_root_probes( );

		// Nunca chamar RunScript da thread de unload do DLL. Toda conversa com o V8
		// mora no process_main_thread( ); o painel escondido morre junto com a raiz
		// do Panorama no teardown.
		g_panel_active.store( false, std::memory_order_release );
		g_current_panel_parked.store( false, std::memory_order_release );
		g_status.store( preview::status::uninitialized, std::memory_order_release );

		reset_active_frame( );
		release_mip_copy( );
		release_mip_copy( g_occluded_mip_copy );
		if ( g_readback.staging ) g_readback.staging->Release( );
		g_readback = {};

		remove_hook( g_acquire_layer_rt_hook );
		remove_hook( g_create_render_targets_hook );
		remove_hook( g_preview_player_ctor_hook );
		remove_hook( g_preview_sticker_hook );
		remove_hook( g_pick_cursor_hook );
		g_loadout_bridge_available = false;
        g_custom_failure_revision.store(0, std::memory_order_release);
        g_hidden_revision.store(0, std::memory_order_release);
        g_presented_revision.store(0, std::memory_order_release);
        g_custom_panel.store(nullptr, std::memory_order_release);
        g_custom_model_ready.store(true, std::memory_order_release);
        g_last_request_custom = false;
		changer::loadout::clear();
		g_bone_hook_ready.store( false, std::memory_order_release );
		remove_hook( g_bone_position_hook );

		item::shutdown( );

		if ( g_context )
		{
			g_context->Release( );
			g_context = nullptr;
		}

		if ( g_device )
		{
			g_device->Release( );
			g_device = nullptr;
		}

		g_ui_engine = nullptr;
		g_main_menu_panel = nullptr;
		g_hud_panel = nullptr;
		g_run_script = nullptr;
		g_release_composite_materials = nullptr;

		g_build_active.store( false, std::memory_order_release );
		reset_panel_state( );

		g_panel_session_id = 0;

		g_rotation_x.store( 0.0f, std::memory_order_release );
		g_rotation_y.store( 0.0f, std::memory_order_release );
		g_rotation_dirty.store( false, std::memory_order_release );

		g_preview_player.store( nullptr, std::memory_order_release );
		g_preview_player_vtable.store( nullptr, std::memory_order_release );
		g_preview_player_generation.store( 0, std::memory_order_release );
		g_preview_player_captured_at.store( 0, std::memory_order_release );

		g_rotation_observed_generation = 0;
		g_rotation_scene_node = nullptr;
		g_player_base_yaw = 0.0f;
		g_player_base_yaw_valid = false;
		g_rotation_stable_since = {};
		g_rotation_stable_yaw = 0.0f;
		g_rotation_stable_yaw_valid = false;

		g_published_mode.store( preview::presentation::weapon, std::memory_order_release );
		g_published_valid.store( false, std::memory_order_release );

		g_requested_def.store( 0, std::memory_order_release );
		g_requested_mode.store( preview::presentation::weapon, std::memory_order_release );
		g_last_request.store( 0, std::memory_order_release );
		g_active_generation.store( 0, std::memory_order_release );
		g_promoted_generation.store( 0, std::memory_order_release );
		g_freeze_requested.store( false, std::memory_order_release );
		g_freeze_complete.store( false, std::memory_order_release );
		g_reset_frame_requested.store( false, std::memory_order_release );
	}

	bool run_panorama_script( const char* script )
	{
		using namespace detail;

		if ( !script || !g_initialized.load( std::memory_order_acquire ) )
		{
			return false;
		}

		auto* context = get_active_context( );
		return context && run_script( context, script );
	}

	bool run_hud_panorama_script( const char* script )
	{
		using namespace detail;

		if ( !script || !g_initialized.load( std::memory_order_acquire ) )
		{
			return false;
		}

		// Sempre a raiz da HUD: get_active_context fixa no main menu depois que o
		// preview escolhe "raiz boa: menu", e ai paineis da HUD nao sao achados.
		auto* context = safe_get_ui_panel( g_hud_panel );
		return context && run_script( context, script );
	}

	bool run_panorama_script_bridged( const char* script )
	{
		using namespace detail;

		if ( !script || !g_initialized.load( std::memory_order_acquire ) || !g_loadout_bridge_available )
		{
			return run_panorama_script( script );
		}

		auto* context = get_active_context( );
		if ( !context )
		{
			return false;
		}

		g_loadout_bridge_armed = true;
		const auto ok = run_script( context, script );
		g_loadout_bridge_armed = false;
		return ok;
	}

	void process_main_thread( )
	{
		using namespace detail;
        if(const auto id=player_vote::take()) {
            auto* vote_context=g_initialized.load(std::memory_order_acquire)?get_active_context():nullptr;
            if(vote_context && g_loadout_bridge_available) {
                const auto script=player_vote::script(id);
                g_loadout_bridge_armed=true;
                const bool dispatched=run_script(vote_context,script.c_str());
                g_loadout_bridge_armed=false;
                if(!dispatched)player_vote::complete(id,"unavailable");
            } else player_vote::complete(id,"unavailable");
        }


		if ( !g_initialized.load( std::memory_order_acquire ) )
		{
			return;
		}

		release_preview_composite_for_zero_sticker( );
		tick_placement( );

		const auto now = std::chrono::steady_clock::now( );
		const auto last_request_rep = g_last_request.load( std::memory_order_acquire );

		if ( g_retire_release_at.time_since_epoch( ).count( ) != 0 && now >= g_retire_release_at )
		{
			g_retire_release_at = {};
			item::release_for_next_request( );
		}

		changer::random_loadout::tick();
        changer::equipment::tick();
		changer::equipment::inventory_tick();
		if (g_loadout_bridge_available) {
			// O card de item novo (ShowAcknowledgePopup) e o contrato de troca sao do
			// mainmenu.ts, que fica carregado mesmo com partida aberta (menu de pausa):
			// sempre no contexto do menu principal; HUD so de reserva.
			auto* inventory_context = safe_get_ui_panel( g_main_menu_panel );
			if ( !inventory_context ) inventory_context = get_active_context( );
			// Avisos do inventario local (contrato de troca recusado etc.).
			for (const auto& script : changer::equipment::take_scripts())
				if (inventory_context) run_script(inventory_context, script.c_str());
			if (auto fresh = changer::equipment::take_fresh(); !fresh.empty() && inventory_context) {
				// Resultado do contrato de troca sempre abre o card; Add item so se a
				// opcao nao estiver desligada e fora do lote do auto loadout. Jogando, o
				// card fica no menu de pausa e aparece quando ele abrir.
				const bool crafted = changer::equipment::take_craft_reveal();
				const bool reveal = crafted || (!settings::g_changer.inventory.no_reveal.value && !changer::random_loadout::active());
				const bool ran = run_script(inventory_context, changer::loadout::mark_new_script(fresh, reveal, crafted).c_str());
				logging::console::print(xs("[inventory] new items={} card={} crafted={} menu_context={} ran={}\n"),
					fresh.size(), reveal, crafted, inventory_context == safe_get_ui_panel( g_main_menu_panel ), ran);
			}
		}
		if (g_loadout_bridge_available && changer::loadout::wanted()) {
			static std::chrono::steady_clock::time_point last_poll{};
			const auto poll_now = std::chrono::steady_clock::now();
			if (poll_now - last_poll >= std::chrono::milliseconds{250}) {
				last_poll = poll_now;
				if (auto* loadout_context = get_active_context()) {
					g_loadout_bridge_armed = true;
					run_script(loadout_context, changer::loadout::script);
					g_loadout_bridge_armed = false;
				}
			}
		}

		// ── teardown por timeout / close( ) ──────────────────────────────────
		if ( !last_request_rep || now - from_rep( last_request_rep ) > k_request_timeout )
		{
			if ( g_build_active.exchange( false, std::memory_order_acq_rel ) )
			{
				logging::console::print( xs( "[preview] candidato abandonado (sem request ha 5 s) rev={} matched={} age_ms={}\n" ),
					g_build_revision.load( std::memory_order_acquire ), g_rt_matched.load( std::memory_order_relaxed ),
					std::chrono::duration_cast< std::chrono::milliseconds >( now - g_build_started ).count( ) );

				if ( context_alive( g_build_context ) )
				{
					delete_panel( g_build_context, g_build_panel_id );
				}
			}

			if ( g_panel_active.exchange( false, std::memory_order_acq_rel ) && context_alive( g_current_context ) )
			{
				delete_panel( g_current_context, g_current_panel_id );
			}

			disarm_root_probes( );

			reset_panel_state( );
			clear_staged_frame( );

			g_reset_frame_requested.store( true, std::memory_order_release );
			item::release_for_next_request( );
			g_status.store( preview::status::waiting_for_request, std::memory_order_release );
			g_weapon_preview_entity.store( 0, std::memory_order_release );
			for ( auto& entity : g_weapon_compare_entities ) entity.store( 0, std::memory_order_release );
			return;
		}

		ensure_root_probes( now );

        {
            // Painel de arma em construcao ou ja ativo: o probe 'amphs_weapon:'
            // do JS guarda o CUI_Item3dPanel em g_custom_panel; a entidade sai
            // do handle direto dele (+0x8F8), validada pela classe exata.
            std::uintptr_t weapon{};
            auto* const panel = g_custom_panel.load(std::memory_order_acquire);
            const bool weapon_panel = g_build_active.load(std::memory_order_acquire)
                ? g_build_mode == preview::presentation::weapon
                : (g_panel_active.load(std::memory_order_acquire) && g_applied_mode == preview::presentation::weapon);
            if (panel && weapon_panel)
                weapon = custom_panel_entity(panel, preview::presentation::weapon);
            g_weapon_preview_entity.store(weapon, std::memory_order_release);

            for (int side = 0; side < 2; ++side) {
                std::uintptr_t entity{};
                auto* const pair_panel = g_weapon_compare_panels[side].load(std::memory_order_acquire);
                // A entidade do MapItemPreviewPanel tem a classe REAL da arma
                // (C_DEagle, C_AK47...), nao C_CSGO_PreviewModel. O handle vem do
                // nosso painel e custom_panel_entity ja confere a identidade.
                if (pair_panel && weapon_panel && g_requested_comparison.load(std::memory_order_acquire))
                    entity = custom_panel_entity(pair_panel, preview::presentation::weapon);
                g_weapon_compare_entities[side].store(entity, std::memory_order_release);
            }
        }

        tick_custom_model(g_build_context == get_active_context());
        const auto failed_revision = g_custom_failure_revision.load(std::memory_order_acquire);
        if (failed_revision != 0 && failed_revision == item::latest_revision()) {
            if (g_build_active.exchange(false, std::memory_order_acq_rel)) {
                if (context_alive(g_build_context)) delete_panel(g_build_context, g_build_panel_id);
                clear_staged_frame();
                g_custom_panel.store(nullptr, std::memory_order_release);
                g_retire_release_at = now + k_complex_retire_grace;
            }
            return;
        }

		// Segura o yaw do agente TODO tick, nao so quando o mouse move: a animacao
		// do preview reescreve o yaw local entre updates.
		const auto player_preview_active =
			( g_panel_active.load( std::memory_order_acquire ) && g_applied_mode == preview::presentation::player )
			|| ( g_build_active.load( std::memory_order_acquire ) && g_build_mode == preview::presentation::player );

		if ( player_preview_active )
		{
			if (!g_requested_comparison.load(std::memory_order_acquire))
				apply_player_scene_node_rotation( g_rotation_x.load( std::memory_order_acquire ) );
			refresh_bone_snapshot( );
		}

		// ── arma viva atualizando: congela e espera ──────────────────────────
		if ( changer::is_update_pending( ) )
		{
			const auto latest_revision = item::latest_revision( );
			const auto has_pending_change = latest_revision != 0 && latest_revision != g_applied_revision;

			if ( has_pending_change
				&& g_current_texture.load( std::memory_order_acquire )
				&& g_panel_active.load( std::memory_order_acquire )
				&& !g_current_panel_parked.load( std::memory_order_acquire ) )
			{
				if ( !g_freeze_complete.load( std::memory_order_acquire ) )
				{
					g_freeze_requested.store( true, std::memory_order_release );
				}
				else if ( auto* active_context = get_active_context( );
					g_current_context && active_context && g_current_context == active_context && g_current_panel_id[ 0 ] != '\0' )
				{
					park_panel( g_current_context, g_current_panel_id );
					g_current_panel_parked.store( true, std::memory_order_release );
					g_freeze_complete.store( false, std::memory_order_release );
				}
			}

			g_status.store(
				g_current_texture.load( std::memory_order_acquire ) ? preview::status::ready : preview::status::waiting_for_item,
				std::memory_order_release );

			return;
		}

		auto* context = get_active_context( );

		if ( !context )
		{
			g_status.store( preview::status::waiting_for_panel, std::memory_order_release );
			return;
		}

		// ── candidato ficou obsoleto no meio da construcao ───────────────────
		if ( g_build_active.load( std::memory_order_acquire ) )
		{
			const auto build_revision = g_build_revision.load( std::memory_order_acquire );
			const auto latest_revision = item::latest_revision( );

			// Raiz trocou (ESC/loadout abriu ou fechou): o candidato na raiz antiga
			// nunca vai compor — refaz ja na certa em vez de esperar o recuo de 3-8 s.
			const auto root_changed = g_build_context != context;

			if ( root_changed
				|| (build_revision != 0 && latest_revision != 0 && build_revision != latest_revision)
				|| g_build_comparison.load(std::memory_order_acquire) != g_requested_comparison.load(std::memory_order_acquire)
				|| g_build_placement.load( std::memory_order_acquire ) != g_requested_placement.load( std::memory_order_acquire ) )
			{
				const auto stale_was_complex = g_build_complex_value;

				if ( root_changed )
				{
					logging::console::print( xs( "[preview] raiz mudou durante a construcao; refazendo revision={}\n" ), build_revision );
				}

				if ( context_alive( g_build_context ) && g_build_panel_id[ 0 ] != '\0' )
				{
					delete_panel( g_build_context, g_build_panel_id );
				}

				g_build_promoted.store( false, std::memory_order_release );
				g_build_active.store( false, std::memory_order_release );
				g_build_complex.store( false, std::memory_order_release );
				g_build_complex_value = false;
				g_build_mode = preview::presentation::weapon;
				g_build_context = nullptr;
				g_build_panel_id[ 0 ] = '\0';
				g_build_texture_name[ 0 ] = '\0';
				g_build_def = 0;
				g_build_item_id = 0;
				g_build_revision.store( 0, std::memory_order_release );
				g_preview_binding.store( nullptr, std::memory_order_release );
				clear_staged_frame( );

				const auto release_at = now + ( stale_was_complex ? k_complex_retire_grace : k_simple_retire_grace );
				if ( g_retire_release_at.time_since_epoch( ).count( ) == 0 || release_at > g_retire_release_at )
				{
					g_retire_release_at = release_at;
				}

				g_status.store(
					g_current_texture.load( std::memory_order_acquire ) ? preview::status::ready : preview::status::waiting_for_item,
					std::memory_order_release );

				return;
			}
		}

		// ── candidato que nao compoe: troca a raiz do Panorama ───────────────
		// Recover both missing RTs (3 s) and matched RTs that never publish (8 s).
		// An older displayed frame must not disable recovery of its replacement.
		if ( (!g_build_custom_model || g_custom_model_ready.load(std::memory_order_acquire))
            && progress::candidate_expired( g_build_active.load( std::memory_order_acquire ),
			g_build_promoted.load( std::memory_order_acquire ), g_build_started, now,
			g_rt_matched.load( std::memory_order_relaxed ) ) )
		{
			if ( context_alive( g_build_context ) && g_build_panel_id[ 0 ] != '\0' )
			{
				delete_panel( g_build_context, g_build_panel_id );
			}

			const auto release_at = now + (g_build_complex_value ? k_complex_retire_grace : k_simple_retire_grace);
			if (g_retire_release_at.time_since_epoch().count() == 0 || release_at > g_retire_release_at)
				g_retire_release_at = release_at;

			if (g_rt_matched.load(std::memory_order_relaxed) != 0) {
				logging::console::print(xs("[preview] candidate stalled after RT match; rebuilding revision={}\n"),
					g_build_revision.load(std::memory_order_acquire));
			} else {
				// ── ordem de recuo ───────────────────────────────────────────────
				// RAIZ PRIMEIRO, tamanho depois. O motivo mais comum de parar de compor
				// e o usuario entrar/sair de partida, que muda qual raiz do Panorama
				// aceita o painel — e isso nao tem nada a ver com resolucao. Antes a
				// escada de supersample era derrubada inteira antes de sequer tentar a
				// outra raiz e, como ela so descia, a qualidade ficava travada em 1x pro
				// resto da sessao (visto no log de 2026-09-08 22:02).
				const auto step = g_supersample_step.load( std::memory_order_acquire );
				const auto last_step = static_cast< int >( std::size( k_supersample_ladder ) ) - 1;
				const auto roots_tried = g_roots_tried.load( std::memory_order_acquire );

				if ( roots_tried >= 2 && step < last_step )
				{
					// As duas raizes ja falharam com este tamanho: agora sim o suspeito
					// e a resolucao.
					g_supersample_step.store( step + 1, std::memory_order_release );
					g_roots_tried.store( 0, std::memory_order_release );

					logging::console::print(
						xs( "[preview] supersample {:.2f}x nao compos; caindo pra {:.2f}x\n" ),
						k_supersample_ladder[ step ], k_supersample_ladder[ step + 1 ] );
				}
				else
				{
					g_roots_tried.store( roots_tried + 1, std::memory_order_release );

					const auto previous = g_root_preference.load( std::memory_order_acquire );
					const auto next = ( previous == 1 ) ? 2 : 1;
					g_root_preference.store( next, std::memory_order_release );

					logging::console::print(
						xs( "[preview] raiz {} nao compos; tentando {}\n" ),
						previous == 1 ? "hud" : ( previous == 2 ? "menu" : "auto" ),
						next == 1 ? "hud" : "menu" );
				}

			}
			g_build_promoted.store( false, std::memory_order_release );
			g_build_active.store( false, std::memory_order_release );
			g_build_complex.store( false, std::memory_order_release );
			g_build_context = nullptr;
			g_build_panel_id[ 0 ] = '\0';
			g_build_texture_name[ 0 ] = '\0';
			g_build_revision.store( 0, std::memory_order_release );
			g_build_started = {};
			g_preview_binding.store( nullptr, std::memory_order_release );
			clear_staged_frame( );

			// forca um candidato novo no proximo tick
			g_applied_def = 0;
			g_applied_item_id = 0;
			g_applied_revision = 0;
			g_edit_in_flight.store(false, std::memory_order_release);
			return;
		}

		// ── candidato pronto: vira o painel atual ────────────────────────────
		if ( g_build_promoted.exchange( false, std::memory_order_acq_rel ) )
		{
			const auto old_was_complex = g_applied_complex;
			const auto had_old_panel = g_panel_active.load( std::memory_order_acquire );

			if ( had_old_panel && context_alive( g_current_context ) && g_current_panel_id[ 0 ] != '\0' )
			{
				delete_panel( g_current_context, g_current_panel_id );
			}

			g_current_context = g_build_context;
			g_applied_def = g_build_def;
			g_applied_item_id = g_build_item_id;
			g_applied_revision = g_build_revision.load( std::memory_order_acquire );
            g_applied_model_path = g_build_model_path;
            g_applied_custom_model = g_build_custom_model;
			static unsigned logged_presented{};
			if (logged_presented++<128) logging::console::print(xs("[preview] presented rev={} def={} item={:#x} requested={}x{} captured={}x{} ss={:.2f}"),
				g_applied_revision,g_applied_def,g_applied_item_id,g_build_vp_w,g_build_vp_h,
				g_current_width.load(),g_current_height.load(),current_supersample());
			g_edit_in_flight.store(false, std::memory_order_release);
			g_applied_complex = g_build_complex_value;
			g_applied_mode = g_build_mode;
			g_applied_comparison = g_build_comparison.load(std::memory_order_acquire);
			g_applied_placement = g_build_placement.load( std::memory_order_acquire );
			g_applied_vp_w = g_build_vp_w;
			g_applied_vp_h = g_build_vp_h;

			// Compos: zera o contador de raizes tentadas.
			g_roots_tried.store( 0, std::memory_order_release );

			// Registra o melhor degrau que ja funcionou e, se estamos abaixo dele,
			// volta a tentar — a queda pode ter sido por causa da raiz, nao do
			// tamanho. Se realmente nao couber, a escada desce de novo e para ai.
			{
				const auto current_step = g_supersample_step.load( std::memory_order_acquire );
				auto best = g_supersample_best.load( std::memory_order_acquire );

				if ( best < 0 || current_step < best )
				{
					g_supersample_best.store( current_step, std::memory_order_release );
					best = current_step;
				}
				else if ( current_step > best )
				{
					g_supersample_step.store( best, std::memory_order_release );
					g_supersample_locked.store( false, std::memory_order_release );

					logging::console::print(
						xs( "[preview] recuperando supersample pra {:.2f}x\n" ),
						k_supersample_ladder[ best ] );
				}
			}

			// Compos: trava o degrau de supersample que funcionou.
			if ( !g_supersample_locked.exchange( true, std::memory_order_acq_rel ) )
			{
				logging::console::print(
					xs( "[preview] supersample estavel: {:.2f}x ({}x{})\n" ),
					current_supersample( ), g_applied_vp_w, g_applied_vp_h );
			}

			// Compos: guarda a raiz pra nao pagar a rotacao de novo nesta sessao.
			if ( const auto used = g_root_preference.load( std::memory_order_acquire ); used != 0 )
			{
				if ( g_root_known_good.exchange( used, std::memory_order_acq_rel ) != used )
				{
					logging::console::print(
						xs( "[preview] raiz boa: {}\n" ), used == 1 ? "hud" : "menu" );
				}
			}

			strncpy_s( g_current_panel_id, sizeof( g_current_panel_id ), g_build_panel_id, _TRUNCATE );

			g_panel_active.store( true, std::memory_order_release );
			g_current_panel_parked.store( false, std::memory_order_release );
			g_build_active.store( false, std::memory_order_release );
			g_build_complex.store( false, std::memory_order_release );
			g_preview_binding.store( nullptr, std::memory_order_release );

			g_build_context = nullptr;
			g_build_panel_id[ 0 ] = '\0';
			g_build_texture_name[ 0 ] = '\0';
			g_build_def = 0;
			g_build_item_id = 0;
			g_build_revision.store( 0, std::memory_order_release );
			g_build_complex_value = false;
			g_build_mode = preview::presentation::weapon;

			const auto complex_retirement = had_old_panel && ( old_was_complex || g_applied_complex );
			g_retire_release_at = now + ( complex_retirement ? k_complex_retire_grace : k_simple_retire_grace );

			g_status.store( preview::status::ready, std::memory_order_release );
			return;
		}

		// ── candidato ainda construindo ──────────────────────────────────────
		if ( g_build_active.load( std::memory_order_acquire ) )
		{
			if ( g_rotation_dirty.exchange( false, std::memory_order_acq_rel ) )
			{
				const auto rotation_x = g_rotation_x.load( std::memory_order_acquire );
				const auto rotation_y = g_rotation_y.load( std::memory_order_acquire );

				if ( g_panel_active.load( std::memory_order_acquire ) )
				{
					apply_rotation( g_current_context, g_current_panel_id, g_applied_mode, rotation_x, rotation_y );
				}

				apply_rotation( g_build_context, g_build_panel_id, g_build_mode, rotation_x, rotation_y );
			}

			g_status.store(
				g_current_texture.load( std::memory_order_acquire ) ? preview::status::ready : preview::status::waiting_for_texture,
				std::memory_order_release );

			return;
		}

		if ( g_requested_def.load( std::memory_order_acquire ) == 0 )
		{
			g_status.store( preview::status::waiting_for_request, std::memory_order_release );
			return;
		}

		const auto native_item = item::get_result( );

        if (native_item.current && native_item.custom_model && native_item.model_status != preview::status::ready) {
            g_custom_failure.store(native_item.model_status, std::memory_order_release);
            g_custom_failure_revision.store(native_item.revision, std::memory_order_release);
            return;
        }
		if ( !native_item.valid || native_item.item_id == 0 )
		{
			if ( !g_panel_active.load( std::memory_order_acquire ) )
			{
				g_status.store( preview::status::waiting_for_item, std::memory_order_release );
			}

			return;
		}

		if ( !native_item.current )
		{
			// Um candidato velho pode estar dentro da aposentadoria do DeleteAsync.
			// Segura o resultado nativo travado ate a carencia passar, senao a
			// proxima criacao reusa um dos dois slots temporarios que a cena antiga
			// ainda referencia.
			if ( g_retire_release_at.time_since_epoch( ).count( ) != 0 )
			{
				g_status.store(
					g_current_texture.load( std::memory_order_acquire ) ? preview::status::ready : preview::status::waiting_for_item,
					std::memory_order_release );

				return;
			}

			const auto has_frame = g_current_texture.load( std::memory_order_acquire ) != nullptr;

			if ( has_frame
				&& g_panel_active.load( std::memory_order_acquire )
				&& !g_current_panel_parked.load( std::memory_order_acquire ) )
			{
				if ( !g_freeze_complete.load( std::memory_order_acquire ) )
				{
					g_freeze_requested.store( true, std::memory_order_release );
					return;
				}

				if ( g_freeze_complete.exchange( false, std::memory_order_acq_rel ) && g_current_context == context )
				{
					park_panel( g_current_context, g_current_panel_id );
					g_current_panel_parked.store( true, std::memory_order_release );
				}
			}

			if ( item::is_result_locked( ) )
			{
				item::release_for_next_request( );
			}

			g_status.store( has_frame ? preview::status::ready : preview::status::waiting_for_item, std::memory_order_release );
			return;
		}

		// Standalone agent inspection is keyed by model. The inventory player
		// also depends on its loadout revision (held weapon/gloves may change).
		const auto revision_matters = native_item.mode != preview::presentation::player || native_item.loadout_player || native_item.custom_model;

		const auto needs_candidate =
			!g_panel_active.load( std::memory_order_acquire )
			|| context != g_current_context
			|| native_item.item_id != g_applied_item_id
			|| ( revision_matters && native_item.revision != g_applied_revision )
			|| native_item.def_index != g_applied_def
            || native_item.model_path != g_applied_model_path
            || native_item.custom_model != g_applied_custom_model
			|| native_item.mode != g_applied_mode
			|| g_requested_comparison.load(std::memory_order_acquire) != g_applied_comparison
			|| g_requested_placement.load( std::memory_order_acquire ) != g_applied_placement
			|| g_requested_vp_w.load( std::memory_order_acquire ) != g_applied_vp_w
			|| g_requested_vp_h.load( std::memory_order_acquire ) != g_applied_vp_h;

		if ( needs_candidate && root_probe_settling( now ) )
		{
			return;
		}

		if ( needs_candidate )
		{
			const auto has_frame = g_current_texture.load( std::memory_order_acquire ) != nullptr;

			if ( has_frame
				&& g_panel_active.load( std::memory_order_acquire )
				&& !g_current_panel_parked.load( std::memory_order_acquire )
				&& !g_freeze_complete.load( std::memory_order_acquire ) )
			{
				g_freeze_requested.store( true, std::memory_order_release );
				return;
			}

			if ( g_freeze_complete.exchange( false, std::memory_order_acq_rel )
				&& g_panel_active.load( std::memory_order_acquire )
				&& g_current_context == context )
			{
				park_panel( g_current_context, g_current_panel_id );
				g_current_panel_parked.store( true, std::memory_order_release );
			}

            if (native_item.custom_model) {
                const auto init = PATTERN(patterns::init_particle_path_buffer);
                const auto precache = PATTERN(patterns::resource_system_precache);
                if (!init || !precache || !addresses::globals::resource_system || !g_loadout_bridge_available
                    || !preview::custom_model::safe_path(native_item.model_path)) {
                    g_custom_failure.store(preview::status::custom_model_unavailable, std::memory_order_release);
                    g_custom_failure_revision.store(native_item.revision, std::memory_order_release);
                    return;
                }
                // Existing player_models/weapon_models resource precache recipe.
                struct buffer_string {
                    std::uint32_t unknown1{}, unknown2{0xc00000c8};
                    union { std::uintptr_t ptr; std::uint8_t data[0xc8]; };
                    std::uintptr_t unknown3{}, unknown4{};
                } buffer{};
                memory::call<void>(init, &buffer, native_item.model_path.c_str());
                buffer.unknown4 = 'ldmv';
                memory::call<void>(precache, addresses::globals::resource_system, &buffer, "");
            }
            g_build_model_path = native_item.model_path;
            g_build_custom_model = native_item.custom_model;
            g_custom_panel.store(nullptr, std::memory_order_release);
            g_custom_applied_entity = 0;
            g_custom_weapon_log_stage = 0;
            g_custom_confirmed_at = {};
            if (native_item.custom_model && native_item.mode == preview::presentation::weapon)
                logging::console::print(xs("[preview custom weapon] build rev={} def={} item={:#x} model={}"),
                    native_item.revision, native_item.def_index, native_item.item_id, native_item.model_path);
            g_custom_model_ready.store(!native_item.custom_model, std::memory_order_release);
			g_build_context = context;
			g_build_def = native_item.def_index;
			g_build_item_id = native_item.item_id;
			g_build_revision.store( native_item.revision, std::memory_order_release );
			g_build_complex_value = native_item.complex_cosmetics;
			g_build_mode = native_item.mode;
			g_build_comparison.store(g_requested_comparison.load(std::memory_order_acquire), std::memory_order_release);
			g_build_placement.store( g_requested_placement.load( std::memory_order_acquire ), std::memory_order_release );
			g_comparison_model.clear();
			for (auto& handle : g_comparison_handles) handle.store(0xFFFFFFFFu, std::memory_order_release);
			for (auto& entity : g_comparison_entities) entity.store(0, std::memory_order_release);
			for (auto& panel : g_weapon_compare_panels) panel.store(nullptr, std::memory_order_release);
			for (auto& entity : g_weapon_compare_entities) entity.store(0, std::memory_order_release);
			g_comparison_captured_at.store(0, std::memory_order_release);
			g_build_complex.store( g_build_complex_value, std::memory_order_release );
			g_build_vp_w = g_requested_vp_w.load( std::memory_order_acquire );
			g_build_vp_h = g_requested_vp_h.load( std::memory_order_acquire );

			const auto generation = g_active_generation.fetch_add( 1, std::memory_order_acq_rel ) + 1;

			std::snprintf( g_build_panel_id, sizeof( g_build_panel_id ), "%s_%llX_%u",
				k_panel_id_prefix, static_cast< unsigned long long >( g_panel_session_id ), generation );

			std::snprintf( g_build_texture_name, sizeof( g_build_texture_name ), "%s_%llX_%u",
				k_texture_name_prefix, static_cast< unsigned long long >( g_panel_session_id ), generation );

			g_preview_binding.store( nullptr, std::memory_order_release );
			clear_staged_frame( );
			g_build_promoted.store( false, std::memory_order_release );
			g_build_active.store( true, std::memory_order_release );
			g_build_started = now;

			// Diagnostico por GERACAO: sem zerar aqui, a lista de nomes congelava
			// nos 12 primeiros da sessao e o relatorio nao dizia mais nada sobre a
			// geracao que esta realmente falhando.
			g_rt_calls.store( 0, std::memory_order_relaxed );
			g_rt_named.store( 0, std::memory_order_relaxed );
			g_rt_matched.store( 0, std::memory_order_relaxed );
			{
				std::lock_guard lock{ g_rt_names_mutex };
				g_rt_names.clear( );
			}

			const auto capture_slot = g_capture_sticker_slot.load( std::memory_order_acquire );
			g_capture_armed.store( capture_slot >= 0, std::memory_order_release );

			const auto created = create_panel(
				context,
				g_build_panel_id,
				g_build_texture_name,
				native_item.item_id,
				native_item.mode,
				native_item.model_path,
				native_item.custom_model,
				native_item.counter_terrorist,
				native_item.loadout_player,
				capture_slot,
				g_build_vp_w,
				g_build_vp_h,
				g_build_comparison.load(std::memory_order_acquire),
				g_build_placement.load( std::memory_order_acquire ) & 0xff );

			if ( !created )
			{
				g_capture_armed.store( false, std::memory_order_release );
				g_build_active.store( false, std::memory_order_release );
				g_build_complex.store( false, std::memory_order_release );
				g_build_panel_id[ 0 ] = '\0';
				g_build_texture_name[ 0 ] = '\0';
				g_build_context = nullptr;
				g_build_revision.store( 0, std::memory_order_release );
				g_build_complex_value = false;
				g_build_mode = preview::presentation::weapon;

				g_status.store(
					g_current_texture.load( std::memory_order_acquire ) ? preview::status::ready : preview::status::waiting_for_panel,
					std::memory_order_release );

				return;
			}

			g_status.store(
				g_current_texture.load( std::memory_order_acquire ) ? preview::status::ready : preview::status::waiting_for_texture,
				std::memory_order_release );

			return;
		}

		if ( g_rotation_dirty.exchange( false, std::memory_order_acq_rel ) )
		{
			apply_rotation(
				g_current_context,
				g_current_panel_id,
				g_applied_mode,
				g_rotation_x.load( std::memory_order_acquire ),
				g_rotation_y.load( std::memory_order_acquire ) );
		}

		g_status.store(
			g_current_texture.load( std::memory_order_acquire ) ? preview::status::ready : preview::status::waiting_for_texture,
			std::memory_order_release );
	}

	void tick_render_thread( )
	{
		using namespace detail;

		if ( !g_initialized.load( std::memory_order_acquire ) )
		{
			return;
		}

		if ( g_reset_frame_requested.exchange( false, std::memory_order_acq_rel ) )
		{
			reset_active_frame( );
		}

		if ( g_freeze_requested.load( std::memory_order_acquire ) )
		{
			freeze_current_frame( );
			g_freeze_requested.store( false, std::memory_order_release );
		}

		// Os hooks normalmente ja fazem o staging. Este fallback cobre o caso de
		// cache hit em que o ResourceBinding existe mas nao houve callback novo
		// neste intervalo de Present.
		stage_srv_from_binding( );
		promote_staged_srv_if_ready( );

		// Relatorio 1x/2s enquanto um candidato constroi e nada foi promovido. E
		// o que diz se o hook roda, se le nome de RT, e quais nomes o Panorama
		// esta realmente criando — sem isso so da pra chutar. Com frame antigo na
		// tela tambem, depois de 2 s: candidato travado atras de um frame velho
		// nao aparecia em log nenhum.
		if ( g_build_active.load( std::memory_order_acquire )
			&& ( g_current_texture.load( std::memory_order_acquire ) == nullptr
				|| ( g_build_started.time_since_epoch( ).count( ) != 0
					&& std::chrono::steady_clock::now( ) - g_build_started > std::chrono::seconds{ 2 } ) ) )
		{
			const auto last = g_rt_last_report.load( std::memory_order_acquire );

			if ( !last || std::chrono::steady_clock::now( ) - from_rep( last ) > std::chrono::seconds{ 2 } )
			{
				g_rt_last_report.store( now_rep( ), std::memory_order_release );

				std::string names{};
				{
					std::lock_guard lock{ g_rt_names_mutex };
					for ( const auto& entry : g_rt_names )
					{
						if ( !names.empty( ) )
						{
							names += ", ";
						}

						names += entry;
					}
				}

				const auto marks = changer::take_update_marks( );

				logging::console::print(
					xs( "[preview] rt: calls={} named={} matched={} querendo='{}' vistos=[{}] gate={} age_ms={} pending_marks guns={} knives={} gloves={} streak_ms={}" ),
					g_rt_calls.load( std::memory_order_relaxed ),
					g_rt_named.load( std::memory_order_relaxed ),
					g_rt_matched.load( std::memory_order_relaxed ),
					g_build_texture_name,
					names,
					promote_block_reason( ),
					g_build_started.time_since_epoch( ).count( ) != 0
						? std::chrono::duration_cast< std::chrono::milliseconds >( std::chrono::steady_clock::now( ) - g_build_started ).count( )
						: -1,
					marks[ static_cast< std::size_t >( changer::update_source::guns ) ],
					marks[ static_cast< std::size_t >( changer::update_source::knives ) ],
					marks[ static_cast< std::size_t >( changer::update_source::gloves ) ],
					changer::update_streak_ms( ) );
			}
		}
	}

	void request( const preview::request& req )
	{
		using namespace detail;

		const auto previous_mode = g_requested_mode.exchange( req.mode, std::memory_order_acq_rel );
		const auto previous_def = g_requested_def.exchange( req.def_index, std::memory_order_acq_rel );

		const bool comparison = req.compare_chams
			&& ( req.mode == preview::presentation::player || req.placement_mode == preview::placement::none );
		const bool comparison_changed = g_requested_comparison.exchange(comparison, std::memory_order_acq_rel) != comparison;
		const auto mode_changed = previous_mode != req.mode || comparison_changed;

		g_last_request.store( now_rep( ), std::memory_order_release );

		// Finish a sampled edit before accepting the newest value from the UI.
		// Continuous color/slider motion must not cancel every candidate before display.
		if (!comparison_changed && previous_mode == req.mode && previous_def == req.def_index &&
			progress::coalesce_edit( g_edit_in_flight.load(std::memory_order_acquire),
				from_rep(g_edit_started.load(std::memory_order_acquire)), std::chrono::steady_clock::now() )) return;

		// ── tamanho do painel ────────────────────────────────────────────────
		const auto viewport = preview::render_viewport(req.viewport_w, req.viewport_h, current_supersample());
		g_requested_vp_w.store(viewport.width, std::memory_order_release);
		g_requested_vp_h.store(viewport.height, std::memory_order_release);

		auto capture_slot{ -1 };
		auto effective_sticker_count{ 0 };

		if ( req.mode == preview::presentation::weapon )
		{
			for ( std::size_t slot{}; slot < req.stickers.size( ); ++slot )
			{
				if ( !req.stickers[ slot ].enabled || req.stickers[ slot ].kit <= 0 )
				{
					continue;
				}

				++effective_sticker_count;

				if ( capture_slot < 0 )
				{
					capture_slot = static_cast< int >( slot );
				}
			}
		}

		const auto previous_count = g_last_effective_sticker_count.exchange( effective_sticker_count, std::memory_order_acq_rel );
		const auto previous_sticker_def = g_last_sticker_def.exchange( req.def_index, std::memory_order_acq_rel );

		// Ver release_preview_composite_for_zero_sticker: N -> 0 na MESMA arma
		// precisa de um release nativo, senao o material com sticker fica.
		const auto final_sticker_removed =
			req.mode == preview::presentation::weapon
			&& previous_mode == preview::presentation::weapon
			&& previous_def == req.def_index
			&& previous_sticker_def == req.def_index
			&& previous_count > 0
			&& effective_sticker_count == 0;

		if ( final_sticker_removed )
		{
			g_zero_sticker_release_pending.store( true, std::memory_order_release );
		}

		// modo nativo: o PreviewStickerInModelPanel (que tambem nos entrega o
		// ponteiro do painel) tem que apontar pro slot que vai ser posicionado
		const auto placement_code = req.mode == preview::presentation::weapon
			? encode_placement( req.placement_mode, req.placement_slot, req.placement_mode == preview::placement::sticker ? req.placement_schema : -1 ) : 0;
		g_requested_placement.store( placement_code, std::memory_order_release );
		if ( req.placement_mode == preview::placement::sticker && req.placement_slot >= 0 && placement_code != 0 )
		{
			capture_slot = req.placement_slot;
		}
		else if ( req.placement_mode == preview::placement::keychain && placement_code != 0 && capture_slot < 0 )
		{
			// chaveiro tambem precisa do ponteiro do painel (vem pela captura)
			capture_slot = 0;
		}

		g_capture_sticker_slot.store( capture_slot, std::memory_order_release );

		// Textura de um modo nunca serve de placeholder pro outro: trocar do editor
		// de arma pro de agente mostrava a arma velha por um ou dois frames.
		// Requests do mesmo modo mantem o frame completo anterior enquanto o
		// substituto constroi.
		if ( mode_changed )
		{
			g_freeze_requested.store( false, std::memory_order_release );
			g_freeze_complete.store( false, std::memory_order_release );
			reset_active_frame( );
			g_status.store( preview::status::waiting_for_item, std::memory_order_release );
		}

		const auto previous_revision = item::latest_revision( );
		item::request( req );
		const auto latest_revision = item::latest_revision( );
        if (latest_revision != previous_revision && (req.custom_model || g_last_request_custom || g_hidden_revision.load(std::memory_order_acquire) != 0))
            g_hidden_revision.store(latest_revision, std::memory_order_release);
        g_last_request_custom = req.custom_model;
		if (latest_revision != previous_revision) {
			g_edit_started.store(now_rep(), std::memory_order_release);
			g_edit_in_flight.store(true, std::memory_order_release);
		}

		// request( ) roda no Present, entao da pra snapshotar o RT exibido antes de
		// o proximo frame do cliente comecar a remontar estado compartilhado.
		if ( !mode_changed
			&& latest_revision != 0
			&& latest_revision != previous_revision
			&& g_current_texture.load( std::memory_order_acquire )
			&& g_panel_active.load( std::memory_order_acquire )
			&& !g_current_panel_parked.load( std::memory_order_acquire ) )
		{
			g_freeze_requested.store( false, std::memory_order_release );
			g_freeze_complete.store( false, std::memory_order_release );
			freeze_current_frame( );
		}
	}

	void set_placement_seed( float offset_x, float offset_y, float rotation, bool apply_now )
	{
		using namespace detail;
		std::lock_guard lock{ g_placement_mutex };
		g_placement_seed[ 0 ] = offset_x;
		g_placement_seed[ 1 ] = offset_y;
		g_placement_seed[ 2 ] = rotation;
		if ( apply_now ) g_placement_seed_pending = true;
	}

	void placement_input( preview::pointer_event event, float local_x, float local_y, int wheel )
	{
		using namespace detail;
		std::lock_guard lock{ g_placement_mutex };
		// o jogo drena 1x por frame; teto so contra fila presa (menu sem jogo)
		if ( g_placement_events.size( ) < 256 )
			g_placement_events.push_back( { event, local_x, local_y, wheel } );
	}

	preview::placement_result get_placement( )
	{
		using namespace detail;
		std::lock_guard lock{ g_placement_mutex };
		return g_placement_out;
	}

	void set_placement_pick( float pixel_x, float pixel_y, bool valid )
	{
		using namespace detail;
		g_pick_px.store( pixel_x, std::memory_order_release );
		g_pick_py.store( pixel_y, std::memory_order_release );
		g_pick_valid.store( valid && std::isfinite( pixel_x ) && std::isfinite( pixel_y ), std::memory_order_release );
	}

	void set_rotation( float rotation_x, float rotation_y )
	{
		using namespace detail;

		rotation_x = std::fmod( rotation_x, 360.0f );

		if ( rotation_x < -180.0f )
		{
			rotation_x += 360.0f;
		}
		else if ( rotation_x > 180.0f )
		{
			rotation_x -= 360.0f;
		}

		rotation_y = std::clamp( rotation_y, -80.0f, 80.0f );

		g_rotation_x.store( rotation_x, std::memory_order_release );
		g_rotation_y.store( rotation_y, std::memory_order_release );
		g_rotation_dirty.store( true, std::memory_order_release );
	}

	void keep_alive( )
	{
		using namespace detail;

		if ( !g_initialized.load( std::memory_order_acquire ) )
		{
			return;
		}

		g_last_request.store( now_rep( ), std::memory_order_release );
	}

	void close( )
	{
		using namespace detail;

		if ( !g_initialized.load( std::memory_order_acquire ) )
		{
			return;
		}

		// Pede o teardown no proximo tick da thread do jogo, reusando o caminho de
		// timeout — nada de tocar no Panorama a partir da UI.
		g_last_request.store( 0, std::memory_order_release );
	}

	std::uintptr_t preview_player_entity( )
	{
		if (detail::g_requested_comparison.load(std::memory_order_acquire))
			return detail::g_comparison_entities[1].load(std::memory_order_acquire);
		return reinterpret_cast< std::uintptr_t >( detail::g_preview_player.load( std::memory_order_acquire ) );
	}

	std::uintptr_t preview_weapon_entity( )
	{
		return detail::g_weapon_preview_entity.load( std::memory_order_acquire );
	}

	int weapon_comparison_side( std::uintptr_t entity )
	{
		if ( !entity || !detail::g_requested_comparison.load( std::memory_order_acquire ) ) return -1;
		for ( int side = 0; side < 2; ++side )
			if ( entity == detail::g_weapon_compare_entities[ side ].load( std::memory_order_acquire ) ) return side;
		return -1;
	}

	int comparison_side( std::uintptr_t entity )
	{
		if (!entity || !detail::g_requested_comparison.load(std::memory_order_acquire)) return -1;
		for (int side = 0; side < 2; ++side)
			if (entity == detail::g_comparison_entities[side].load(std::memory_order_acquire)) return side;
		return -1;
	}

	std::uintptr_t comparison_scene_object( std::uintptr_t entity, std::uintptr_t scene_object )
	{
		using namespace detail;
		const int side = comparison_side(entity);
		if (side < 0) return 0;
		const auto primary = comparison_primary_owner();
		const auto validate = [](std::uintptr_t scene, const preview::comparison_model::owner& owner) {
			if (!scene || !owner.entity || owner.handle == 0xFFFFFFFFu || owner.handle == 0xFFFFFFFEu) return false;
			const auto identity = memory::safe_read<std::uintptr_t>(owner.entity + 0x10).value_or(0);
			if (!identity || memory::safe_read<std::uintptr_t>(identity).value_or(0) != owner.entity
				|| memory::safe_read<std::uint32_t>(identity + 0x10).value_or(0xFFFFFFFFu) != owner.handle) return false;
			const auto handle = memory::safe_read<std::uint32_t>(scene + 0xC0);
			const auto flags = memory::safe_read<std::uint64_t>(scene + 0x80);
			return handle && *handle == owner.handle && flags && !(*flags & 0x4000000000000000ull);
		};
		// Validate the requesting panel too. The second panel's entity is a
		// render-target trigger, but cannot nominate another entity's geometry.
		const preview::comparison_model::owner requester{primary.generation, entity,
			g_comparison_handles[side].load(std::memory_order_acquire)};
		if (!validate(scene_object, requester)) return 0;
		const auto requester_ok = validate(scene_object, requester);
		const auto model = g_comparison_model.select(primary, side, scene_object, validate);

		// Diag throttled (400 ms): por que o par nunca fecha (gate=pair_model).
		// Mostra lado, validate do requester, modelo retornado e o estado cru do par.
		{
			static std::atomic<std::chrono::steady_clock::rep> last_pair_log{};
			const auto now_pair = std::chrono::steady_clock::now( );
			const auto prev = last_pair_log.load( std::memory_order_relaxed );
			if ( prev == 0 || now_pair - std::chrono::steady_clock::time_point{ std::chrono::steady_clock::duration{ prev } } > std::chrono::milliseconds{ 400 } )
			{
				last_pair_log.store( now_pair.time_since_epoch( ).count( ), std::memory_order_relaxed );
				preview::comparison_model::owner dbg_owner{};
				std::uintptr_t dbg_scene{};
				unsigned dbg_sides{};
				g_comparison_model.debug( dbg_owner, dbg_scene, dbg_sides );
				logging::console::print( xs( "[preview] pair diag gen={} side={} entity={:#x} handle={:#x} scene={:#x} req_ok={} model={:#x} sides={:#x} owner_e={:#x} owner_h={:#x} ent0={:#x} ent1={:#x} h0={:#x} h1={:#x}" ),
					primary.generation, side, entity, g_comparison_handles[ side ].load( std::memory_order_acquire ),
					scene_object, requester_ok, model, dbg_sides, dbg_owner.entity, dbg_owner.handle,
					g_comparison_entities[ 0 ].load( std::memory_order_acquire ), g_comparison_entities[ 1 ].load( std::memory_order_acquire ),
					g_comparison_handles[ 0 ].load( std::memory_order_acquire ), g_comparison_handles[ 1 ].load( std::memory_order_acquire ) );
			}
		}

		if (!(primary == comparison_primary_owner()) || !g_requested_comparison.load(std::memory_order_acquire)) return 0;
		if (model && g_comparison_model.ready(primary)
			&& g_comparison_model_logged.exchange(primary.generation, std::memory_order_acq_rel) != primary.generation)
			logging::console::print(xs("[preview] comparison shared model generation={} entity={:#x} scene={:#x}"),
				primary.generation, primary.entity, model);
		return model;
	}

	preview::frame get_occluded_frame( )
	{
		using namespace detail;
		if (!g_published_valid.load(std::memory_order_acquire)
			|| !g_published_comparison.load(std::memory_order_acquire)
			|| !g_requested_comparison.load(std::memory_order_acquire)) return {};
		std::lock_guard lock{g_comparison_mutex};
		auto frame = g_occluded_current;
		if (frame.valid) frame.texture = mipmapped_view(frame.texture, g_occluded_mip_copy);
		return frame;
	}

	bool has_bone_projection( )
	{
		return detail::g_player_panel.load( std::memory_order_acquire ) != nullptr;
	}

	// Le so o snapshot publicado pela main thread. Chamavel de qualquer thread e
	// sem tocar no ponteiro do painel — que e recriado varias vezes por segundo e
	// tem endereco reciclado.
	bool bone_uv( const char* bone, float& u, float& v )
	{
		using namespace detail;

		u = 0.0f;
		v = 0.0f;

		if ( !bone )
		{
			return false;
		}

		for ( std::size_t i = 0; i < k_esp_bone_count; ++i )
		{
			if ( std::strcmp( bone, k_esp_bones[ i ] ) != 0 )
			{
				continue;
			}

			const auto packed = g_bone_snapshot[ i ].load( std::memory_order_acquire );
			if ( packed == k_bone_invalid )
			{
				return false;
			}

			const auto bits_u = static_cast< std::uint32_t >( packed >> 32 );
			const auto bits_v = static_cast< std::uint32_t >( packed & 0xFFFFFFFFull );

			std::memcpy( &u, &bits_u, sizeof( u ) );
			std::memcpy( &v, &bits_v, sizeof( v ) );
			return true;
		}

		return false;
	}

	preview::frame get_frame( )
	{
		using namespace detail;

		preview::frame frame{};
        const auto failed = g_custom_failure_revision.load(std::memory_order_acquire);
        if (failed && failed == item::latest_revision()) return frame;
        const auto hidden = g_hidden_revision.load(std::memory_order_acquire);
        if (hidden && hidden != g_presented_revision.load(std::memory_order_acquire)) return frame;

		if ( !g_published_valid.load( std::memory_order_acquire ) )
		{
			return frame;
		}

		if ( g_published_mode.load( std::memory_order_acquire ) != g_requested_mode.load( std::memory_order_acquire ) )
		{
			return frame;
		}

		frame.texture = g_current_texture.load( std::memory_order_acquire );
		frame.width = g_current_width.load( std::memory_order_acquire );
		frame.height = g_current_height.load( std::memory_order_acquire );

		// Reconfere a validade DEPOIS de ler SRV/dimensoes: promocao e reset
		// invalidam explicitamente antes de mexer nesses campos.
		frame.valid = g_published_valid.load( std::memory_order_acquire )
			&& frame.texture != nullptr
			&& frame.width != 0
			&& frame.height != 0;

		if ( frame.valid )
		{
			frame.texture = mipmapped_view( frame.texture );
		}

		return frame;
	}

	bool read_frame_pixels( std::vector<std::uint8_t>& rgba, std::uint32_t& width, std::uint32_t& height )
	{
		using namespace detail;

		// get_frame( ) atualiza a copia com mips: o mip 0 dela e o RT deste instante
		const auto frame = get_frame( );
		if ( !frame.valid || !frame.texture || !g_device || !g_context )
		{
			return false;
		}

		ID3D11Resource* resource{};
		frame.texture->GetResource( &resource );
		if ( !resource )
		{
			return false;
		}

		ID3D11Texture2D* source{};
		const auto query = resource->QueryInterface( __uuidof( ID3D11Texture2D ), reinterpret_cast< void** >( &source ) );
		resource->Release( );
		if ( FAILED( query ) || !source )
		{
			return false;
		}

		D3D11_TEXTURE2D_DESC desc{};
		source->GetDesc( &desc );
		D3D11_SHADER_RESOURCE_VIEW_DESC view_desc{};
		frame.texture->GetDesc( &view_desc );

		if ( desc.SampleDesc.Count != 1 || desc.ArraySize != 1 || view_desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D
			|| !desc.Width || !desc.Height || desc.Width > 8192 || desc.Height > 8192 )
		{
			source->Release( );
			return false;
		}

		if ( !g_readback.staging || g_readback.width != desc.Width || g_readback.height != desc.Height || g_readback.format != desc.Format )
		{
			if ( g_readback.staging ) g_readback.staging->Release( );
			g_readback = {};

			D3D11_TEXTURE2D_DESC td{};
			td.Width = desc.Width;
			td.Height = desc.Height;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = desc.Format;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_STAGING;
			td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			if ( FAILED( g_device->CreateTexture2D( &td, nullptr, &g_readback.staging ) ) || !g_readback.staging )
			{
				g_readback = {};
				source->Release( );
				return false;
			}

			g_readback.width = desc.Width;
			g_readback.height = desc.Height;
			g_readback.format = desc.Format;
		}

		g_context->CopySubresourceRegion( g_readback.staging, 0, 0, 0, 0, source, view_desc.Texture2D.MostDetailedMip, nullptr );
		source->Release( );

		D3D11_MAPPED_SUBRESOURCE mapped{};
		if ( FAILED( g_context->Map( g_readback.staging, 0, D3D11_MAP_READ, 0, &mapped ) ) || !mapped.pData )
		{
			return false;
		}

		const auto format = view_desc.Format != DXGI_FORMAT_UNKNOWN ? view_desc.Format : desc.Format;
		width = desc.Width;
		height = desc.Height;
		rgba.resize( static_cast< std::size_t >( width ) * height * 4 );

		auto supported = true;
		for ( std::uint32_t y = 0; y < height && supported; ++y )
		{
			const auto* row = static_cast< const std::uint8_t* >( mapped.pData ) + static_cast< std::size_t >( y ) * mapped.RowPitch;
			auto* out = rgba.data( ) + static_cast< std::size_t >( y ) * width * 4;

			switch ( format )
			{
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
			case DXGI_FORMAT_R8G8B8A8_TYPELESS:
				std::memcpy( out, row, static_cast< std::size_t >( width ) * 4 );
				break;
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
			case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			case DXGI_FORMAT_B8G8R8X8_UNORM:
			case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
				for ( std::uint32_t x = 0; x < width; ++x )
				{
					out[ x * 4 ] = row[ x * 4 + 2 ];
					out[ x * 4 + 1 ] = row[ x * 4 + 1 ];
					out[ x * 4 + 2 ] = row[ x * 4 ];
					out[ x * 4 + 3 ] = row[ x * 4 + 3 ];
				}
				break;
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
				for ( std::uint32_t x = 0; x < width; ++x )
				{
					std::uint16_t texel[ 4 ]{};
					std::memcpy( texel, row + static_cast< std::size_t >( x ) * 8, 8 );
					for ( auto c = 0; c < 4; ++c ) out[ x * 4 + c ] = unit_to_byte( half_to_float( texel[ c ] ) );
				}
				break;
			case DXGI_FORMAT_R10G10B10A2_UNORM:
				for ( std::uint32_t x = 0; x < width; ++x )
				{
					std::uint32_t texel{};
					std::memcpy( &texel, row + static_cast< std::size_t >( x ) * 4, 4 );
					out[ x * 4 ] = static_cast< std::uint8_t >( ( texel & 0x3FF ) >> 2 );
					out[ x * 4 + 1 ] = static_cast< std::uint8_t >( ( ( texel >> 10 ) & 0x3FF ) >> 2 );
					out[ x * 4 + 2 ] = static_cast< std::uint8_t >( ( ( texel >> 20 ) & 0x3FF ) >> 2 );
					out[ x * 4 + 3 ] = 255;
				}
				break;
			default:
				supported = false;
				break;
			}
		}

		g_context->Unmap( g_readback.staging, 0 );

		if ( !supported )
		{
			static std::atomic_int logged{ 0 };
			if ( logged.exchange( static_cast< int >( format ), std::memory_order_acq_rel ) != static_cast< int >( format ) )
				logging::console::print( xs( "[preview] read_frame_pixels: formato sem suporte (tex={} view={})\n" ),
					static_cast< int >( desc.Format ), static_cast< int >( view_desc.Format ) );
			rgba.clear( );
			return false;
		}

		return true;
	}

	ID3D11ShaderResourceView* snapshot_frame( )
	{
		using namespace detail;
		const auto frame = get_frame( );
		return frame.valid ? create_snapshot_srv( frame.texture ) : nullptr;
	}

	preview::status get_status( )
	{
		using namespace detail;

        const auto revision = item::latest_revision();
        const auto hidden = g_hidden_revision.load(std::memory_order_acquire);
        auto status = g_status.load(std::memory_order_acquire);
        if (revision && g_custom_failure_revision.load(std::memory_order_acquire) == revision)
            status = g_custom_failure.load(std::memory_order_acquire);
        else if (hidden && hidden != g_presented_revision.load(std::memory_order_acquire))
            status = preview::status::waiting_for_model;

		// Trace de uma linha por MUDANCA de estagio. E o que responde "por que o
		// preview nao aparece no lobby?" sem precisar de debugger: o log mostra
		// exatamente onde a maquina de estado parou.
		static auto last_logged{ preview::status::uninitialized };
		if ( status != last_logged )
		{
			last_logged = status;
			logging::console::print( xs( "[preview] status -> {}\n" ), detail::status_name( status ) );
		}

		if ( status == preview::status::ready )
		{
			if ( !g_published_valid.load( std::memory_order_acquire )
				|| g_published_mode.load( std::memory_order_acquire ) != g_requested_mode.load( std::memory_order_acquire ) )
			{
				return preview::status::waiting_for_texture;
			}
		}

		return status;
	}

	const char* status_text( )
	{
		static char buffer[ 96 ]{};
		std::snprintf( buffer, sizeof( buffer ), "preview 3d: %s", detail::status_name( get_status( ) ) );
		return buffer;
	}

} // namespace features::preview::panorama
