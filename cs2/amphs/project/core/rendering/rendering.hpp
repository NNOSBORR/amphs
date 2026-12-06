#pragma once

#include <string>
#include <vector>

namespace rendering {

	// Humanizer (menu.humanizer.cpp): janela modal de calibracao (24 flicks) aberta
	// pelo popup do card AIMBOT. Ativa = o menu por baixo nao recebe mouse e o
	// HUD trata a tela inteira como menu. draw_popup e declarado no
	// menu.legitbot.cpp (usa o weapon_group do settings.hpp).
	namespace humanizer_ui {
		[[nodiscard]] bool calibration_active( );
		void open_calibration( int group_idx );
		// coordenadas logicas do menu (mouse ja dividido pela escala)
		void draw_calibration( bool menu_open, float reveal, float ui_scale );
	} // namespace humanizer_ui

	class context
	{
	public:
		bool initialize( IDXGISwapChain* swap_chain );
		void shutdown( );
		void on_present( IDXGISwapChain* swap_chain );
		void on_resize_buffers( );
		void on_resize_buffers_post( IDXGISwapChain* swap_chain );

		[[nodiscard]] HWND get_window( ) const { return this->m_window; }
		[[nodiscard]] ID3D11Device* get_device( ) const { return this->m_device; }
		[[nodiscard]] ID3D11DeviceContext* get_context( ) const { return this->m_context; }
		[[nodiscard]] bool is_initialized( ) const { return this->m_initialized; }
		[[nodiscard]] bool ui_assets_ready( ) const { return this->m_ui_assets_ready; }
        ID3D11RenderTargetView* get_rtv( ) const { return this->m_rtv; }

	private:
		void create_rtv( IDXGISwapChain* swap_chain );
		void setup_zdraw( HWND window );
		bool try_bind_ui_assets( );

		ID3D11Device* m_device{ nullptr };
		ID3D11DeviceContext* m_context{ nullptr };
		ID3D11RenderTargetView* m_rtv{ nullptr };
		HWND m_window{ nullptr };
		bool m_initialized{ false };
		bool m_ui_assets_ready{ false };
	};

    class menu
    {
    public:
        // Anel de pontinhos girando, centrado na area. Usado enquanto o preview
        // 3d nao tem textura â€” no lugar da arte 2d e do texto de status.
        // Publico: o painel do inventario desenha ele de uma funcao livre em
        // namespace detail, que nao e membro da classe.
        static void draw_loading_spinner( const xui::rect& area, float alpha_scale );

        void initialize_graphics( );

        void draw( );
        void shutdown( ) const;
        // avatar da conta (login do injetor) pro HUD; nullptr enquanto nao baixou
        [[nodiscard]] ID3D11ShaderResourceView* user_avatar( ) { this->try_load_user_avatar( ); return this->m_textures.user.resource.Get( ); }

        void toggle( ) { this->m_open = !this->m_open; }
		[[nodiscard]] bool is_open( ) const { return this->m_open; }
		[[nodiscard]] bool is_search_open( ) const { return this->m_search_open; }
		// O HUD roda antes do menu e testa o clique sozinho: sem isto, clicar no
		// menu por cima de um widget arrastava o widget escondido (guias do snap).
		[[nodiscard]] bool covers( float px, float py ) const
		{
			// px/py em pixels de tela; o menu vive em coordenadas logicas (tela / escala).
			// Island: nao ha janela, mas o retangulo de layout inteiro continua
			// contando (margem de 6px pro pegador do canto; +14 a direita, onde
			// mora a scrollbar da coluna direita).
			px /= this->m_ui_scale;
			py /= this->m_ui_scale;
			const auto m = 6.0f / this->m_ui_scale;
			if ( this->m_open && humanizer_ui::calibration_active( ) )
				return true;
			if ( this->m_open && this->m_lua_editor_visible && this->m_lua_editor_rect.contains( px, py ) )
				return true;
			return this->m_open && this->m_x >= 0.0f && this->m_w > 0.0f && this->m_h > 0.0f
				&& px >= this->m_x - m && px < this->m_x + this->m_w + 14.0f + m && py >= this->m_y - m && py < this->m_y + this->m_h + m;
		}
		void apply_saved_cursor( );
        void sync_mouse_capture();
        static void cancel_mouse_interaction();
        bool open_profile_overlay(const char* url);

		// 0..4 = sidebar swatch presets, 5 = light (user popup "Light Theme")
		void apply_theme_preset( int preset );
		[[nodiscard]] int theme_preset( ) const { return this->m_theme_preset; }

        enum class tab : int
        {
            // player+world viraram uma aba so ("visuals"): subabas 0..2 = player,
            // 3..5 = world (dispatch escolhe draw_player/draw_world pela subaba)
            legitbot, visuals, skins, misc, config, list, movement, lua, grenades, count
        };

    private:
		bool draw_intro( );
        // ilha de navegacao + sub-barra (Island); devolve a altura do cabecalho
        float draw_top_bar( float w );
        void handle_resize( float reveal );
        void draw_resize_hint( ) const;
        void try_load_user_avatar( );
        void sync_theme_style( ) const;
        // busca (menu.search.cpp)
        struct search_entry;
        // right_edge/top: canto da lupa; min_left: onde acabam as abas (aberto, o
        // campo passa por cima delas com fundo opaco); hard_left: limite duro
        void draw_search_bar( float right_edge, float min_left, float top, float hard_left );
        // topo direito: salvar + seletor de config (menu.config.cpp); devolve o x esquerdo
        float draw_config_switcher( float right_edge, float top );
        void crawl_search_index( );
        void update_search_results( );
        void navigate_search_result( std::size_t index, bool commit );
        void open_search( );
        void close_search( bool keep_focus );
        [[nodiscard]] bool search_swallows_mouse( ) const;
        [[nodiscard]] static int score_entry( const search_entry& e, std::string_view tok );
        static void search_probe( const xui::search::probe_item& item );

        void draw_legitbot( float group_w ) const;
        void draw_player( float group_w ) const;

        // Preview de ESP ao lado da janela (aba Visuals). Desenhado FORA do
        // begin_window pra nao ser recortado por ela.
        // preview 3d + ESP arrastavel DENTRO da pagina Visuals > Players
        void draw_players_preview( const xui::rect& area ) const;
        void submit_esp_preview( ) const;
        void draw_world( float group_w ) const;
        void draw_item_preview( int item_group ) const;
        void submit_item_preview( ) const;
        // visuals > materials: presets locais de material de chams (menu.materials.cpp)
        void draw_materials( float group_w ) const;
        // painel de preview do editor (modelo real com o preset selecionado)
        void submit_material_preview( ) const;
        void draw_material_preview( float reveal ) const;
        void draw_skins( float group_w ) const;

        // Trava do mouse do preview 3d. Precisa rodar ANTES do xui::begin_window:
        // o begin_window reivindica o arraste da janela em qualquer clique dentro
        // dela, e girar o modelo arrastava o menu junto. Ver menu.skins.cpp.
        static void arm_skin_preview_capture( bool menu_open );
        void draw_misc( float group_w ) const;
        void draw_movement( float group_w );
        void draw_movement_record( float group_w );
        void draw_config( float group_w );
        void draw_list( float group_w );
        // aba Grenades (abaixo de List): grenade helper, auto throw, gravacao e
        // biblioteca local/publica (menu.misc.cpp)
        void draw_grenades( float group_w ) const;
        void draw_config_public( );

        // aba Lua (menu.lua.cpp): lista local, scripts publicos, console e o
        // editor flutuante (desenhado fora do begin_window, por cima do menu)
        void draw_lua( float group_w );
        void draw_lua_scripts( );
        void draw_lua_public( );
        void draw_lua_console( );
        void draw_lua_editor( float reveal );
        [[nodiscard]] bool lua_editor_hit( float x, float y ) const
        {
            return this->m_lua_editor_visible && this->m_lua_editor_rect.contains( x, y );
        }
        // janela do editor em coordenadas logicas (a mesma escala do menu)
        xui::rect m_lua_editor_rect{};
        bool m_lua_editor_visible{};

        bool m_open{ true };
        bool m_config_modal_open{};
        bool m_config_cloud_refresh_pending{};
        bool m_config_advanced_open{};
        bool m_last_open{ true };
        float m_open_anim{ 1.0f };
        std::uint8_t m_saved_relative_mouse{};
        bool m_mouse_captured{};
		bool m_has_saved_cursor{};
		int m_saved_cursor_x{};
		int m_saved_cursor_y{};

        // escala do menu inteiro (settings::g_misc.menu_scale), ajustada
        // arrastando borda/canto como janela do Windows (menu::handle_resize)
        static constexpr float k_ui_scale_min{ 0.6f };
        static constexpr float k_ui_scale_max{ 2.0f };
        float m_ui_scale{ 1.0f };
        int m_resize_edges{};        // bits: 1 esq, 2 dir, 4 cima, 8 baixo
        int m_resize_hover{};
        float m_resize_anim{};
        float m_resize_mx{}, m_resize_my{};
        float m_resize_rx{}, m_resize_ry{}, m_resize_rw{}, m_resize_rh{};
        float m_x{ -1.0f };
        float m_y{ -1.0f };
        float m_w{ 620.0f };
        float m_h{ 560.0f };
        float m_body_x{};
        float m_body_y{};
        float m_body_w{};
        float m_body_h{};

        int m_tab{};
        // mutavel: o seletor Enemies/Teammates/Local mora dentro de draw_player (const)
        mutable int m_subtab{};
        // aba Aim settings: 0 = aim, 1 = trigger (switch no header). mutable
        // porque draw_legitbot (const) troca a vista ao navegar pela busca
        mutable int m_legit_view{};
        float m_legit_view_anim{ -1.0f };
        // troca de aba/sub-aba: o corpo entra subindo 10px
        float m_page_anim{ 1.0f };
        int m_page_last_tab{ -1 };
        int m_page_last_subtab{ -1 };

		float m_intro_elapsed{};
		float m_intro_assets_ready_at{ -1.0f };
		float m_intro_bar_phase{};
		bool m_intro_base_graphics_ready{};
		bool m_intro_finished{};
		bool m_search_open{};
		bool m_search_crawled{};
		int m_search_crawl_page{};
		std::chrono::steady_clock::time_point m_search_crawl_at{};
		bool m_search_dirty{};
		bool m_search_mouse_blocked{};
		float m_search_anim{};
		float m_search_caret_timer{};
		float m_search_backspace_timer{};
		int m_search_selected{ -1 };
		int m_search_hovered{ -1 };
		xui::rect m_search_pill{};
		xui::rect m_search_dropdown{};
		std::string m_search_last_query{};
		std::unordered_set<std::uintptr_t> m_search_keys{};
		// aba/subaba sendo desenhada agora; -1 = fora do corpo (a sonda ignora)
		static inline int s_probe_tab{ -1 };
		static inline int s_probe_subtab{};
		// secao interna de uma pagina (ex.: combo "Configure" do World ESP) que
		// esta sendo desenhada; -1 = pagina sem secoes. s_nav_section e o pedido
		// da busca pra pagina trocar de secao ao navegar ate um resultado.
		static inline int s_probe_section{ -1 };
		static inline const char* s_probe_section_name{};
		static inline int s_nav_section{ -1 };
		int m_theme_preset{};
		float m_user_avatar_retry_delay{};
		std::string m_search_query{};
		std::vector<std::size_t> m_search_visible_indices{};

		struct search_entry
		{
			std::string label{};
			std::string card{};
			std::string owner{};
			std::string path{};
			std::string label_lower{};
			std::string owner_lower{};
			std::string path_lower{};
			std::string initials{};
			int tab{};
			int subtab{};
			int section{ -1 };
			int kind{};
		};
		std::vector<search_entry> m_search_entries{};

        struct textures
        {
            struct entry
            {
                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resource{};
                int width{};
                int height{};
            };

            entry logo{};
            entry user{};
            entry tabs[ static_cast< int >( tab::count ) ]{};
            entry search{};
            entry settings{};
            entry cfg_folder_on{};
            entry cfg_folder_off{};
            entry cfg_cloud_on{};
            entry cfg_cloud_off{};
            entry cfg_plus{};
			entry icon_palette{};
			entry icon_moon{};
			entry icon_gear{};
			entry intro_splash{};
			// Weapon category icons (All is text; rest are SVGs from amphs)
			entry weapon_icons[ 6 ]{}; // pistol,smg,rifle,shotgun,sniper,lmg
        } m_textures{};

        static constexpr auto k_max_subtabs{ 7 };

        struct subtab_info
        {
            const char* names[ k_max_subtabs ]{};
            int count{};
			bool weapon_icons{}; // legit: All + weapon icons
        };

        static constexpr subtab_info k_subtab_defs[ static_cast< int >( tab::count ) ]
        {
            { { "all", "pistol", "smg", "rifle", "shotgun", "sniper", "lmg" }, 7, true },
            { { "enemies", "teammates", "local", "world esp", "world visuals", "materials", nullptr }, 6, false },
            // Inventory nao tem mais sub-aba: a escolha de agente virou uma tela
            // dentro da propria pagina (clicar no personagem ou no tile de agente),
            // e os alvos custom de inimigo/aliado ja vivem em Visuals > players.
            { { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr }, 0, false },
            { { "other", "fov changer", "hud", "pets", "exploit", nullptr, nullptr }, 5, false },
            { { "my configs", "public configs", nullptr, nullptr, nullptr, nullptr, nullptr }, 2, false },
            { {}, 0, false },
            // "Recorder" e nao "Movement Record": o nome inteiro nao cabe na sidebar
            // (o card da pagina continua "Movement Record")
            { { "movement", "Recorder", nullptr, nullptr, nullptr, nullptr, nullptr }, 2, false },
            { { "my scripts", "public scripts", "console", nullptr, nullptr, nullptr, nullptr }, 3, false },
            { {}, 0, false }
        };
    };

	// Torna um elemento de HUD arrastavel enquanto o menu esta aberto. nx/ny sao
	// a posicao normalizada gravada na config; enquanto forem negativos o elemento
	// fica em fallback_x/y (o canto que ele sempre teve). Devolve true quando esta
	// sob o mouse ou sendo arrastado, para o chamador destacar a borda.
	bool hud_drag( std::uintptr_t id, float w, float h, float fallback_x, float fallback_y, float& nx, float& ny, float& out_x, float& out_y );

	// Layout do HUD: cada widget registra sua area e colide com os outros (o de
	// menor prioridade e empurrado, sem sobrepor). hud_drag ja chama hud_resolve;
	// widgets com arrasto proprio (music) chamam direto. hud_occupy informa a area
	// REAL desenhada quando ela e maior que a alca de arrasto (listas que crescem).
	void hud_resolve( std::uintptr_t id, float w, float h, bool dragging, float& x, float& y );
	void hud_occupy( std::uintptr_t id, float x, float y, float w, float h );
	// Durante o arrasto: encaixa em bordas/centro da tela e dos outros widgets
	// (6px) e desenha as guias de posicao atravessando a tela.
	void hud_snap( std::uintptr_t id, float w, float h, float& x, float& y );

	// fundo "amphs": pÃ­lulas caindo clipadas dentro de uma caixinha (widgets de
	// HUD e popups do menu). Cada id guarda um campo prÃ³prio; alpha multiplica o
	// fade do dono da caixa.
	void amphs_box_bg( xdraw::draw_list& dl, std::uintptr_t id, float x, float y, float w, float h, float alpha );
	void draw_capsule_icon( xdraw::draw_list& dl, float x, float y, float w, float h, xdraw::color col, float thickness = 1.1f );

	// Island: vidro flutuante padrao do menu sem janela — sombra larga e macia
	// (opcional), cena desfocada, tinta escura (style.card_glass_bg) e filete
	// claro. E o mesmo vidro dos cards do xui; serve pra tudo que nao e card:
	// ilha, sub-barra, painel das telas sem card, preview 3D, barras de pilulas.
	void glass_panel( xdraw::draw_list& dl, const xui::rect& r, float rounding, bool shadow = true );

	// Linha de log "texto puro com sombra" (hit/miss log H4, 2026-10-23). Usada
	// pelo impacts::render_logs e pelo demo do preview, pra desenharem igual.
	enum class log_tone : std::uint8_t { tag_hit, tag_miss, main, dim, hit_value, miss_value };
	struct log_span { std::string_view text; log_tone tone; };
	float measure_log_line( const log_span* spans, std::size_t count );
	void draw_log_line( xdraw::draw_list& dl, float x, float y, float h, const log_span* spans, std::size_t count, float alpha );

	class widgets
	{
	public:
		void draw( );
        void music(xdraw::draw_list& draw_list);
        void shutdown_music();

		static inline std::string s_map_name{};
		// config carregada por ultimo â€” mostrada no watermark (feedback visivel de
		// qual config esta ativa, igual o amphs faz)
		static inline std::string s_config_name{};

	private:
		void watermark( xdraw::draw_list& draw_list );
		void keybinds( xdraw::draw_list& draw_list );
	};

	class fonts
	{
	public:
		enum class size : std::uint8_t
		{
			petite,
			normal,
			big,
			count
		};

		struct family_t
		{
			std::array<xdraw::font*, static_cast< std::size_t >( size::count )> sizes{ };

			xdraw::font* operator[]( size size ) const { return this->sizes[ static_cast< std::size_t >( size ) ]; }
			xdraw::font*& operator[]( size size ) { return this->sizes[ static_cast< std::size_t >( size ) ]; }
		};

		void initialize( );

		family_t inter_medium{};
        family_t velocity_counter{};
		family_t inter_bold{};
		family_t smallest_pixel7{};

		// Fonte dedicada pro hit marker Fortnite (grande, tem que ser visivel ingame
		// a distancia). Nao entra na family porque nao precisa dos slots petite/normal.
		xdraw::font* hit_number_fortnite{};
		xdraw::font* menu_heading{};
		// Island: rotulos da ilha de navegacao e da sub-barra (13px)
		xdraw::font* nav_bold{};
		xdraw::font* nav_regular{};

		// Sprites dos digitos Fortnite (0-9), design portado do PluginSense. Sao PNGs
		// brancos com outline embutido, desenhados via draw_list::image e tintados pela
		// cor do corpo/headshot. Carregados 1 vez em initialize( ).
		std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 10> fortnite_digits{};
		int fortnite_digit_w{};
		int fortnite_digit_h{};

		// Marca amphs "Hex a" (2026-10-13): brand_mark em cores fixas (bojo hexagonal
		// rosa->lilas, haste branca, pilula). Pilula do wordmark em 2 camadas —
		// pill_tint (tintada pelo accent) + pill_base (metade branca). Wordmark
		// "amphs club" no Unbounded 800/400.
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> brand_mark{};
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> brand_pill_tint{};
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> brand_pill_base{};
		xdraw::font* brand_bold{};
		xdraw::font* brand_regular{};
		xdraw::font* brand_wm_bold{};    // wordmark menor do watermark
		xdraw::font* brand_wm_regular{};

	private:
		void load_family( family_t& family, std::span<const std::byte> data, const std::array<float, static_cast< std::size_t >( size::count )>& sizes );
	};

	inline context g_context{};
	inline menu g_menu{};
	inline widgets g_widgets{};
	inline fonts g_fonts{};

} // namespace rendering
