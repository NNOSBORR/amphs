#pragma once

#include <array>
#include <cstdint>
#include <string>

#include <core/settings.hpp>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

// ─── preview 3d ──────────────────────────────────────────────────────────────
// Nao existe renderer proprio aqui. O preview e o PAINEL DO PROPRIO CS2:
//
//   1. monta um CEconItemPreviewDataBlock (protobuf) com defindex/paintkit/
//      wear/seed/stattrak/stickers/chaveiro;
//   2. chama o CreateTempPreviewItem do jogo, que devolve um item id valido —
//      o mesmo caminho do "inspect" da Steam;
//   3. cria via V8/Panorama um MapItemPreviewPanel (arma) ou MapPlayerPreviewPanel
//      (agente) escondido, pedindo composition layer com nome de textura nosso;
//   4. hooka a criacao do render target da layer, pega o ID3D11ShaderResourceView
//      e publica pro menu desenhar com dl.image_uv.
//
// Consequencia: o modelo, a luz, o material composto e o sticker sao os do jogo.
// Nao ha reimplementacao de shader — e por isso que sticker e chaveiro aparecem
// no preview exatamente como aparecem no inventario.
//
// ⚠️ Duas threads. process_main_thread( ) so pode rodar na thread do jogo
// (frame_stage_notify): cria item nativo e conversa com o V8. tick_render_thread( )
// so pode rodar no present: mexe em SRV/COM. Trocar as duas trava o cliente.
namespace features::preview {

	enum class presentation : std::uint8_t
	{
		weapon = 0,
		player
	};

	enum class status : std::uint8_t
	{
		uninitialized = 0,
		missing_patterns,
		waiting_for_request,
		waiting_for_item,
		waiting_for_panel,
		waiting_for_texture,
		ready,
		invalid_custom_model,
		custom_model_unavailable,
		waiting_for_model
	};

	struct sticker
	{
		bool enabled{};
		int kit{};
		float wear{};
		float scale{ 1.0f };
		float rotation{};
		float offset_x{};
		float offset_y{};
	};

	struct keychain
	{
		bool enabled{};
		int id{};
		int seed{};
		float offset_x{};
		float offset_y{};
		float offset_z{};
	};

	static constexpr std::size_t k_sticker_slots{ 5 };

	// Posicionamento NATIVO (modo "aplicar adesivo" do proprio CS2): o painel
	// nasce com sticker_application_mode, o mouse do nosso preview e repassado
	// pros handlers do CUI_Item3dPanel e o resultado sai das globais que o jogo
	// usa pra montar o CMsgApplySticker (mesma unidade dos atributos).
	enum class placement : std::uint8_t
	{
		none = 0,
		sticker,
		keychain
	};

	enum class pointer_event : std::uint8_t
	{
		move = 0,
		down,
		up,
		wheel
	};

	struct placement_result
	{
		bool active{};      // painel atual esta no modo nativo
		bool touched{};     // o usuario ja mexeu nesta sessao (valores validos)
		int slot{ -1 };
		float offset_x{};
		float offset_y{};
		float offset_z{};   // so chaveiro
		float rotation{};
		float scale{};
	};

	struct request
	{
		presentation mode{ presentation::weapon };
		std::uint16_t def_index{};
		std::string model_path{};        // Player model, or preview-only custom weapon model.
		bool custom_model{};
		bool counter_terrorist{};
		std::uint64_t inventory_item_id{}; // Existing equipped item; zero creates a temporary preview.
		bool custom_colors{};
		std::array<std::uint32_t, 8> colors{ 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF };
		bool loadout_player{};
		bool compare_chams{}; // Two native player views, clipped by the ESP preview divider.
		placement placement_mode{ placement::none };
		int placement_slot{ -1 };
		// Index do StickerMarkup a que o offset do slot se refere (-1 = o proprio
		// slot). Ver changer/sticker_markup.hpp.
		int placement_schema{ -1 };
		std::uint64_t loadout_revision{};

		int paint_kit{};
		int rarity{};
		int seed{};
		float wear{ 0.0001f };

		bool stattrak{};
		int stattrak_kills{};
		std::string custom_name{};

		std::array<sticker, k_sticker_slots> stickers{};
		preview::keychain keychain{};

		// Tamanho do slot onde o frame vai ser desenhado, ja quantizado. O painel
		// do Panorama e criado com ESSA proporcao: como o fov e pinado na
		// vertical, quem decide o enquadramento e a proporcao do painel. Com um
		// painel de proporcao diferente do slot, o recorte em UV corta o modelo —
		// era por isso que o agente aparecia so do peito pra cima e a faca saia
		// com a ponta cortada.
		std::uint32_t viewport_w{};
		std::uint32_t viewport_h{};

		bool operator==( const request& ) const = default;
	};

	struct frame
	{
		ID3D11ShaderResourceView* texture{};
		std::uint32_t width{};
		std::uint32_t height{};
		bool valid{};
	};

	bool initialize( ID3D11Device* device, ID3D11DeviceContext* context );
	void shutdown( );

	// thread do jogo
	void process_main_thread( );

	// Roda um JS avulso no contexto Panorama ativo (menu principal ou HUD).
	// SO NA THREAD DO JOGO (frame_stage_notify). Falso se o Panorama nao subiu.
	bool run_panorama_script( const char* script );
	// Roda no contexto da HUD in-game (nunca no main menu).
	bool run_hud_panorama_script( const char* script );
	// Igual ao run_panorama_script, mas com a ponte JS->C++ armada: o JS pode
	// mandar InventoryAPI.PreviewStickerInModelPanel('amphs_log:<msg>',-424242,p)
	// e a mensagem cai no amphs_init.log (repetidas consecutivas sao ignoradas).
	bool run_panorama_script_bridged( const char* script );

	// thread do present
	void tick_render_thread( );

	void submit( const request& req );

	// Renova o timeout sem reconstruir o painel — usar enquanto o usuario arrasta
	// um slider, pra nao remontar o item nativo a cada valor intermediario.
	void keep_alive( );

	// Pede o teardown do painel no proximo tick da thread do jogo.
	void close( );

	void set_rotation( float rotation_x, float rotation_y );

	// Ponto de partida do modo nativo (valores atuais do slot): aplicado no
	// painel assim que ele entra no modo, e de novo se o painel for remontado.
	// apply_now = false so atualiza o valor guardado (o que vale quando o painel
	// remonta no meio da sessao) sem reescrever o painel vivo.
	void set_placement_seed( float offset_x, float offset_y, float rotation, bool apply_now = true );
	// Thread do menu: enfileira; a thread do jogo entrega pro painel.
	void placement_input( pointer_event event, float local_x, float local_y, int wheel = 0 );
	[[nodiscard]] placement_result get_placement( );
	// Chaveiro: o jogo acha o ponto 3D da arma sob o cursor por picking na GPU,
	// com o cursor em PIXEL da imagem do painel. O nosso painel e escondido:
	// o menu informa o pixel (na textura do preview) onde o mouse esta.
	void set_placement_pick( float pixel_x, float pixel_y, bool valid );

	[[nodiscard]] frame get_frame( );
	[[nodiscard]] frame get_occluded_frame( );
	// Pixels do frame publicado AGORA (RGBA8, linha a linha de cima pra baixo). So a
	// thread de render; copia GPU -> CPU, custa alguns ms: usar em rajada curta
	// (leitura da superficie da arma no uv_scan, conta-gotas), nunca todo frame.
	[[nodiscard]] bool read_frame_pixels( std::vector<std::uint8_t>& rgba, std::uint32_t& width, std::uint32_t& height );
	// Copia do frame publicado numa textura propria (imagem congelada enquanto o
	// uv_scan troca o material da arma). Devolve com 1 ref pro chamador; nullptr = sem frame.
	[[nodiscard]] ID3D11ShaderResourceView* snapshot_frame( );
	// -1 = unrelated entity, 0 = invisible view, 1 = visible view.
	[[nodiscard]] int comparison_side( std::uintptr_t entity );
	// Both preview passes use the visible panel's animated render object.
	[[nodiscard]] std::uintptr_t comparison_scene_object( std::uintptr_t entity, std::uintptr_t scene_object );
	[[nodiscard]] status get_status( );
	[[nodiscard]] const char* status_text( );

	// ─── ossos do preview ────────────────────────────────────────────────────
	// Devolve a posicao do osso em UV do PAINEL (0..1), ja projetada pelo proprio
	// jogo. Serve pra desenhar ESP em cima do modelo no mesmo retangulo em que a
	// textura foi desenhada.
	//
	// false quando o painel ainda nao foi capturado ou o esqueleto nao existe —
	// nesse caso quem chama desenha o que puder sem osso.
	[[nodiscard]] bool bone_uv( const char* bone, float& u, float& v );

	// Entidade do C_CSGO_PreviewPlayer que NOS criamos, ou 0. Serve pro chams
	// saber que aquele scene object e o do nosso preview e nao o do personagem
	// que o proprio CS2 mostra no menu principal — pintar o do jogo seria visivel
	// e obviamente indesejado.
	[[nodiscard]] std::uintptr_t preview_player_entity( );

	// Entidade C_CSGO_PreviewModel do painel de arma atual, ou 0. O card de
	// preview do item ESP (visuals > world esp) pinta ela com o chams da classe.
	[[nodiscard]] std::uintptr_t preview_weapon_entity( );
	// Par invisivel|visivel do card PREVIEW: 0 = painel invisivel, 1 = visivel,
	// -1 = outra entidade.
	[[nodiscard]] int weapon_comparison_side( std::uintptr_t entity );

	// true quando ha painel de player capturado (ou seja, bone_uv pode funcionar).
	[[nodiscard]] bool has_bone_projection( );

	// ─── aquecimento ─────────────────────────────────────────────────────────
	// A cena do preview (mapa vanity + materiais) so existe depois que o jogo
	// carrega um mapa. Num CS2 recem-aberto, abrir a aba de skins no menu inicial
	// pegava tudo frio e o painel nunca compunha — so passava a funcionar depois
	// de entrar e sair de uma partida.
	//
	// warm_up( ) cria o painel escondido logo apos a injecao, ainda no menu, pra
	// a cena carregar em segundo plano. Roda na thread do JOGO, e se desliga
	// sozinho no primeiro request vindo da UI (o usuario mandou, ele manda).
	void warm_up( );

	// Helpers de construcao a partir do que o menu ja tem em maos.
	[[nodiscard]] request make_weapon_request( std::uint16_t def_index, const settings::changer::applied_skin& skin );
	[[nodiscard]] request make_agent_request( std::uint16_t def_index );

} // namespace features::preview
