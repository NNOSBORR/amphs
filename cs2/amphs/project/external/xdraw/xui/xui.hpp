#pragma once

#include "../xdraw.hpp"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace xui {

	inline constexpr std::uintptr_t null_id{ 0 };

	struct rect
	{
		float x{}, y{}, w{}, h{};

		inline constexpr bool rect::contains( float px, float py ) const noexcept
		{
			return px >= x && px <= x + w && py >= y && py <= y + h;
		} 
		
		[[nodiscard]] constexpr float right( ) const noexcept { return x + w; }
		[[nodiscard]] constexpr float bottom( ) const noexcept { return y + h; }
		[[nodiscard]] constexpr float center_x( ) const noexcept { return x + w * 0.5f; }
		[[nodiscard]] constexpr float center_y( ) const noexcept { return y + h * 0.5f; }
		[[nodiscard]] constexpr rect offset( float dx, float dy ) const noexcept;
		[[nodiscard]] constexpr rect expand( float amount ) const noexcept;
		[[nodiscard]] constexpr rect shrink( float amount ) const noexcept;
		[[nodiscard]] constexpr rect intersect( const rect& o ) const noexcept;
	};

	struct hsv
	{
		float h{}, s{}, v{}, a{ 1.0f };
	};

	inline constexpr std::uintptr_t fnv1a( const char* data, std::size_t len ) noexcept
	{
		auto h = std::uintptr_t{ 14695981039346656037ull };

		for ( std::size_t i = 0; i < len; ++i )
		{
			h ^= static_cast< std::uintptr_t >( static_cast< unsigned char >( data[ i ] ) );
			h *= 1099511628211ull;
		}

		return h;
	}


	inline constexpr std::uintptr_t fnv1a( std::string_view sv ) noexcept
	{
		return fnv1a( sv.data( ), sv.size( ) );
	}
	
	[[nodiscard]] std::pair<std::string_view, std::string_view> parse_label( std::string_view label ) noexcept;

	[[nodiscard]] xdraw::color lighten( xdraw::color c, float factor ) noexcept;
	[[nodiscard]] xdraw::color darken( xdraw::color c, float factor ) noexcept;
	[[nodiscard]] xdraw::color alpha_mod( xdraw::color c, float a ) noexcept;
	[[nodiscard]] xdraw::color lerp( xdraw::color a, xdraw::color b, float t ) noexcept;

	[[nodiscard]] hsv rgb_to_hsv( xdraw::color c ) noexcept;
	[[nodiscard]] xdraw::color hsv_to_rgb( const hsv& c ) noexcept;
	[[nodiscard]] xdraw::color hsv_to_rgb( float h, float s, float v, float a = 1.0f ) noexcept;
	[[nodiscard]] std::string color_to_hex( xdraw::color c, bool include_alpha = true ) noexcept;
	[[nodiscard]] std::optional<xdraw::color> hex_to_color( std::string_view hex ) noexcept;

	namespace ease {

		[[nodiscard]] float linear( float t ) noexcept;
		[[nodiscard]] float in_quad( float t ) noexcept;
		[[nodiscard]] float out_quad( float t ) noexcept;
		[[nodiscard]] float in_out_quad( float t ) noexcept;
		[[nodiscard]] float in_cubic( float t ) noexcept;
		[[nodiscard]] float out_cubic( float t ) noexcept;
		[[nodiscard]] float in_out_cubic( float t ) noexcept;
		[[nodiscard]] float smoothstep( float t ) noexcept;

	} // namespace ease

	struct input_state
	{
		float mouse_x{};
		float mouse_y{};
		float prev_mouse_x{};
		float prev_mouse_y{};

		bool mouse_down{};
		bool mouse_clicked{};
		bool mouse_released{};
		bool mouse_double_clicked{};

		bool rmb_down{};
		bool rmb_clicked{};
		bool rmb_released{};

		float scroll_delta{};

		std::array<wchar_t, 32> char_queue{};
		std::size_t char_count{};

		std::array<int, 32> key_press_queue{};
		std::size_t key_press_count{};

		std::array<int, 32> key_release_queue{};
		std::size_t key_release_count{};

		std::unordered_map<int, bool> keys{};

		[[nodiscard]] std::span<const wchar_t> chars( ) const noexcept;
		[[nodiscard]] std::span<const int> key_presses( ) const noexcept;
		[[nodiscard]] std::span<const int> key_releases( ) const noexcept;

		[[nodiscard]] bool key_down( int vk ) const noexcept;
		[[nodiscard]] bool shift_held( ) const noexcept;
		[[nodiscard]] bool ctrl_held( ) const noexcept;

		[[nodiscard]] float mouse_delta_x( ) const noexcept { return this->mouse_x - this->prev_mouse_x; }
		[[nodiscard]] float mouse_delta_y( ) const noexcept { return this->mouse_y - this->prev_mouse_y; }
		[[nodiscard]] bool in_rect( const rect& r ) const noexcept { return r.contains( this->mouse_x, this->mouse_y ); }

		void push_char( wchar_t c );
		void push_key_press( int vk );
		void push_key_release( int vk );
		void clear_frame( );
	};

	bool feed_wndproc( input_state& s, UINT msg, WPARAM wp, LPARAM lp );

	struct style
	{
		float rounding{ 12.0f };
		float checkbox_rounding{ 4.0f };
		float slider_rounding{ 0.1f };
		float button_rounding{ 8.0f };
		float keybind_rounding{ 4.0f };
		float combo_rounding{ 4.0f };
		float popup_rounding{ 8.0f };
		float combo_popup_rounding{ 4.0f };
		float picker_popup_rounding{ 8.0f };
		float color_swatch_rounding{ 4.0f };
		float text_input_rounding{ 6.0f };

		float window_pad_x{ 10.0f };
		float window_pad_y{ 10.0f };
		float item_spacing_x{ 8.0f };
		float item_spacing_y{ 8.0f };
		float frame_pad_x{ 8.0f };
		float frame_pad_y{ 4.0f };
		float border_thickness{ 0.0f };

		float checkbox_size{ 16.0f };
		float slider_h{ 7.0f };
		float keybind_w{ 80.0f };
		float keybind_h{ 22.0f };
		float combo_h{ 20.0f };
		float combo_item_h{ 22.0f };
		float swatch_w{ 26.0f };
		float swatch_h{ 16.0f };
		float text_input_h{ 24.0f };

		// Island etapa 2 (2026-11-10): medidas e tintas dos controles novos. Moram
		// em campos proprios porque o apply do menu regrava switch_w / swatch_w /
		// combo_h / slider_h com as medidas do visual antigo.
		float row_h{ 28.0f };        // passo da linha de toggle/chip (item + espacamento)
		float toggle_w{ 36.0f };
		float toggle_h{ 20.0f };
		float bar_h{ 24.0f };        // slider-barra nas paginas
		float bar_h_popup{ 22.0f };  // slider-barra dentro de popup
		float bar_rounding{ 8.0f };
		float seg_h{ 26.0f };        // segmented que substitui o combo de ate 3 opcoes
		float chip_h{ 22.0f };       // dropdown em chip (cabe no passo row_h)
		float chip_rounding{ 8.0f };
		float row_swatch{ 18.0f };   // quadrado de cor da linha
		xdraw::color bar_bg{ 255, 255, 255, 20 };        // branco 8%
		xdraw::color bar_locked{ 233, 120, 140, 56 };    // trecho travado pelo safe mode
		xdraw::color seg_active{ 255, 255, 255, 46 };    // branco 18%
		xdraw::color chip_bg{ 255, 255, 255, 26 };       // branco 10%
		xdraw::color badge_bg{ 255, 255, 255, 31 };      // branco 12%
		xdraw::color toggle_off{ 255, 255, 255, 36 };    // branco 14%
		xdraw::color toggle_knob_off{ 201, 201, 212, 255 }; // bolinha desligada (#C9C9D4); branca no tema claro
		xdraw::color row_separator{ 255, 255, 255, 20 }; // filete entre linhas vizinhas
		xdraw::color label_dim{ 185, 185, 198, 255 };    // #B9B9C6
		// peso forte (rotulo dentro da barra, segmento ativo); nulo = fonte padrao
		xdraw::font* strong_font{};

		xdraw::color window_bg{ 35, 35, 40, 175 };
		xdraw::color window_border{ 0, 0, 0, 0 };

		xdraw::color child_bg{ 17, 17, 17, 82 };
		xdraw::color child_border{ 0, 0, 0, 0 };

		xdraw::color checkbox_bg{ 17, 17, 17, 82 };
		xdraw::color checkbox_border{ 140, 148, 170, 100 };
		xdraw::color checkbox_mark{ 173, 192, 255, 255 };
		xdraw::color checkbox_mark_icon{ 17, 17, 17, 255 };

		xdraw::color slider_track{ 17, 17, 17, 82 };
		xdraw::color slider_fill{ 173, 192, 255, 255 };

		xdraw::color button_bg{ 17, 17, 17, 82 };
		xdraw::color button_border{ 0, 0, 0, 0 };
		xdraw::color button_hovered{ 17, 17, 17, 120 };
		xdraw::color button_active{ 173, 192, 255, 255 };

		xdraw::color keybind_bg{ 17, 17, 17, 82 };
		xdraw::color keybind_border{ 0, 0, 0, 0 };
		xdraw::color keybind_waiting{ 173, 192, 255, 255 };

		xdraw::color combo_bg{ 17, 17, 17, 82 };
		xdraw::color combo_border{ 0, 0, 0, 0 };
		xdraw::color combo_arrow{ 221, 229, 255, 82 };
		xdraw::color combo_hovered{ 17, 17, 17, 120 };
		xdraw::color combo_popup_bg{ 17, 17, 17, 120 };
		xdraw::color combo_popup_border{ 0, 0, 0, 0 };
		xdraw::color combo_popup_item_hovered{ 17, 17, 17, 120 };
		xdraw::color combo_popup_item_selected{ 173, 192, 255, 36 };

		xdraw::color popup_bg{ 17, 17, 17, 120 };
		xdraw::color popup_border{ 0, 0, 0, 0 };

		xdraw::color picker_bg{ 17, 17, 17, 82 };
		xdraw::color picker_border{ 0, 0, 0, 0 };
		xdraw::color picker_popup_bg{ 17, 17, 17, 120 };
		xdraw::color picker_popup_border{ 0, 0, 0, 0 };

		xdraw::color text_input_bg{ 17, 17, 17, 82 };
		xdraw::color text_input_border{ 0, 0, 0, 0 };

		xdraw::color separator{ 173, 192, 255, 30 };

		xdraw::color text{ 221, 229, 255, 235 };
		xdraw::color text_dim{ 173, 192, 255, 82 };
		xdraw::color accent{ 173, 192, 255, 255 };

		// Layout estilo neverlose: cabecalho do card em caixa alta FORA do card,
		// titulo em negrito nos popups, switch no lugar do checkbox e controles
		// (slider/combo/cor) alinhados a direita na mesma linha do rotulo.
		xdraw::font* heading_font{};
		xdraw::font* title_font{};
		float heading_h{ 13.0f };
		float switch_w{ 24.0f };
		float switch_h{ 12.0f };
		float inline_ctrl_w{ 0.47f }; // fracao da linha que o combo/slider ocupa
		xdraw::color card_border{ 255, 255, 255, 10 };
		xdraw::color control_bg{ 255, 255, 255, 14 };

		// Island (2026-11-10): menu sem janela. Com card_glass ligado, o card de
		// primeiro nivel desenha o proprio vidro (sombra + blur + tinta escura +
		// filete) com o titulo DENTRO (title_font); card dentro de card e popup
		// continuam planos. Desligado vale o card antigo (child_bg + cabecalho
		// pequeno fora) — usado nas telas que moram num painel de vidro unico.
		bool card_glass{};
		float card_rounding{ 22.0f };
		xdraw::color card_glass_bg{ 16, 16, 22, 209 };
		xdraw::color card_glass_border{ 255, 255, 255, 36 };
		// multiplicador da sombra do card de vidro (0 = sem sombra, 1 = padrao)
		float card_shadow{ 1.0f };
		// preenchimento de controle ligado (switch, chip ativo); accent segue
		// sendo a cor da marca (texto/realce)
		xdraw::color control_on{ 110, 102, 232, 255 };
	};

	enum class style_var
	{
		rounding,
		checkbox_rounding,
		slider_rounding,
		button_rounding,
		keybind_rounding,
		combo_rounding,
		popup_rounding,
		combo_popup_rounding,
		picker_popup_rounding,
		color_swatch_rounding,
		text_input_rounding,
		window_pad_x,
		window_pad_y,
		item_spacing_x,
		item_spacing_y,
		frame_pad_x,
		frame_pad_y,
		border_thickness,
		checkbox_size,
		slider_h,
		keybind_w,
		keybind_h,
		combo_h,
		combo_item_h,
		swatch_w,
		swatch_h,
		text_input_h
	};

	enum class style_col
	{
		window_bg,
		window_border,
		child_bg,
		child_border,
		checkbox_bg,
		checkbox_border,
		checkbox_mark,
		checkbox_mark_icon,
		slider_track,
		slider_fill,
		button_bg,
		button_border,
		button_hovered,
		button_active,
		keybind_bg,
		keybind_border,
		keybind_waiting,
		combo_bg,
		combo_border,
		combo_arrow,
		combo_hovered,
		combo_popup_bg,
		combo_popup_border,
		combo_popup_item_hovered,
		combo_popup_item_selected,
		popup_bg,
		popup_border,
		picker_bg,
		picker_border,
		picker_popup_bg,
		picker_popup_border,
		text_input_bg,
		text_input_border,
		separator,
		text,
		text_dim,
		accent
	};

	void push_style_var( style_var var, float value );
	void pop_style_var( int count = 1 );
	void push_style_color( style_col idx, xdraw::color col );
	void pop_style_color( int count = 1 );

	namespace anim {

		[[nodiscard]] float lerp( std::uintptr_t id, float target, float speed, float initial = 0.0f );
		[[nodiscard]] float smooth( std::uintptr_t id, float target, float speed, float initial = 0.0f );
		[[nodiscard]] float get( std::uintptr_t id, float fallback = 0.0f );
		void set( std::uintptr_t id, float value );
		void remove( std::uintptr_t id );
		void clear_all( );

	} // namespace anim

	enum class bind_mode : int
	{
		toggle,
		hold_on,
		hold_off
	};

	struct setting;

	struct bind_info
	{
		int key{};
		bind_mode mode{ bind_mode::toggle };
		bool active{};
		setting* excludes{};
	};

	struct setting
	{
		bool value{};
		// Menu-checkbox state for hold-mode binds: the key ORs on top of this,
		// so checking the box keeps the feature on without holding the key.
		bool armed{};
		bind_info bind{};
		std::string name{};
		std::string category{};
		// Sem tecla, o checkbox mostra um chip "..." clicavel no lugar do chip da
		// tecla (clicou = espera a tecla). Pra features que so fazem sentido
		// segurando uma tecla (ex. auto grenade).
		bool bind_hint{};

		setting( bool v = {}, bind_info b = {}, std::string n = {}, std::string c = {} );

		explicit operator bool( ) const noexcept { return this->value; }
	};

	namespace binds {

		void register_setting( setting* s );
		void unregister_setting( setting* s );

		void process( const input_state& input );

		[[nodiscard]] std::span<setting* const> all( );
		[[nodiscard]] std::size_t count( );

		void clear_all( );

		[[nodiscard]] std::uintptr_t listening_id( );

		[[nodiscard]] const char* mode_name( bind_mode m ) noexcept;

	} // namespace binds

	inline setting::setting( bool v, bind_info b, std::string n, std::string c ) : value{ v }, armed{ v }, bind{ std::move( b ) }, name{ std::move( n ) }, category{ std::move( c ) } { binds::register_setting( this ); }

	class overlay
	{
	public:
		virtual ~overlay( ) = default;

		[[nodiscard]] std::uintptr_t id( ) const noexcept { return this->m_id; }
		[[nodiscard]] const rect& anchor( ) const noexcept { return this->m_anchor; }
		[[nodiscard]] bool is_closing( ) const noexcept { return this->m_closing; }
		[[nodiscard]] bool is_closed( ) const noexcept { return this->m_closed; }

		void update_anchor( const rect& r ) noexcept { this->m_anchor = r; }
		void request_close( ) noexcept { this->m_closing = true; }
		void force_close( ) noexcept { this->m_closing = true; this->m_closed = true; }

		[[nodiscard]] virtual bool hit_test( float x, float y ) const = 0;
		virtual bool process_input( const input_state& input ) = 0;
		virtual void render( const style& style, const input_state& input ) = 0;

	protected:
		explicit overlay( std::uintptr_t id, const rect& anchor ) : m_id{ id }, m_anchor{ anchor } {}

		std::uintptr_t m_id{ null_id };
		rect m_anchor{};
		bool m_closing{};
		bool m_closed{};
	};

	class popup_overlay : public overlay
	{
	public:
		popup_overlay( std::uintptr_t id, const rect& anchor, float width );

		[[nodiscard]] bool hit_test( float x, float y ) const override;
		bool process_input( const input_state& input ) override;
		void render( const style&, const input_state& ) override;

		void tick( );
		void set_content_h( float h );

		[[nodiscard]] float open_anim( ) const;
		[[nodiscard]] bool closing( ) const;
		[[nodiscard]] rect get_popup( ) const;

	private:
		float m_width{};
		float m_content_h{ 100.0f };
		float m_open_anim{};
		bool m_ticked_this_frame{};
		// posicao travada na 1a medicao (set_content_h): topo relativo ao anchor
		bool m_placed{};
		float m_top_offset{};
	};

	namespace overlays {

		[[nodiscard]] bool is_open( std::uintptr_t id );
		[[nodiscard]] overlay* find( std::uintptr_t id );

		void close( std::uintptr_t id );
		void close_all( );

		void touch( std::uintptr_t owner_id );

		[[nodiscard]] bool wants_input( float x, float y );
		[[nodiscard]] bool has_any( );
		[[nodiscard]] bool has_any_except( std::uintptr_t exclude );

		void process( const input_state& input );
		void render( const style& style, const input_state& input );
		void sweep( );
		void add( std::unique_ptr<overlay> ov );

	} // namespace overlays

	void push_id( std::uintptr_t id );
	void push_id( std::string_view sv );
	void push_id( const void* ptr );
	void pop_id( );
	[[nodiscard]] std::uintptr_t make_id( std::string_view label );

	struct window_state
	{
		std::string title{};
		rect bounds{};
		float cursor_x{};
		float cursor_y{};
		float line_h{};
		rect last_item{};
		bool is_child{};
		float content_h{};
		std::uintptr_t group_id{ null_id };
		bool scrollable{};
		float scroll_y{};

		// busca: identidade do card (titulo cru do begin_child), cabecalho visivel
		// dele e, em popups, a linha dona da capsula que abriu o popup
		bool is_popup{};
		// card flutuante (style.card_glass): os filhos dele nao repetem o vidro
		bool glass{};
		// coluna rolavel de cards flutuantes: o conteudo esmaece nas bordas de
		// cima/baixo quando ha rolagem (xdraw begin_fade/end_fade no end_child)
		bool fade_edges{};
		xdraw::draw_list* fade_list{};
		xdraw::draw_list::fade_mark fade_from{};
		std::string card_key{};
		std::string card_heading{};
		std::string popup_owner{};
		std::string last_label{};

		// x absoluto onde comeca o controle a direita do ultimo item (switch,
		// trilho do slider, caixa do combo). O "..." do begin_popup encosta
		// a esquerda dele, como no neverlose. 0 = item sem controle a direita.
		float ctrl_x{};
		std::uintptr_t last_item_id{};
	}; 
	
	struct child_scroll_state
	{
		float scroll{};
		float scroll_target{};
		float scrollbar_anim{};
		bool scrollbar_dragging{};
		float scrollbar_drag_offset{};
	};

	namespace layout {

		rect item( float w, float h, float label_h = 0.0f );

		[[nodiscard]] window_state* current_window( );
		[[nodiscard]] const window_state* current_window_const( );

		[[nodiscard]] std::pair<float, float> avail( );
		[[nodiscard]] float item_width( int count = 0 );

		void same_line( float offset = 0.0f );
		void new_line( );
		void spacing( float amount = 0.0f );
		void indent( float amount = 0.0f );
		void unindent( float amount = 0.0f );
		void separator( );

		void set_cursor( float x, float y );
		[[nodiscard]] std::pair<float, float> get_cursor( );

	} // namespace layout

	namespace draw {

		[[nodiscard]] xdraw::draw_list& current( );

		void push_layer( xdraw::layer l );
		void pop_layer( );

	} // namespace draw

	struct context
	{
		input_state input{};
		xui::style style{};

		std::uintptr_t active_window{};
		std::uintptr_t active_resize{};
		std::uintptr_t active_slider{};
		std::uintptr_t active_keybind{};
		std::uintptr_t active_text_input{};
		std::uintptr_t active_slider_edit{};
		std::uintptr_t active_child_scroll{};

		std::uintptr_t inside_overlay{};
		// Sub-popup aberto a partir de outro popup: sem isto o PAI conta como
		// "outro overlay" em overlay_blocking e trava os widgets do filho
		// (era por isso que o slider de wear nao arrastava).
		std::uintptr_t inside_overlay_parent{};

		std::string slider_edit_buf{};
		std::size_t slider_edit_cursor{};
		float slider_edit_blink{};

		std::vector<window_state> windows{};
		std::vector<std::uintptr_t> id_stack{};
		std::vector<xdraw::layer> layer_stack{};

		std::vector<std::pair<style_var, float>> style_var_stack{};
		std::vector<std::pair<style_col, xdraw::color>> style_color_stack{};

		std::string truncation_scratch{};

		std::unordered_map<std::uintptr_t, float> child_height_cache{};
		std::unordered_map<std::uintptr_t, child_scroll_state> child_scroll_cache{};

		// proximo begin_window sem moldura (set_next_window_frameless): nao pinta
		// fundo, nao recorta, e so arrasta pelo retangulo dado
		bool next_window_frameless{};
		rect next_window_drag{};

		[[nodiscard]] bool overlay_blocking( ) const;
	};

	[[nodiscard]] context& ctx( );

	bool initialize( HWND hwnd );
	void begin( );
	void end( );

	bool wndproc( UINT msg, WPARAM wp, LPARAM lp );
	// Zera botoes/eventos que ainda estao na fila do wndproc (perda de foco etc.).
	void cancel_input( );

	// Busca do menu. Todo widget com rotulo visivel passa pela sonda com o card
	// em que esta; o dono da sonda monta o indice. `crawl` desenha popups inline
	// (invisiveis) para que o conteudo deles tambem entre no indice. `focus`
	// contorna o widget alvo com a linha rainbow e rola o card ate ele.
	namespace search {

		enum class kind : int { toggle, slider, keybind, combo, multicombo, color, button, text_input };

		struct probe_item
		{
			std::string_view label{};
			std::string_view card{};
			std::string_view heading{};
			std::string_view owner{};
			rect r{};
			kind k{};
		};

		using probe_fn = void ( * )( const probe_item& item );
		void set_probe( probe_fn fn );

		void set_crawl( bool on );
		[[nodiscard]] bool crawling( );

		// owner vazio = widget solto no card; senao o alvo mora num popup e a
		// linha dona tambem ganha o contorno (o popup esta fechado)
		void set_focus( std::string_view label, std::string_view card, std::string_view owner, float hold_seconds, bool scroll_to );
		void hold_focus( float hold_seconds );
		void clear_focus( );
		[[nodiscard]] bool focus_active( );

		void draw_rainbow_outline( xdraw::draw_list& dl, const rect& r, float radius, float alpha, float thickness = 1.6f );

	} // namespace search

	[[nodiscard]] std::string_view truncate( std::string_view text, float max_width );
	// rotulo como o menu exibe (Title Case estilo neverlose, siglas em caixa alta)
	[[nodiscard]] std::string_view display_label( std::string_view text );
	[[nodiscard]] const char* vk_name( int vk );
	void set_highlight_target( std::string_view label, float duration_seconds = 1.0f );

	// fundo custom desenhado entre o fill e o conteudo dos popups (amphs bg);
	// xui nao conhece o rendering, entao o dono registra o hook uma vez
	using popup_bg_fn = void ( * )( xdraw::draw_list& dl, std::uintptr_t id, float x, float y, float w, float h, float alpha );
	void set_popup_bg_hook( popup_bg_fn fn );
	[[nodiscard]] popup_bg_fn popup_bg_hook( );

	// Vale so para o proximo begin_window: janela sem moldura (nao pinta fundo
	// nem borda, nao recorta o conteudo) que so e arrastada por drag_area.
	void set_next_window_frameless( const rect& drag_area );
	bool begin_window( std::string_view title, float& x, float& y, float& w, float& h, bool resizable = false, float min_w = 200.0f, float min_h = 200.0f, float reveal = 1.0f );
	void end_window( );

	bool begin_child( std::string_view title, float w, float h = 0.0f, bool scrollable = false );
	void end_child( );

	// Coluna rolavel e invisivel: agrupa cards que somados passam da altura do
	// corpo. Sem fundo e sem padding, so existe para dar rolagem aos filhos.
	bool begin_column( std::string_view title, float w, float h );
	void end_column( );

	bool begin_popup( std::string_view label, float width = 200.0f );
	// Popup aberto por codigo (chip, elemento do preview): open_popup cria o
	// overlay ancorado em `anchor`; begin_popup_anchored desenha (sem o "...")
	// com `title` no topo. Os dois no MESMO escopo de id. Fecha clicando fora.
	bool begin_popup_anchored( std::string_view label, float width, const rect& anchor, std::string_view title );
	void open_popup( std::string_view label, const rect& anchor, float width );
	[[nodiscard]] bool popup_open( std::string_view label );
	void end_popup( );

	void text( std::string_view label, xdraw::color col );

	bool button( std::string_view label, float w, float h );
	// Linha de pilulas (abas inline): todas as opcoes a vista, em vez de um
	// combo que esconde as secoes. Ocupa a largura disponivel inteira.
	bool segmented( std::string_view label, int& current, const char* const items[ ], int count, float h = 24.0f );
	// Right-click editor for an action button, sharing the setting's existing bind.
	void action_bind_popup( std::string_view label, setting& s, const rect& anchor, std::string_view title = {}, bool open_requested = false );
	bool checkbox( std::string_view label, setting& s );

	bool slider_float( std::string_view label, float& v, float v_min, float v_max, std::string_view fmt = "%.2f" );
	bool slider_int( std::string_view label, int& v, int v_min, int v_max, std::string_view fmt = "%d" );

	// Visualmente marca uma zona travada no PROXIMO slider (consome em 1 call).
	// `floor`: valor minimo permitido (NaN = sem floor); valores abaixo dele
	// pintam uma faixa vermelha fina na trilha + tooltip "Disable safe mode"
	// ao hover. `ceiling`: idem pra teto (zona de cima).
	// Usado pelo safe mode do legit (settings::g_misc.safe_mode) pra avisar o
	// user que o valor real do slider ta clampado em tempo de uso.
	void next_slider_safe_clamp( float floor = std::numeric_limits<float>::quiet_NaN( ),
		float ceiling = std::numeric_limits<float>::quiet_NaN( ) );

	// Marca o PROXIMO checkbox como trancado pelo safe mode: pinta overlay
	// vermelho em cima do switch, engole o clique, e mostra texto "safe mode"
	// embaixo quando hover. Usado pelo safe mode do movement em features que
	// injetam no usercmd (bhop, subtick strafe, jumpbug, etc) — padrao nao
	// humano que VACNet pega sem precisar de code scan.
	void next_checkbox_safe_locked( );

	bool keybind( std::string_view label, int& key );

	bool combo( std::string_view label, int& current, const char* const items[ ], int count, float width = 0.0f );

	template<typename E> requires std::is_enum_v<E>
	bool combo( std::string_view label, E& value, const char* const items[ ], int count, float width = 0.0f )
	{
		static std::unordered_map<std::uintptr_t, int> enum_storage{};

		const auto id = make_id( label );
		auto& stored = enum_storage[ id ];

		if ( !overlays::find( id ) )
		{
			stored = static_cast< int >( value );
		}

		if ( combo( label, stored, items, count, width ) )
		{
			value = static_cast< E >( stored );
			return true;
		}

		value = static_cast< E >( stored );
		return false;
	}

	bool multicombo( std::string_view label, bool* selected, const char* const items[ ], int count, float width = 0.0f );

	bool color_picker( std::string_view label, xdraw::color& col, float width = 0.0f, bool show_alpha = true );

	// Quadradinho de cor NA LINHA do item anterior (neverlose: "Glow [■] (o)"),
	// a esquerda do switch/"..."; abre o picker no clique.
	bool inline_color( std::string_view label, xdraw::color& col, bool show_alpha = true );
	// Mesmo quadradinho partido na diagonal (neverlose: "Inferno Radius [◩]"):
	// metade de cima = a, de baixo = b; cada metade abre o proprio picker.
	bool inline_color_pair( std::string_view label, xdraw::color& a, xdraw::color& b, bool show_alpha = true );

	// Cor do "Reset" no clique direito do PROXIMO color_picker (Copy/Paste/Reset
	// do neverlose). One-shot. Sem isso o Reset volta pra cor que o swatch
	// tinha na primeira vez que foi desenhado na sessao.
	void next_color_default( const xdraw::color& col );

	// Pilulas liga/desliga com quebra de linha (ESP Items do neverlose). Clique
	// alterna o bool; devolve o indice clicado com o botao DIREITO (-1 nenhum) e
	// o rect dele em out_rect, pra abrir as opcoes do item.
	struct chip
	{
		const char* label{};
		bool* value{};
	};
	int chips( std::string_view id, std::span<const chip> items, rect* out_rect = nullptr );

	// Spawn/query the internal animated color picker from a custom overlay (no window/layout needed).
	void open_color_picker_overlay( std::uintptr_t id, const rect& anchor, xdraw::color* col, bool show_alpha = true );
	bool consume_color_picker_change( std::uintptr_t id );

	bool text_input( std::string_view label, std::string& buf, std::size_t max_len = 256, std::string_view hint = "", float width_override = 0.0f );

} // namespace xui
