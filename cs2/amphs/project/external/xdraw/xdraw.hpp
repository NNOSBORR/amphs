#pragma once

#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>

#include <cstdint>
#include <vector>
#include <unordered_map>
#include <span>
#include <utility>
#include <string_view>

namespace xdraw {

	enum class layer
	{
		bottom,
		middle,
		top,
		count
	};

	enum class text_style
	{
		normal,
		outlined,
		shadowed
	};

	struct color
	{
		union
		{
			std::uint32_t val;
			struct { std::uint8_t r, g, b, a; };
		};

		constexpr color( ) : val{ 0 } {}
		constexpr color( std::uint32_t v ) : val{ v } {}
		constexpr color( std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255 ) : r{ r }, g{ g }, b{ b }, a{ a } {}

		constexpr color alpha( std::uint8_t a_ ) const { return color{ r, g, b, a_ }; }
		constexpr operator std::uint32_t( ) const { return val; }
		constexpr std::array<float, 4> to_float( ) const { return { r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f }; }
	};

	struct corner_radius
	{
		float tl{}, tr{}, br{}, bl{};

		constexpr corner_radius( ) = default;
		constexpr corner_radius( float all ) : tl{ all }, tr{ all }, br{ all }, bl{ all } {}
		constexpr corner_radius( float tl, float tr, float br, float bl ) : tl{ tl }, tr{ tr }, br{ br }, bl{ bl } {}

		static constexpr corner_radius top( float r ) { return { r, r, 0.0f, 0.0f }; }
		static constexpr corner_radius bottom( float r ) { return { 0.0f, 0.0f, r, r }; }
		static constexpr corner_radius left( float r ) { return { r, 0.0f, 0.0f, r }; }
		static constexpr corner_radius right( float r ) { return { 0.0f, r, r, 0.0f }; }
	};

	struct vertex
	{
		float pos[ 2 ];
		float uv[ 2 ];
		color col;
	};

	struct draw_cmd
	{
		std::uint32_t idx_offset{};
		std::uint32_t idx_count{};
		ID3D11ShaderResourceView* texture{};
		// Drawing is deferred: the preview may replace/release its frame meanwhile.
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> retained_texture{};
		D3D11_RECT scissor{};
		bool has_scissor{};
		// silhueta: pinta a cor do vertice onde a textura tem alfa (glow do preview)
		bool mask{};
		// vidro liquido: indice em draw_list::glass_rects (-1 = comando comum).
		// Um comando por retangulo de vidro; nada e mesclado num comando desses.
		std::int32_t glass{ -1 };
	};

	// Vidro liquido (2026-11-10): acabamento do rect_filled_blurred estilo iOS —
	// lente na borda (o fundo desfocado e deslocado nos ultimos pixels), leve
	// separacao cromatica, filete de luz e sombra interna. O miolo continua o
	// vidro fosco de sempre. `enabled` desligado = caminho antigo, intacto.
	// Larguras em px logicos (acompanham a escala do menu). Os valores padrao
	// ficam em xdraw.cpp (detail::state).
	struct glass_style
	{
		bool enabled{};
		float refraction{};   // deslocamento do fundo na borda, px (+ puxa de fora, - de dentro, 0 sem lente)
		float band{};         // largura da faixa da lente, px
		float chroma{};       // separacao R/B na borda, px
		float clarity{};      // 0..1: quanto da cena NITIDA entra na faixa (vidro mais claro na borda)
		float edge{};         // intensidade do filete de luz
		float edge_width{};   // largura do filete, px
		float back_light{};   // reflexo do lado oposto a luz (fracao do filete)
		float sheen{};        // brilho difuso da faixa do lado da luz
		float inner_shadow{}; // sombra interna do lado sem luz
		float ink_thin{};     // 0..1: quanto a tinta do vidro afina na borda
		float light_x{};      // direcao PARA a luz (y pra baixo): topo-esquerda = negativos
		float light_y{};
		float glow_radius{};  // raio do brilho que acompanha o cursor, px
	};
	[[nodiscard]] glass_style& glass_params( );

	// Modulacao do vidro liquido pros PROXIMOS rect_filled_blurred (qualquer
	// lista); o begin_frame volta ao neutro. `lens` multiplica a refracao e o
	// chroma (menu/popup/card abrindo: a lente comeca forte e "assenta");
	// `glow` > 0 liga o brilho especular que acompanha o cursor, com a posicao
	// nas mesmas coordenadas do desenho (o end_scale escala junto).
	struct glass_fx
	{
		float lens{ 1.0f };
		float glow{};
		float glow_x{};
		float glow_y{};
	};
	void set_glass_fx( const glass_fx& fx );
	[[nodiscard]] const glass_fx& current_glass_fx( );

	struct glyph
	{
		float advance{};
		float bearing_x{}, bearing_y{};
		float width{}, height{};
		float atlas_x{}, atlas_y{};
		// emoji colorido (CBDT/sbix/COLR) ja vem com as cores do proprio glifo;
		// tingir com a cor do texto apagaria o desenho.
		bool color_glyph{};
	};

	struct font
	{
		Microsoft::WRL::ComPtr<ID3D11Texture2D> atlas_tex{};
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> atlas_srv{};
		int atlas_w{};
		int atlas_h{};

		float size{};
		float ascent{};
		float descent{};
		float line_height{};

		std::unordered_map<char32_t, glyph> glyph_cache{};
		glyph missing_glyph{};

		font* fallback{};

		void* ft_library{};
		void* ft_face{};

		// Texto nitido com escala de UI: a mesma fonte rasterizada no tamanho
		// real da tela (size * escala). `source` = bytes do ttf (vivem enquanto
		// o face vive); `variants` = escala quantizada (x20) -> fonte (dona e a
		// lista global); so as duas ultimas ficam vivas.
		std::span<const std::byte> source{};
		std::vector<std::pair<int, font*>> variants{};
		[[nodiscard]] font* scaled( float scale );

		int pen_x{ 1 };
		int pen_y{ 1 };
		int row_h{ 0 };
		std::vector<std::uint8_t> atlas_bitmap{};
		bool atlas_dirty{};

		~font( );

		[[nodiscard]] const glyph& get( char32_t cp );
		[[nodiscard]] bool has_glyph( char32_t cp ) const;
		[[nodiscard]] std::pair<font*, const glyph*> resolve( char32_t cp );
		[[nodiscard]] std::pair<float, float> measure( std::string_view str );

		void flush_atlas( );
		bool rasterize( char32_t cp );
	};

	struct draw_list
	{
		std::vector<vertex> vertices{};
		std::vector<std::uint32_t> indices{};
		std::vector<draw_cmd> commands{};
		std::vector<D3D11_RECT> clip_stack{};

		void clear( );

		void push_clip( float x, float y, float w, float h );
		void push_clip_absolute( float x, float y, float w, float h );
		void pop_clip( );

		// Rolagem sem moldura (menu Island): esmaece nas bordas de cima/baixo
		// tudo o que foi desenhado nesta lista depois da marca. y_top/y_bottom
		// = bordas da area visivel; fade_top/fade_bottom = altura de cada rampa
		// (0 desliga aquela borda).
		struct fade_mark
		{
			std::size_t idx{};
			std::size_t cmd{};
		};
		[[nodiscard]] fade_mark begin_fade( );
		void end_fade( const fade_mark& mark, float y_top, float y_bottom, float fade_top, float fade_bottom );

		void rect_filled( float x, float y, float w, float h, color col );
		void rect_filled( float x, float y, float w, float h, color col, corner_radius rounding, bool aa = true );
		void rect_filled_gradient( float x, float y, float w, float h, color tl, color tr, color br, color bl );
		void rect_filled_gradient( float x, float y, float w, float h, color tl, color tr, color br, color bl, corner_radius rounding, bool aa = true );
		void rect_filled_blurred( float x, float y, float w, float h, color tint = color{ 255, 255, 255, 255 } );
		void rect_filled_blurred( float x, float y, float w, float h, corner_radius rounding, color tint = color{ 255, 255, 255, 255 }, bool aa = true );
		void circle_filled( float cx, float cy, float radius, color col, int segments = 0, bool aa = true );
		void triangle_filled( float x0, float y0, float x1, float y1, float x2, float y2, color col, bool aa = true );
		void convex_filled( std::span<const float> points, color col, bool aa = true );

		void rect( float x, float y, float w, float h, color col, float thickness = 1.0f, bool aa = true );
		void rect( float x, float y, float w, float h, color col, corner_radius rounding, float thickness = 1.0f, bool aa = true );
		void circle( float cx, float cy, float radius, color col, float thickness = 1.0f, int segments = 0, bool aa = true );
		void line( float x0, float y0, float x1, float y1, color col, float thickness = 1.0f, bool aa = true );
		void polyline( std::span<const float> points, color col, bool closed, float thickness = 1.0f, bool aa = true );
		void polyline_gradient( std::span<const float> points, std::span<const color> colors, bool closed, float thickness = 1.0f, bool aa = true );

		void text( float x, float y, std::string_view str, color col, font* f = nullptr );
		void text( float x, float y, std::string_view str, color col, text_style style, font* f = nullptr );
		void text( float x, float y, std::string_view str, color col, text_style style, color shadow_col, font* f = nullptr );

		void image( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, color tint = color{ 255, 255, 255, 255 } );
		void image( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, corner_radius rounding, color tint = color{ 255, 255, 255, 255 }, bool aa = true );
		void image_uv( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, float u0, float v0, float u1, float v1, color tint = color{ 255, 255, 255, 255 } );
		// So a SILHUETA da textura (alfa) na cor `col` — base do glow do preview.
		void image_uv_mask( float x, float y, float w, float h, ID3D11ShaderResourceView* tex, float u0, float v0, float u1, float v1, color col );

		void ensure_cmd( ID3D11ShaderResourceView* texture );
		bool mask_mode{};
		std::uint32_t emit_vtx( float x, float y, float u, float v, color c );
		void emit_idx( std::uint32_t a, std::uint32_t b, std::uint32_t c );
		void emit_quad( std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d );

		void build_rounded_rect_path( float x, float y, float w, float h, corner_radius r, std::vector<float>& path ) const;
		[[nodiscard]] int auto_segments( float radius ) const;

		// Vidro liquido: um registro por rect_filled_blurred (o comando aponta
		// pra ca). `ink` = a tinta que quem chama pinta logo depois por cima do
		// blur (rect_filled com a mesma geometria): ela e dobrada no shader do
		// vidro pra luz de borda ficar POR CIMA da tinta e a tinta poder afinar
		// na borda. Geometria em px da lista (end_scale escala junto).
		struct glass_rect
		{
			float x{}, y{}, w{}, h{};
			float r[ 4 ]{};       // tl, tr, br, bl (ja limitados a metade do menor lado)
			color ink{};          // a = 0: sem tinta dobrada
			float tint_a{ 1.0f }; // alfa do tint na emissao (0..1): base do fade da tinta
			float scale{ 1.0f };  // escala de UI aplicada (end_scale)
			float lens{ 1.0f };   // glass_fx na emissao
			float glow{};
			float glow_x{}, glow_y{};
		};
		std::vector<glass_rect> glass_rects{};
		std::int32_t glass_pending{ -1 };
		void mark_glass( float x, float y, float w, float h, const corner_radius& r, color tint );
		[[nodiscard]] bool fold_glass_ink( float x, float y, float w, float h, const corner_radius& r, color col );

		// "Pop" de um bloco (card entrando, pilula apertada): escala em torno de um
		// pivo, desloca e multiplica o alfa de tudo o que ESTA lista recebeu depois
		// da marca. Recortes abertos depois da marca acompanham; o recorte que ja
		// valia na marca (o do pai) fica onde esta. So mexe no desenho: layout e
		// hit-test nao mudam.
		struct pop_mark
		{
			std::size_t vtx{};
			std::size_t cmd{};
			D3D11_RECT clip{};
			bool has_clip{};
		};
		[[nodiscard]] pop_mark begin_pop( ) const;
		void end_pop( const pop_mark& mark, float scale, float pivot_x, float pivot_y, float dx = 0.0f, float dy = 0.0f, float alpha = 1.0f );
	};

	struct gif_image
	{
		struct frame
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
			float delay{};
			int x{}, y{}, w{}, h{};
			int disposal{};
		};

		std::vector<frame> frames{};
		std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> composited{};
		int canvas_w{};
		int canvas_h{};
		int current_idx{};
		float elapsed{};

		void update( float dt );
		void reset( );

		[[nodiscard]] ID3D11ShaderResourceView* current_srv( ) const;
		[[nodiscard]] int frame_count( ) const { return static_cast< int >( frames.size( ) ); }
		[[nodiscard]] int width( ) const { return canvas_w; }
		[[nodiscard]] int height( ) const { return canvas_h; }
		[[nodiscard]] bool valid( ) const { return !frames.empty( ) && !composited.empty( ); }
	};

	bool initialize( ID3D11Device* device, ID3D11DeviceContext* context );

	void begin_frame( bool update_timing = true );
	void end_frame( );

	[[nodiscard]] draw_list& get( layer l = layer::middle );
	[[nodiscard]] draw_list& get_glow( layer l = layer::middle );

	[[nodiscard]] Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> create_srv_from_rgba( const std::uint8_t* pixels, int w, int h );
	[[nodiscard]] Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> load_texture( std::span<const std::byte> data, int* w = nullptr, int* h = nullptr );
	[[nodiscard]] Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> load_svg( std::span<const std::byte> data, float scale = 1.0f, int* out_width = nullptr, int* out_height = nullptr );
	[[nodiscard]] Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> load_svg( const char* svg_text, float scale = 1.0f, int* out_width = nullptr, int* out_height = nullptr );

	[[nodiscard]] gif_image load_gif( std::span<const std::byte> data );
	[[nodiscard]] font* load_font( std::span<const std::byte> data, float size_px, int atlas_w = 1024, int atlas_h = 1024 );

	void push_font( font* f );
	void pop_font( );

	[[nodiscard]] font* current_font( );
	[[nodiscard]] font* primary_font( );

	// Publish output dimensions on the render thread; readers never touch D3D.
	void set_viewport_size( int width, int height );
	[[nodiscard]] std::pair<int, int> viewport_size( );
	[[nodiscard]] std::pair<float, float> measure_text( std::string_view str, font* f = nullptr );

	// Escala em que o texto vai aparecer na tela (a do menu, entre begin_scale e
	// end_scale). != 1: o texto usa a fonte rasterizada nesse tamanho e cada
	// letra cai no pixel exato depois de escalada, em vez do atlas esticado
	// (que borrava). begin_frame volta pra 1.
	void set_text_scale( float scale );
	[[nodiscard]] float text_scale( );

	// Escala de UI: tudo que for emitido (vertices + scissors, todas as camadas
	// e glow) entre begin_scale e end_scale e escalado em torno de (0,0).
	// Coordenadas logicas = tela / scale.
	struct scale_mark
	{
		std::size_t vtx[ 6 ]{};
		std::size_t cmd[ 6 ]{};
	};
	[[nodiscard]] scale_mark begin_scale( );
	void end_scale( const scale_mark& mark, float scale );
	// Multiplica o alfa de tudo que foi desenhado desde a marca (todas as
	// camadas): fade de abrir/fechar do menu sem janela, que nao tem um fundo
	// unico pra animar.
	void fade_since( const scale_mark& mark, float alpha );
	// Escala em torno de um pivo tudo que foi desenhado desde a marca (todas as
	// camadas, recortes e vidro juntos): mola de abrir/fechar do menu. Chamar
	// ANTES do end_scale, em coordenadas logicas.
	void scale_since( const scale_mark& mark, float scale, float pivot_x, float pivot_y );

	// Delta do frame. Com set_time_scale != 1 sai multiplicado (e limitado a
	// 50 ms pra mola nenhuma explodir); 1 = delta cru, comportamento antigo.
	[[nodiscard]] float delta_time( );
	[[nodiscard]] float framerate( );
	// Velocidade das animacoes de quem desenha DEPOIS desta chamada (o menu
	// liga no comeco do draw dele e volta pra 1 no fim; o begin_frame zera).
	void set_time_scale( float scale );

	// Forca do desfoque do vidro (rect_filled_blurred), global: 0 = sem blur
	// (o vidro vira so a tinta, e o passe de blur nem roda), 1..4 = quantos
	// niveis da cadeia de downsample (4 = o desfoque de sempre).
	void set_blur_strength( int levels );
	[[nodiscard]] int blur_strength( );

	[[nodiscard]] ID3D11Device* device( );

} // namespace xdraw

namespace tokens {

	// amphs.club dark: all-black body, muted steel accent
	inline xdraw::color col_accent{ 167, 162, 250, 255 }; // = preset 0 do menu (glass 2026-10-29, lavanda)
	inline xdraw::color col_dark{ 16, 16, 22, 209 }; // Island 2026-11-10: tinta do vidro (ilha, cards)
	inline xdraw::color col_text{ 255, 255, 255, 250 };
	inline xdraw::color col_text_dim{ 198, 198, 210, 235 };
	inline xdraw::color col_card{ 255, 255, 255, 12 };
	inline xdraw::color col_elevated{ 32, 32, 40, 240 };
	inline xdraw::color col_sidebar{ 6, 6, 10, 64 };

	constexpr auto pad{ 12.0f };
	constexpr auto nav_h{ 40.0f };
	constexpr auto sidebar_w{ 76.0f };
	constexpr auto subrow_h{ 30.0f };
	constexpr auto sub_icon_h{ 13.0f };
	constexpr auto avatar_size{ 38.0f };
	constexpr auto gap{ 7.0f };
	constexpr auto card_rounding{ 3.0f };
	constexpr auto btn_rounding{ 3.0f };

} // namespace tokens
