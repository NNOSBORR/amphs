#pragma once

// ─── pintura em cima da skin, direto na arma 3D do preview ───────────────────
// Tela propria (overlay 820x560, base do desenho aprovado em
// tools/menu_shots/mockups/CustomizePaintEditor.dc.html) aberta pelo card
// Texture da popup Customize. A vista e a imagem do preview 3D do jogo (o painel
// Panorama do menu): o mouse pinta onde passa em cima da arma.
//
// Como o mouse vira ponto da textura: features::preview::uv_scan mede, pra cada
// pixel da imagem, em que ponto da textura ele cai (a arma e redesenhada por
// meio segundo com materiais de listras; enquanto isso a tela mostra uma copia
// parada). Com esse mapa o pincel e projetado da TELA na camada
// (features::changer::skin_paint): cada pixel coberto pelo pincel carimba o
// texel dele. Girou a arma = le de novo.
//
// O que se ve na arma so muda quando o jogo remonta a textura da skin (~1 s
// depois do traco: Apply automatico). Ate la o traco aparece como linha por cima
// da imagem.
//
// Nada aqui toca o jogo direto: Apply grava a camada (skin_paint::save) e sobe a
// geracao do paintkit_colors.
//
// Incluir DEPOIS de rendering.hpp e island_ui.hpp (usa xui, xdraw, tokens,
// g_fonts e rendering::island).

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <core/features/changer/paintkit_colors.hpp>
#include <core/features/changer/skin_paint.hpp>
#include <core/features/preview/preview.hpp>
#include <core/features/preview/uv_scan.hpp>
#include <external/lz4/lz4.h>

namespace rendering::paint_editor {

	struct open_args
	{
		std::int16_t def{};
		int kit{};
		std::string title{};               // "AK-47 | Neon Rider"
		std::uintptr_t parent{};           // overlay de quem abriu (nao bloqueia o editor)
		std::function<void( )> on_apply{}; // depois de gravar: liga o Colors do skin
		float* rot_x{};                    // rotacao do preview do menu (a mesma do modal)
		float* rot_y{};
	};

	namespace detail {

		namespace paint = features::changer::skin_paint;
		namespace scan = features::preview::uv_scan;
		using image = features::changer::recolor::image;
		using srv = Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>;

		constexpr int k_n{ paint::k_size };
		constexpr std::size_t k_undo_limit{ 48 };
		constexpr float k_map_to_texel{ static_cast< float >( k_n ) / 65535.0f };

		enum class tool : int { move, brush, eraser, fill, pick };

		// ferramenta e pincel ficam de uma abertura pra outra. ⚠️ o xui::color_picker
		// guarda o ENDERECO da cor: tem que ser storage que nunca se move.
		inline xdraw::color g_color{ 240, 56, 155, 255 };
		inline tool g_tool{ tool::brush };
		inline float g_size{ 24.0f };
		inline float g_opacity{ 1.0f };
		inline bool g_square{};

		// retangulo inteiro com cantos INCLUSIVOS; vazio enquanto x1 < x0
		struct irect
		{
			int x0{ k_n }, y0{ k_n }, x1{ -1 }, y1{ -1 };

			[[nodiscard]] bool empty( ) const { return x1 < x0 || y1 < y0; }
			[[nodiscard]] int w( ) const { return x1 - x0 + 1; }
			[[nodiscard]] int h( ) const { return y1 - y0 + 1; }

			void add( int ax0, int ay0, int ax1, int ay1 )
			{
				x0 = std::min( x0, ax0 ); y0 = std::min( y0, ay0 );
				x1 = std::max( x1, ax1 ); y1 = std::max( y1, ay1 );
			}

			void clip( )
			{
				x0 = std::max( x0, 0 ); y0 = std::max( y0, 0 );
				x1 = std::min( x1, k_n - 1 ); y1 = std::min( y1, k_n - 1 );
			}
		};

		struct undo_step
		{
			irect area{};
			std::vector<char> before{}, after{}; // pixels da area, LZ4
		};

		// traco desenhado por cima da imagem ate o preview voltar com a textura nova
		struct trail
		{
			std::vector<float> points{}; // x,y em fracao do frame (0..1)
			xdraw::color color{};
			float width{};               // largura em fracao da LARGURA do frame
			bool sent{};                 // ja foi no Apply: some quando a textura chega
		};

		[[nodiscard]] inline std::vector<char> pack( const std::vector<std::uint8_t>& rgba, const irect& area )
		{
			if ( area.empty( ) ) return {};
			const auto row = static_cast< std::size_t >( area.w( ) ) * 4;
			std::vector<char> raw( row * static_cast< std::size_t >( area.h( ) ) );
			for ( auto y = area.y0; y <= area.y1; ++y )
			{
				std::memcpy( raw.data( ) + static_cast< std::size_t >( y - area.y0 ) * row,
					rgba.data( ) + ( static_cast< std::size_t >( y ) * k_n + area.x0 ) * 4, row );
			}

			std::vector<char> out( static_cast< std::size_t >( LZ4_compressBound( static_cast< int >( raw.size( ) ) ) ) );
			const auto size = LZ4_compress_default( raw.data( ), out.data( ), static_cast< int >( raw.size( ) ), static_cast< int >( out.size( ) ) );
			out.resize( static_cast< std::size_t >( std::max( size, 0 ) ) );
			return out;
		}

		inline void unpack( std::vector<std::uint8_t>& rgba, const irect& area, const std::vector<char>& packed )
		{
			if ( area.empty( ) || packed.empty( ) ) return;
			const auto row = static_cast< std::size_t >( area.w( ) ) * 4;
			std::vector<char> raw( row * static_cast< std::size_t >( area.h( ) ) );
			if ( LZ4_decompress_safe( packed.data( ), raw.data( ), static_cast< int >( packed.size( ) ), static_cast< int >( raw.size( ) ) )
				!= static_cast< int >( raw.size( ) ) ) return;

			for ( auto y = area.y0; y <= area.y1; ++y )
			{
				std::memcpy( rgba.data( ) + ( static_cast< std::size_t >( y ) * k_n + area.x0 ) * 4,
					raw.data( ) + static_cast< std::size_t >( y - area.y0 ) * row, row );
			}
		}

		// a "tinta" pintada por cima do pixel base com cobertura a (0..1)
		inline void over( std::uint8_t* px, const std::uint8_t* base, const xdraw::color& ink, float a )
		{
			const auto ba = static_cast< float >( base[ 3 ] ) * ( 1.0f / 255.0f );
			const auto out_a = a + ba * ( 1.0f - a );
			if ( out_a <= 0.0005f )
			{
				px[ 0 ] = px[ 1 ] = px[ 2 ] = px[ 3 ] = 0;
				return;
			}

			const auto keep = ba * ( 1.0f - a ) / out_a, take = a / out_a;
			px[ 0 ] = static_cast< std::uint8_t >( static_cast< float >( base[ 0 ] ) * keep + static_cast< float >( ink.r ) * take + 0.5f );
			px[ 1 ] = static_cast< std::uint8_t >( static_cast< float >( base[ 1 ] ) * keep + static_cast< float >( ink.g ) * take + 0.5f );
			px[ 2 ] = static_cast< std::uint8_t >( static_cast< float >( base[ 2 ] ) * keep + static_cast< float >( ink.b ) * take + 0.5f );
			px[ 3 ] = static_cast< std::uint8_t >( std::min( out_a, 1.0f ) * 255.0f + 0.5f );
		}

		class editor final : public xui::overlay
		{
		public:
			editor( std::uintptr_t id, open_args args ) : overlay{ id, xui::rect{} }, m_args{ std::move( args ) }
			{
				if ( !paint::load( m_args.def, m_args.kit, m_layer ) )
				{
					m_layer.w = m_layer.h = k_n;
					m_layer.rgba.assign( static_cast< std::size_t >( k_n ) * k_n * 4, 0 );
				}
				m_cov.assign( static_cast< std::size_t >( k_n ) * k_n, 0 );

				auto& c = xui::ctx( );
				c.active_window = c.active_resize = c.active_slider = c.active_child_scroll = xui::null_id;
				c.active_text_input = c.active_slider_edit = xui::null_id;
			}

			~editor( ) override
			{
				scan::tick( false, 0 ); // a arma do preview volta pro material dela
			}

			[[nodiscard]] bool hit_test( float, float ) const override { return !m_closed; }

			bool process_input( const xui::input_state& input ) override
			{
				if ( m_closing || m_child_open ) return true;
				const auto keys = input.key_presses( );
				if ( std::find( keys.begin( ), keys.end( ), VK_ESCAPE ) != keys.end( ) ) leave( );
				return true; // tela cheia de trabalho: nada passa pro menu embaixo
			}

			void render( const xui::style&, const xui::input_state& input ) override
			{
				m_retired.clear( ); // texturas trocadas no frame anterior: ja foram desenhadas

				if ( m_closing )
				{
					scan::tick( false, 0 );
					// espera soltar o mouse: o clique do Back nao pode cair no que esta embaixo
					if ( !input.mouse_down && !input.rmb_down ) m_closed = true;
					return;
				}

				auto& c = xui::ctx( );
				auto& dl = xdraw::get( xdraw::layer::top );

				const auto ui_scale = std::clamp( settings::g_misc.menu_scale.value, 0.6f, 2.0f );
				const auto [ vw, vh ] = xdraw::viewport_size( );
				const auto sw = vw > 16 ? static_cast< float >( vw ) / ui_scale : 1920.0f;
				const auto sh = vh > 16 ? static_cast< float >( vh ) / ui_scale : 1080.0f;
				xui::rect panel{ 0.0f, 0.0f, std::min( 820.0f, sw - 16.0f ), std::min( 560.0f, sh - 16.0f ) };
				panel.x = std::floor( ( sw - panel.w ) * 0.5f );
				panel.y = std::floor( ( sh - panel.h ) * 0.5f );

				// escurece o menu atras (a popup Customize continua aberta embaixo) e desenha o painel
				dl.rect_filled( 0.0f, 0.0f, sw, sh, xdraw::color{ 8, 8, 12, 150 } );
				dl.rect_filled_blurred( panel.x, panel.y, panel.w, panel.h, xdraw::corner_radius{ 18.0f } );
				dl.rect_filled( panel.x, panel.y, panel.w, panel.h, xdraw::color{ 16, 16, 22, 230 }, xdraw::corner_radius{ 18.0f } );
				dl.rect( panel.x, panel.y, panel.w, panel.h, xdraw::color{ 255, 255, 255, 36 }, xdraw::corner_radius{ 18.0f } );

				if ( !input.mouse_down && !input.rmb_down ) m_ready = true;

				const auto old_inside = c.inside_overlay, old_parent = c.inside_overlay_parent;
				c.inside_overlay = m_ready ? m_id : xui::null_id;
				c.inside_overlay_parent = m_args.parent;
				m_child_open = m_ready && c.overlay_blocking( ); // seletor de cor aberto por cima

				xui::draw::push_layer( xdraw::layer::top );
				dl.push_clip( panel.x, panel.y, panel.w, panel.h );
				xui::window_state win{};
				win.title = "##paint_editor";
				win.bounds = panel;
				win.is_child = true;
				win.is_popup = true;
				c.windows.push_back( std::move( win ) );
				xui::push_id( m_id );

				m_input = &input;
				m_blocked = !m_ready || m_child_open;
				m_mouse_free = true;

				constexpr auto k_pad{ 14.0f };
				constexpr auto k_header_h{ 34.0f };
				constexpr auto k_aside_w{ 232.0f };
				const xui::rect header{ panel.x + k_pad, panel.y + k_pad, panel.w - k_pad * 2.0f, k_header_h };
				const auto body_y = header.bottom( ) + 10.0f;
				const auto body_h = panel.bottom( ) - k_pad - body_y;
				const xui::rect aside{ panel.right( ) - k_pad - k_aside_w, body_y, k_aside_w, body_h };
				const xui::rect view{ panel.x + k_pad, body_y, aside.x - 12.0f - ( panel.x + k_pad ), body_h };

				this->poll_background( );
				this->shortcuts( input );
				this->draw_header( header );
				this->draw_aside( aside ); // antes da vista: uma barra arrastada segura o mouse
				this->draw_view( view );
				this->pump_apply( );

				m_input = nullptr;
				xui::pop_id( );
				c.windows.pop_back( );
				dl.pop_clip( );
				xui::draw::pop_layer( );
				c.inside_overlay = old_inside;
				c.inside_overlay_parent = old_parent;
			}

		private:
			// imagem do preview usada neste frame
			struct shot
			{
				ID3D11ShaderResourceView* texture{};
				float w{}, h{};
			};

			// ── estado ────────────────────────────────────────────────────────
			open_args m_args{};
			image m_layer{};
			std::vector<std::uint8_t> m_base{}; // camada no inicio do traco (base da mistura + desfazer)
			std::vector<std::uint8_t> m_cov{};  // cobertura do traco atual (0..255 por texel)
			std::shared_ptr<const image> m_bg{};
			int m_bg_state{ 1 };
			std::vector<srv> m_retired{};

			// vista
			float m_zoom{ 1.0f };
			float m_fx{ 0.5f }, m_fy{ 0.5f };   // ponto do frame (0..1) no centro da vista
			float m_rot_x{}, m_rot_y{};         // so quando o menu nao passou a rotacao dele
			bool m_rotating{};
			bool m_panning{};
			std::uint64_t m_view_key{};
			srv m_frozen{};                     // copia parada do frame enquanto a arma esta com listras
			int m_frozen_hold{};

			// traco
			bool m_stroking{};
			float m_last_x{}, m_last_y{};       // em pixel do mapa
			irect m_stroke_area{};
			std::vector<trail> m_trails{};
			int m_active_bar{ -1 };

			// aplicar sozinho depois de cada mudanca
			bool m_apply_pending{};
			std::chrono::steady_clock::time_point m_apply_at{};
			bool m_trails_waiting{}, m_trails_seen{};
			std::uint32_t m_trails_generation{};
			std::chrono::steady_clock::time_point m_trails_clear_at{}, m_trails_deadline{};

			std::vector<undo_step> m_undo{}, m_redo{};
			bool m_dirty{};
			std::string m_status{};
			std::chrono::steady_clock::time_point m_status_until{};

			bool m_ready{};
			bool m_child_open{};
			bool m_blocked{};
			bool m_mouse_free{};
			const xui::input_state* m_input{};

#ifdef AMPHS_PREVIEW
			// O preview do menu nao tem jogo: a "arma" e a camada desenhada pelo mapa
			// de teste do stub do uv_scan (mesmo caminho de pintura do jogo).
			srv m_fake_srv{};
			std::vector<std::uint8_t> m_fake_rgba{};
			int m_fake_w{}, m_fake_h{};
			bool m_fake_dirty{ true };
#endif

			// ── utilitarios de UI ─────────────────────────────────────────────
			[[nodiscard]] bool hot( const xui::rect& r ) const { return !m_blocked && m_input->in_rect( r ); }
			[[nodiscard]] bool clicked( const xui::rect& r ) const { return hot( r ) && m_input->mouse_clicked; }

			void say( std::string text )
			{
				m_status = std::move( text );
				m_status_until = std::chrono::steady_clock::now( ) + std::chrono::seconds( 4 );
			}

			static void label( float x, float y, float h, std::string_view text, xdraw::color col, xdraw::font* f )
			{
				const auto th = xdraw::measure_text( text, f ).second;
				xdraw::get( xdraw::layer::top ).text( std::floor( x ), std::floor( y + ( h - th ) * 0.5f ), text, col, f );
			}

			static void label_right( float right, float y, float h, std::string_view text, xdraw::color col, xdraw::font* f )
			{
				const auto [ tw, th ] = xdraw::measure_text( text, f );
				xdraw::get( xdraw::layer::top ).text( std::floor( right - tw ), std::floor( y + ( h - th ) * 0.5f ), text, col, f );
			}

			// ── camada ────────────────────────────────────────────────────────
			void touch( )
			{
#ifdef AMPHS_PREVIEW
				m_fake_dirty = true;
#endif
			}

			void schedule_apply( )
			{
				m_apply_pending = true;
				m_apply_at = std::chrono::steady_clock::now( ) + std::chrono::milliseconds( 250 );
			}

			void push_step( undo_step step )
			{
				if ( step.area.empty( ) ) return;
				m_undo.push_back( std::move( step ) );
				if ( m_undo.size( ) > k_undo_limit ) m_undo.erase( m_undo.begin( ) );
				m_redo.clear( );
				m_dirty = true;
				this->schedule_apply( );
			}

			void undo( )
			{
				if ( m_stroking || m_undo.empty( ) ) return;
				auto step = std::move( m_undo.back( ) );
				m_undo.pop_back( );
				unpack( m_layer.rgba, step.area, step.before );
				m_redo.push_back( std::move( step ) );
				m_dirty = true;
				this->touch( );
				this->schedule_apply( );
			}

			void redo( )
			{
				if ( m_stroking || m_redo.empty( ) ) return;
				auto step = std::move( m_redo.back( ) );
				m_redo.pop_back( );
				unpack( m_layer.rgba, step.area, step.after );
				m_undo.push_back( std::move( step ) );
				m_dirty = true;
				this->touch( );
				this->schedule_apply( );
			}

			void reset( )
			{
				if ( m_stroking ) return;
				irect all{ 0, 0, k_n - 1, k_n - 1 };
				undo_step step{ all, pack( m_layer.rgba, all ), {} };
				std::fill( m_layer.rgba.begin( ), m_layer.rgba.end( ), std::uint8_t{} );
				step.after = pack( m_layer.rgba, all );
				this->touch( );
				this->push_step( std::move( step ) );
			}

			bool apply( )
			{
				m_apply_pending = false;
				if ( !paint::save( m_args.def, m_args.kit, m_layer ) )
				{
					this->say( "Could not save the drawing." );
					return false;
				}

				if ( m_args.on_apply ) m_args.on_apply( );
				features::changer::paintkit_colors::invalidate( );
				m_dirty = false;

				// os tracos por cima da imagem somem quando a textura nova chegar no preview
				for ( auto& t : m_trails ) t.sent = true;
				const auto now = std::chrono::steady_clock::now( );
				m_trails_waiting = !m_trails.empty( );
				m_trails_seen = false;
				m_trails_generation = features::changer::paintkit_colors::pattern_generation( );
				m_trails_deadline = now + std::chrono::seconds( 4 );
				return true;
			}

			void pump_apply( )
			{
				const auto now = std::chrono::steady_clock::now( );
				if ( m_apply_pending && !m_stroking && now >= m_apply_at ) this->apply( );

				if ( !m_trails_waiting ) return;
				if ( !m_trails_seen && features::changer::paintkit_colors::pattern_generation( ) != m_trails_generation )
				{
					// textura pronta: o painel ainda leva um instante pra remontar com ela
					m_trails_seen = true;
					m_trails_clear_at = now + std::chrono::milliseconds( 900 );
				}
				if ( ( m_trails_seen && now >= m_trails_clear_at ) || now >= m_trails_deadline )
				{
					std::erase_if( m_trails, [ ]( const trail& t ) { return t.sent; } );
					m_trails_waiting = false;
				}
			}

			void leave( )
			{
				if ( m_dirty || m_apply_pending ) this->apply( ); // sair nunca joga o desenho fora
				scan::tick( false, 0 );
				this->request_close( );
			}

			// cor da textura no texel: pattern do kit com a camada por cima
			void composite( int x, int y, std::uint8_t out[ 3 ] ) const
			{
				const auto index = ( static_cast< std::size_t >( y ) * k_n + x ) * 4;
				const std::uint8_t gray[ 3 ]{ 70, 70, 78 };
				const auto* under = m_bg ? m_bg->rgba.data( ) + index : gray;
				const auto* top = m_layer.rgba.data( ) + index;
				const auto a = static_cast< float >( top[ 3 ] ) * ( 1.0f / 255.0f );
				for ( auto i = 0; i < 3; ++i )
				{
					out[ i ] = static_cast< std::uint8_t >( static_cast< float >( under[ i ] ) * ( 1.0f - a ) + static_cast< float >( top[ i ] ) * a + 0.5f );
				}
			}

			// um texel do traco atual: o traco inteiro vale a MAIOR cobertura (passar duas
			// vezes no mesmo lugar nao acumula)
			void cover_texel( int x, int y, std::uint8_t cover )
			{
				auto& best = m_cov[ static_cast< std::size_t >( y ) * k_n + x ];
				if ( cover <= best ) return;
				best = cover;

				const auto index = ( static_cast< std::size_t >( y ) * k_n + x ) * 4;
				const auto a = static_cast< float >( cover ) * ( 1.0f / 255.0f ) * g_opacity;
				auto* px = m_layer.rgba.data( ) + index;
				const auto* base = m_base.data( ) + index;
				if ( g_tool == tool::eraser )
				{
					px[ 0 ] = base[ 0 ]; px[ 1 ] = base[ 1 ]; px[ 2 ] = base[ 2 ];
					px[ 3 ] = static_cast< std::uint8_t >( static_cast< float >( base[ 3 ] ) * ( 1.0f - a ) + 0.5f );
				}
				else
				{
					over( px, base, g_color, a );
				}
			}

			// disco na textura em volta do ponto que um pixel da tela enxerga
			void splat( float cx, float cy, float radius, float strength )
			{
				irect box{ static_cast< int >( std::floor( cx - radius ) ), static_cast< int >( std::floor( cy - radius ) ),
					static_cast< int >( std::ceil( cx + radius ) ), static_cast< int >( std::ceil( cy + radius ) ) };
				box.clip( );
				if ( box.empty( ) ) return;

				for ( auto y = box.y0; y <= box.y1; ++y )
				{
					for ( auto x = box.x0; x <= box.x1; ++x )
					{
						const auto dx = static_cast< float >( x ) + 0.5f - cx, dy = static_cast< float >( y ) + 0.5f - cy;
						const auto cover = strength * std::clamp( radius + 0.5f - std::sqrt( dx * dx + dy * dy ), 0.0f, 1.0f );
						const auto value = static_cast< std::uint8_t >( cover * 255.0f + 0.5f );
						if ( value ) this->cover_texel( x, y, value );
					}
				}
				m_stroke_area.add( box.x0, box.y0, box.x1, box.y1 );
			}

			// Carimbo do pincel em (cx, cy) da TELA (em pixel do mapa): cada pixel do
			// mapa coberto pelo pincel pinta o ponto da textura que ele enxerga.
			void stamp( const scan::surface& s, float cx, float cy, float radius )
			{
				const auto step = std::max( 1, static_cast< int >( radius / 36.0f ) );
				const auto x0 = std::max( 0, static_cast< int >( std::floor( cx - radius - 1.0f ) ) );
				const auto y0 = std::max( 0, static_cast< int >( std::floor( cy - radius - 1.0f ) ) );
				const auto x1 = std::min( s.w - 1, static_cast< int >( std::ceil( cx + radius + 1.0f ) ) );
				const auto y1 = std::min( s.h - 1, static_cast< int >( std::ceil( cy + radius + 1.0f ) ) );

				for ( auto y = y0; y <= y1; y += step )
				{
					for ( auto x = x0; x <= x1; x += step )
					{
						const auto i = static_cast< std::size_t >( y ) * s.w + x;
						if ( s.u[ i ] == scan::k_none ) continue;

						const auto dx = static_cast< float >( x ) + 0.5f - cx, dy = static_cast< float >( y ) + 0.5f - cy;
						const auto distance = g_square ? std::max( std::fabs( dx ), std::fabs( dy ) ) : std::sqrt( dx * dx + dy * dy );
						const auto cover = std::clamp( radius + 0.5f - distance, 0.0f, 1.0f );
						if ( cover <= 0.0f ) continue;

						// quantos texels um passo do mapa anda aqui; salto grande = costura do UV, nao escala
						auto spread{ 0.0f };
						const auto probe = [ & ]( std::size_t j )
						{
							if ( s.u[ j ] == scan::k_none ) return;
							const auto du = std::fabs( static_cast< float >( s.u[ j ] ) - static_cast< float >( s.u[ i ] ) ) * k_map_to_texel;
							const auto dv = std::fabs( static_cast< float >( s.v[ j ] ) - static_cast< float >( s.v[ i ] ) ) * k_map_to_texel;
							const auto d = std::max( du, dv );
							if ( d < 24.0f ) spread = std::max( spread, d );
						};
						if ( x + step < s.w ) probe( i + static_cast< std::size_t >( step ) );
						if ( y + step < s.h ) probe( i + static_cast< std::size_t >( step ) * s.w );

						this->splat( static_cast< float >( s.u[ i ] ) * k_map_to_texel, static_cast< float >( s.v[ i ] ) * k_map_to_texel,
							std::clamp( spread * 0.75f + 0.9f, 1.0f, 14.0f ), cover );
					}
				}
				this->touch( );
			}

			void stroke_begin( const scan::surface& s, float x, float y, float radius, float nx, float ny, float width )
			{
				m_base = m_layer.rgba;
				std::fill( m_cov.begin( ), m_cov.end( ), std::uint8_t{} );
				m_stroke_area = {};
				m_stroking = true;
				m_last_x = x;
				m_last_y = y;
				this->stamp( s, x, y, radius );

				trail t{};
				t.points = { nx, ny };
				t.width = width;
				t.color = g_tool == tool::eraser ? xdraw::color{ 20, 20, 26, 150 }
					: xdraw::color{ g_color.r, g_color.g, g_color.b, static_cast< std::uint8_t >( g_opacity * 255.0f ) };
				m_trails.push_back( std::move( t ) );
			}

			void stroke_to( const scan::surface& s, float x, float y, float radius, float nx, float ny )
			{
				const auto dx = x - m_last_x, dy = y - m_last_y;
				const auto distance = std::sqrt( dx * dx + dy * dy );
				const auto spacing = std::max( 1.0f, radius * 0.3f );
				if ( distance < spacing ) return;

				const auto steps = static_cast< int >( distance / spacing );
				for ( auto i = 1; i <= steps; ++i )
				{
					const auto t = static_cast< float >( i ) * spacing / distance;
					this->stamp( s, m_last_x + dx * t, m_last_y + dy * t, radius );
				}
				const auto done = static_cast< float >( steps ) * spacing / distance;
				m_last_x += dx * done;
				m_last_y += dy * done;

				if ( !m_trails.empty( ) && m_trails.back( ).points.size( ) < 4096 )
				{
					m_trails.back( ).points.push_back( nx );
					m_trails.back( ).points.push_back( ny );
				}
			}

			void stroke_end( )
			{
				m_stroking = false;
				m_stroke_area.clip( );
#ifdef AMPHS_PREVIEW
				m_trails.clear( ); // a "arma" de teste ja mostra a camada na hora
#endif
				if ( m_stroke_area.empty( ) )
				{
					// passou so por fora da arma: nada pintado, nada pra esperar
					if ( !m_trails.empty( ) && !m_trails.back( ).sent ) m_trails.pop_back( );
					return;
				}
				this->push_step( { m_stroke_area, pack( m_base, m_stroke_area ), pack( m_layer.rgba, m_stroke_area ) } );
			}

			// balde: regiao de cor parecida da TEXTURA a partir do texel clicado
			void fill( int sx, int sy )
			{
				if ( sx < 0 || sy < 0 || sx >= k_n || sy >= k_n ) return;
				constexpr int k_tolerance{ 30 };
				std::uint8_t seed[ 3 ]{};
				this->composite( sx, sy, seed );

				m_base = m_layer.rgba;
				std::fill( m_cov.begin( ), m_cov.end( ), std::uint8_t{} );
				const auto match = [ & ]( int x, int y )
				{
					if ( m_cov[ static_cast< std::size_t >( y ) * k_n + x ] ) return false;
					std::uint8_t c[ 3 ]{};
					this->composite( x, y, c );
					return std::abs( c[ 0 ] - seed[ 0 ] ) <= k_tolerance && std::abs( c[ 1 ] - seed[ 1 ] ) <= k_tolerance
						&& std::abs( c[ 2 ] - seed[ 2 ] ) <= k_tolerance;
				};

				irect area{};
				std::vector<std::pair<int, int>> stack{ { sx, sy } };
				while ( !stack.empty( ) )
				{
					auto [ x, y ] = stack.back( );
					stack.pop_back( );
					if ( !match( x, y ) ) continue;

					auto left = x, right = x;
					while ( left > 0 && match( left - 1, y ) ) --left;
					while ( right < k_n - 1 && match( right + 1, y ) ) ++right;
					for ( auto i = left; i <= right; ++i ) m_cov[ static_cast< std::size_t >( y ) * k_n + i ] = 255;
					area.add( left, y, right, y );

					for ( const auto ny : { y - 1, y + 1 } )
					{
						if ( ny < 0 || ny >= k_n ) continue;
						auto run{ false };
						for ( auto i = left; i <= right; ++i )
						{
							const auto ok = match( i, ny );
							if ( ok && !run ) stack.emplace_back( i, ny );
							run = ok;
						}
					}
				}

				if ( area.empty( ) ) return;
				for ( auto y = area.y0; y <= area.y1; ++y )
				{
					for ( auto x = area.x0; x <= area.x1; ++x )
					{
						if ( !m_cov[ static_cast< std::size_t >( y ) * k_n + x ] ) continue;
						const auto index = ( static_cast< std::size_t >( y ) * k_n + x ) * 4;
						over( m_layer.rgba.data( ) + index, m_base.data( ) + index, g_color, g_opacity );
					}
				}

				this->touch( );
				this->push_step( { area, pack( m_base, area ), pack( m_layer.rgba, area ) } );
			}

			// ── partes da tela ────────────────────────────────────────────────
			void poll_background( )
			{
				if ( m_bg_state != 1 ) return;
				m_bg_state = features::changer::paintkit_colors::pattern_pixels( m_args.kit, k_n, m_bg );
				if ( m_bg_state == 2 ) this->touch( );
			}

			void shortcuts( const xui::input_state& input )
			{
				if ( m_blocked ) return;
				for ( const auto vk : input.key_presses( ) )
				{
					if ( input.ctrl_held( ) )
					{
						if ( vk == 'Z' ) { if ( input.shift_held( ) ) this->redo( ); else this->undo( ); }
						else if ( vk == 'Y' ) this->redo( );
						continue;
					}

					switch ( vk )
					{
					case 'B': g_tool = tool::brush; break;
					case 'E': g_tool = tool::eraser; break;
					case 'G': g_tool = tool::fill; break;
					case 'I': g_tool = tool::pick; break;
					case 'M': g_tool = tool::move; break;
					case VK_OEM_4: g_size = std::max( 1.0f, std::floor( g_size * 0.8f ) ); break;
					case VK_OEM_6: g_size = std::min( 128.0f, std::ceil( g_size * 1.25f + 0.5f ) ); break;
					default: break;
					}
				}
			}

			// botao do cabecalho; kind 0 chip, 1 perigo, 2 acao principal. Devolve o clique.
			bool button( const char* id, const xui::rect& r, std::string_view text, int kind, bool enabled = true )
			{
				auto& dl = xdraw::get( xdraw::layer::top );
				const auto hovered = enabled && hot( r );
				const auto hv = xui::anim::lerp( xui::fnv1a( id ), hovered ? 1.0f : 0.0f, 16.0f );
				const auto dim = enabled ? 1.0f : 0.4f;

				auto bg = xdraw::color{ 255, 255, 255, island::a8( 26.0f + 18.0f * hv, dim ) };
				auto ink = xdraw::color{ 255, 255, 255, island::a8( 240.0f, dim ) };
				if ( kind == 1 )
				{
					bg = xdraw::color{ 240, 100, 125, island::a8( 41.0f + 40.0f * hv, dim ) };
					ink = xdraw::color{ 247, 168, 182, island::a8( 255.0f, dim ) };
				}
				else if ( kind == 2 )
				{
					bg = xui::lerp( xdraw::color{ 110, 102, 232, 255 }, xdraw::color{ 140, 133, 245, 255 }, hv ).alpha( island::a8( 255.0f, dim ) );
				}

				dl.rect_filled( r.x, r.y, r.w, r.h, bg, xdraw::corner_radius{ 10.0f } );
				if ( !text.empty( ) )
				{
					auto* f = kind == 2 ? island::font_bold( ) : island::font_regular( );
					const auto [ tw, th ] = xdraw::measure_text( text, f );
					dl.text( std::floor( r.x + ( r.w - tw ) * 0.5f ), std::floor( r.y + ( r.h - th ) * 0.5f ), text, ink, f );
				}
				return hovered && m_input->mouse_clicked;
			}

			// seta curva de desfazer (espelhada = refazer)
			static void arrow_icon( const xui::rect& r, bool mirrored, xdraw::color col )
			{
				auto& dl = xdraw::get( xdraw::layer::top );
				const auto cx = r.center_x( ), cy = r.center_y( ) + 1.5f;
				const auto dir = mirrored ? -1.0f : 1.0f;
				float pts[ 14 ]{};
				for ( auto k = 0; k < 7; ++k )
				{
					const auto a = 3.14159265f * ( 1.0f + static_cast< float >( k ) / 6.0f * 0.85f );
					pts[ k * 2 ] = cx + dir * std::cos( a ) * 5.5f;
					pts[ k * 2 + 1 ] = cy + std::sin( a ) * 5.5f;
				}
				dl.polyline( pts, col, false, 1.5f );
				const auto hx = pts[ 0 ], hy = pts[ 1 ];
				dl.line( hx, hy, hx - dir * 0.5f, hy - 4.5f, col, 1.5f );
				dl.line( hx, hy, hx + dir * 4.0f, hy - 1.0f, col, 1.5f );
			}

			void draw_header( const xui::rect& r )
			{
				auto* const bold = island::font_bold( );
				auto* const regular = island::font_regular( );
				const auto by = r.y + 2.0f;

				if ( this->button( "paint_back", xui::rect{ r.x, by, 62.0f, 30.0f }, "", 0 ) ) this->leave( );
				{
					auto& dl = xdraw::get( xdraw::layer::top );
					const auto ax = r.x + 13.0f, ay = by + 15.0f;
					dl.line( ax + 4.0f, ay - 4.5f, ax, ay, xdraw::color{ 255, 255, 255, 235 }, 1.5f );
					dl.line( ax, ay, ax + 4.0f, ay + 4.5f, xdraw::color{ 255, 255, 255, 235 }, 1.5f );
					label( r.x + 24.0f, by, 30.0f, "Back", xdraw::color{ 255, 255, 255, 240 }, regular );
				}

				const auto title_x = r.x + 62.0f + 14.0f;
				const auto title_w = xdraw::measure_text( "Paint", bold ).first;
				label( title_x, r.y, r.h, "Paint", xdraw::color{ 255, 255, 255, 255 }, bold );

				// direita: Undo, Redo, Reset, Apply
				auto right = r.right( );
				const xui::rect apply_r{ right - 70.0f, by, 70.0f, 30.0f };
				right = apply_r.x - 8.0f;
				const xui::rect reset_r{ right - 62.0f, by, 62.0f, 30.0f };
				right = reset_r.x - 8.0f;
				const xui::rect redo_r{ right - 30.0f, by, 30.0f, 30.0f };
				right = redo_r.x - 8.0f;
				const xui::rect undo_r{ right - 30.0f, by, 30.0f, 30.0f };

				const auto sub_x = title_x + title_w + 8.0f;
				const auto sub = xui::truncate( m_args.title, undo_r.x - 12.0f - sub_x );
				label( sub_x, r.y + 1.0f, r.h, sub, xdraw::color{ 180, 180, 194, 255 }, regular );

				if ( this->button( "paint_undo", undo_r, "", 0, !m_undo.empty( ) ) ) this->undo( );
				arrow_icon( undo_r, false, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( m_undo.empty( ) ? 90 : 240 ) } );
				if ( this->button( "paint_redo", redo_r, "", 0, !m_redo.empty( ) ) ) this->redo( );
				arrow_icon( redo_r, true, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( m_redo.empty( ) ? 90 : 240 ) } );
				if ( this->button( "paint_reset", reset_r, "Reset", 1 ) ) this->reset( );
				if ( this->button( "paint_apply", apply_r, "Apply", 2 ) ) this->apply( );
			}

			static void tool_icon( tool which, float cx, float cy, xdraw::color col )
			{
				auto& dl = xdraw::get( xdraw::layer::top );
				switch ( which )
				{
				case tool::move:
					dl.line( cx - 7.0f, cy, cx + 7.0f, cy, col, 1.5f );
					dl.line( cx, cy - 7.0f, cx, cy + 7.0f, col, 1.5f );
					for ( const auto s : { -1.0f, 1.0f } )
					{
						dl.line( cx + s * 7.0f, cy, cx + s * 4.5f, cy - 2.5f, col, 1.5f );
						dl.line( cx + s * 7.0f, cy, cx + s * 4.5f, cy + 2.5f, col, 1.5f );
						dl.line( cx, cy + s * 7.0f, cx - 2.5f, cy + s * 4.5f, col, 1.5f );
						dl.line( cx, cy + s * 7.0f, cx + 2.5f, cy + s * 4.5f, col, 1.5f );
					}
					break;
				case tool::brush:
					dl.line( cx + 6.5f, cy - 6.5f, cx - 1.0f, cy + 1.0f, col, 2.2f );
					dl.circle_filled( cx - 3.5f, cy + 3.5f, 3.2f, col );
					dl.line( cx - 5.5f, cy + 5.5f, cx - 7.0f, cy + 7.0f, col, 1.5f );
					break;
				case tool::eraser:
				{
					const float body[ 8 ]{ cx - 1.0f, cy - 7.0f, cx + 7.0f, cy + 1.0f, cx + 1.5f, cy + 6.5f, cx - 6.5f, cy - 1.5f };
					dl.polyline( body, col, true, 1.5f );
					dl.line( cx - 3.5f, cy - 4.5f, cx + 4.5f, cy + 3.5f, col, 1.5f );
					dl.line( cx - 7.0f, cy + 7.0f, cx + 7.0f, cy + 7.0f, col, 1.5f );
					break;
				}
				case tool::fill:
				{
					const float body[ 8 ]{ cx - 1.5f, cy - 6.5f, cx + 5.0f, cy, cx - 1.5f, cy + 6.5f, cx - 8.0f, cy };
					dl.polyline( body, col, true, 1.5f );
					dl.line( cx - 8.0f, cy, cx + 5.0f, cy, col, 1.5f );
					dl.circle_filled( cx + 7.0f, cy + 4.5f, 1.8f, col );
					break;
				}
				case tool::pick:
					dl.line( cx - 6.5f, cy + 6.5f, cx + 1.5f, cy - 1.5f, col, 1.8f );
					dl.line( cx - 0.5f, cy - 3.5f, cx + 3.5f, cy + 0.5f, col, 1.8f );
					dl.circle_filled( cx + 4.5f, cy - 4.5f, 3.0f, col );
					break;
				}
			}

			// barra de valor (Size / Opacity): preenchimento + rotulo + valor
			void bar( int index, const xui::rect& r, std::string_view name, std::string_view value, float& t )
			{
				auto& dl = xdraw::get( xdraw::layer::top );
				auto* const f = g_fonts.menu_heading;
				if ( m_active_bar == index )
				{
					if ( !m_input->mouse_down ) m_active_bar = -1;
					else
					{
						t = std::clamp( ( m_input->mouse_x - r.x ) / std::max( r.w, 1.0f ), 0.0f, 1.0f );
						m_mouse_free = false;
					}
				}
				else if ( m_active_bar < 0 && !m_stroking && this->clicked( r ) )
				{
					m_active_bar = index;
					t = std::clamp( ( m_input->mouse_x - r.x ) / std::max( r.w, 1.0f ), 0.0f, 1.0f );
					m_mouse_free = false;
				}

				dl.rect_filled( r.x, r.y, r.w, r.h, xdraw::color{ 255, 255, 255, 20 }, xdraw::corner_radius{ 8.0f } );
				const auto fill_w = std::max( 0.0f, r.w * t );
				if ( fill_w >= 2.0f )
				{
					dl.push_clip( r.x, r.y, fill_w, r.h );
					dl.rect_filled( r.x, r.y, r.w, r.h, xdraw::color{ 110, 102, 232, 178 }, xdraw::corner_radius{ 8.0f } );
					dl.pop_clip( );
				}
				label( r.x + 9.0f, r.y, r.h, name, xdraw::color{ 255, 255, 255, 240 }, f );
				label_right( r.right( ) - 9.0f, r.y, r.h, value, xdraw::color{ 255, 255, 255, 240 }, f );
			}

			void draw_aside( const xui::rect& r )
			{
				auto& dl = xdraw::get( xdraw::layer::top );
				auto* const tiny = g_fonts.menu_heading;
				auto* const regular = island::font_regular( );
				const xdraw::color dim{ 180, 180, 194, 255 }, soft{ 212, 212, 222, 255 };
				constexpr auto k_pad{ 10.0f };
				const auto inner_x = r.x + k_pad, inner_w = r.w - k_pad * 2.0f;
				auto y = r.y;

				const auto section = [ & ]( float h )
				{
					dl.rect_filled( r.x, y, r.w, h, xdraw::color{ 255, 255, 255, 14 }, xdraw::corner_radius{ 12.0f } );
				};

				// ── Tools ─────────────────────────────────────────────────────
				section( 76.0f );
				label( inner_x, y + k_pad, 14.0f, "Tools", dim, tiny );
				{
					static constexpr const char* k_ids[ 5 ]{ "paint_tool_move", "paint_tool_brush", "paint_tool_eraser", "paint_tool_fill", "paint_tool_pick" };
					static constexpr const char* k_tips[ 5 ]{ "Move the view (M)", "Brush (B)", "Eraser (E)", "Fill (G)", "Pick color (I)" };
					const auto bw = ( inner_w - 6.0f * 4.0f ) / 5.0f;
					for ( auto i = 0; i < 5; ++i )
					{
						const xui::rect b{ inner_x + static_cast< float >( i ) * ( bw + 6.0f ), y + k_pad + 22.0f, bw, 34.0f };
						const auto on = static_cast< int >( g_tool ) == i;
						const auto hovered = hot( b );
						const auto hv = xui::anim::lerp( xui::fnv1a( k_ids[ i ] ), hovered ? 1.0f : 0.0f, 16.0f );
						dl.rect_filled( b.x, b.y, b.w, b.h, on ? xdraw::color{ 167, 162, 250, 255 } : xdraw::color{ 255, 255, 255, island::a8( 20.0f + 18.0f * hv ) },
							xdraw::corner_radius{ 10.0f } );
						tool_icon( static_cast< tool >( i ), b.center_x( ), b.center_y( ), on ? xdraw::color{ 20, 18, 31, 255 } : soft );
						if ( hovered && m_input->mouse_clicked ) g_tool = static_cast< tool >( i );
						if ( hovered ) island::tooltip( b, k_tips[ i ], hv, true );
					}
				}
				y += 76.0f + 10.0f;

				// ── Brush ─────────────────────────────────────────────────────
				section( 202.0f );
				label( inner_x, y + k_pad, 14.0f, "Brush", dim, tiny );
				auto row_y = y + k_pad + 22.0f;

				// cor: o quadrado E o xui::color_picker (abre o seletor), com o hex ao lado
				{
					label( inner_x, row_y, 28.0f, "Color", soft, regular );
					const xui::rect chip{ inner_x + inner_w - 96.0f, row_y, 96.0f, 28.0f };
					dl.rect_filled( chip.x, chip.y, chip.w, chip.h, xdraw::color{ 255, 255, 255, 26 }, xdraw::corner_radius{ 9.0f } );
					const auto* win = xui::layout::current_window( );
					xui::push_style_var( xui::style_var::swatch_w, 20.0f );
					xui::push_style_var( xui::style_var::swatch_h, 20.0f );
					xui::push_style_var( xui::style_var::color_swatch_rounding, 6.0f );
					xui::layout::set_cursor( chip.x + 5.0f - win->bounds.x, chip.y + 4.0f - win->bounds.y );
					xui::color_picker( "##paint_brush_color", g_color, 0.0f, false );
					xui::pop_style_var( 3 );
					g_color.a = 255;
					char hex[ 12 ]{};
					std::snprintf( hex, sizeof( hex ), "#%02X%02X%02X", g_color.r, g_color.g, g_color.b );
					label( chip.x + 33.0f, chip.y, chip.h, hex, xdraw::color{ 255, 255, 255, 240 }, tiny );
				}
				row_y += 28.0f + 8.0f;

				// cores do proprio skin: um clique vira a cor do pincel
				{
					label( inner_x, row_y, 24.0f, "Skin colors", soft, regular );
					const auto l = features::changer::paintkit_colors::layout_for( m_args.def, m_args.kit );
					auto x = inner_x + inner_w;
					auto shown{ 0 };
					for ( auto i = l.count - 1; i >= 0 && shown < 6; --i )
					{
						const auto packed = l.defaults[ i ];
						if ( ( packed & 0xFFFFFFu ) == 0xFFFFFEu ) continue; // "desconhecida"
						const xdraw::color col{ static_cast< std::uint8_t >( packed & 0xFF ), static_cast< std::uint8_t >( ( packed >> 8 ) & 0xFF ),
							static_cast< std::uint8_t >( ( packed >> 16 ) & 0xFF ), 255 };
						x -= 20.0f;
						const xui::rect sw{ x, row_y + 2.0f, 20.0f, 20.0f };
						dl.rect_filled( sw.x, sw.y, sw.w, sw.h, col, xdraw::corner_radius{ 6.0f } );
						if ( hot( sw ) )
						{
							dl.rect( sw.x - 1.0f, sw.y - 1.0f, sw.w + 2.0f, sw.h + 2.0f, xdraw::color{ 255, 255, 255, 220 }, xdraw::corner_radius{ 7.0f }, 1.5f );
							if ( m_input->mouse_clicked ) g_color = col;
						}
						x -= 6.0f;
						++shown;
					}
					if ( !shown ) label_right( inner_x + inner_w, row_y, 24.0f, l.pending ? "reading..." : "-", dim, tiny );
				}
				row_y += 24.0f + 8.0f;

				// forma do pincel
				{
					label( inner_x, row_y, 28.0f, "Shape", soft, regular );
					const xui::rect track{ inner_x + 62.0f, row_y, inner_w - 62.0f, 28.0f };
					dl.rect_filled( track.x, track.y, track.w, track.h, xdraw::color{ 255, 255, 255, 15 }, xdraw::corner_radius{ 9.0f } );
					static constexpr const char* k_names[ 2 ]{ "Round", "Square" };
					const auto bw = ( track.w - 6.0f ) * 0.5f;
					for ( auto i = 0; i < 2; ++i )
					{
						const xui::rect b{ track.x + 2.0f + static_cast< float >( i ) * ( bw + 2.0f ), track.y + 2.0f, bw, 24.0f };
						const auto on = g_square == ( i == 1 );
						if ( on ) dl.rect_filled( b.x, b.y, b.w, b.h, xdraw::color{ 255, 255, 255, 43 }, xdraw::corner_radius{ 7.0f } );
						auto* const f = on ? island::font_bold( ) : regular;
						const auto [ tw, th ] = xdraw::measure_text( k_names[ i ], f );
						dl.text( std::floor( b.x + ( b.w - tw ) * 0.5f ), std::floor( b.y + ( b.h - th ) * 0.5f ), k_names[ i ],
							on ? xdraw::color{ 255, 255, 255, 255 } : xdraw::color{ 198, 198, 210, 255 }, f );
						if ( this->clicked( b ) ) g_square = i == 1;
					}
				}
				row_y += 28.0f + 8.0f;

				{
					char text[ 16 ]{};
					std::snprintf( text, sizeof( text ), "%d px", static_cast< int >( g_size + 0.5f ) );
					auto t = ( g_size - 1.0f ) / 127.0f;
					this->bar( 0, xui::rect{ inner_x, row_y, inner_w, 24.0f }, "Size", text, t );
					g_size = std::clamp( std::floor( 1.0f + t * 127.0f + 0.5f ), 1.0f, 128.0f );
				}
				row_y += 24.0f + 8.0f;
				{
					char text[ 16 ]{};
					std::snprintf( text, sizeof( text ), "%d%%", static_cast< int >( g_opacity * 100.0f + 0.5f ) );
					auto t = ( g_opacity - 0.05f ) / 0.95f;
					this->bar( 1, xui::rect{ inner_x, row_y, inner_w, 24.0f }, "Opacity", text, t );
					g_opacity = std::clamp( 0.05f + t * 0.95f, 0.05f, 1.0f );
				}
				y += 202.0f + 10.0f;

				// ── View ──────────────────────────────────────────────────────
				const auto rest = r.bottom( ) - y;
				if ( rest < 96.0f ) return;
				section( rest );
				label( inner_x, y + k_pad, 14.0f, "View", dim, tiny );
				label( inner_x, y + k_pad + 22.0f, 18.0f, "Right drag turns the weapon.", soft, tiny );
				label( inner_x, y + k_pad + 40.0f, 18.0f, "The paint shows on the weapon", soft, tiny );
				label( inner_x, y + k_pad + 58.0f, 18.0f, "a moment after each stroke.", soft, tiny );
				if ( this->button( "paint_view_reset", xui::rect{ inner_x, r.bottom( ) - k_pad - 28.0f, inner_w, 28.0f }, "Reset view", 0 ) )
				{
					m_zoom = 1.0f;
					m_fx = m_fy = 0.5f;
					auto& rx = m_args.rot_x ? *m_args.rot_x : m_rot_x;
					auto& ry = m_args.rot_y ? *m_args.rot_y : m_rot_y;
					rx = ry = 0.0f;
					features::preview::set_rotation( 0.0f, 0.0f );
				}
			}

			[[nodiscard]] shot live_frame( )
			{
#ifdef AMPHS_PREVIEW
				scan::surface s{};
				if ( !scan::get( s ) ) return {};
				if ( m_fake_dirty || !m_fake_srv || m_fake_w != s.w || m_fake_h != s.h )
				{
					m_fake_dirty = false;
					m_fake_w = s.w;
					m_fake_h = s.h;
					m_fake_rgba.assign( static_cast< std::size_t >( s.w ) * s.h * 4, 0 );
					for ( std::size_t i = 0; i < static_cast< std::size_t >( s.w ) * s.h; ++i )
					{
						if ( s.u[ i ] == scan::k_none ) continue;
						const auto tx = std::min( k_n - 1, static_cast< int >( static_cast< float >( s.u[ i ] ) * k_map_to_texel ) );
						const auto ty = std::min( k_n - 1, static_cast< int >( static_cast< float >( s.v[ i ] ) * k_map_to_texel ) );
						this->composite( tx, ty, m_fake_rgba.data( ) + i * 4 );
						m_fake_rgba[ i * 4 + 3 ] = 255;
					}
					if ( m_fake_srv ) m_retired.push_back( std::move( m_fake_srv ) );
					m_fake_srv = xdraw::create_srv_from_rgba( m_fake_rgba.data( ), s.w, s.h );
				}
				return { m_fake_srv.Get( ), static_cast< float >( m_fake_w ), static_cast< float >( m_fake_h ) };
#else
				const auto frame = features::preview::get_frame( );
				if ( !frame.valid || !frame.texture ) return {};
				return { frame.texture, static_cast< float >( frame.width ), static_cast< float >( frame.height ) };
#endif
			}

			void draw_view( const xui::rect& view )
			{
				auto& dl = xdraw::get( xdraw::layer::top );
				auto* const tiny = g_fonts.menu_heading;
				const auto& in = *m_input;
				dl.rect_filled( view.x, view.y, view.w, view.h, xdraw::color{ 0, 0, 0, 102 }, xdraw::corner_radius{ 14.0f } );

				auto& rx = m_args.rot_x ? *m_args.rot_x : m_rot_x;
				auto& ry = m_args.rot_y ? *m_args.rot_y : m_rot_y;

#ifdef AMPHS_PREVIEW
				// sem jogo o mapa de teste ja nasce pronto: pede antes de montar a imagem
				if ( !m_view_key ) m_view_key = 1;
				scan::tick( true, m_view_key );
#endif
				const auto now_shot = this->live_frame( );
				const auto has_frame = now_shot.texture && now_shot.w >= 8.0f && now_shot.h >= 8.0f;

				// A vista (rotacao + tamanho) identifica o mapa. So muda com o mouse solto:
				// ler no meio do giro seria ler uma arma em movimento.
#ifndef AMPHS_PREVIEW
				if ( has_frame && !m_rotating )
				{
					auto key = 0x9E3779B97F4A7C15ull ^ ( static_cast< std::uint64_t >( static_cast< std::uint16_t >( m_args.def ) ) << 40 )
						^ static_cast< std::uint64_t >( static_cast< std::uint32_t >( m_args.kit ) );
					for ( const auto part : { static_cast< std::int64_t >( std::lround( rx * 50.0f ) ), static_cast< std::int64_t >( std::lround( ry * 50.0f ) ),
						static_cast< std::int64_t >( now_shot.w ), static_cast< std::int64_t >( now_shot.h ) } )
					{
						key = ( key ^ static_cast< std::uint64_t >( part ) ) * 0x100000001B3ull;
					}
					if ( !key ) key = 1;
					if ( key != m_view_key )
					{
						m_view_key = key;
						// a arma vai sair com listras por meio segundo: a tela fica numa copia parada
						if ( m_frozen ) m_retired.push_back( std::move( m_frozen ) );
						m_frozen.Attach( features::preview::snapshot_frame( ) );
					}
				}
				scan::tick( true, m_view_key );
#endif

				const auto st = scan::current( );
				scan::surface surf{};
				const auto mapped = st == scan::state::ready && scan::get( surf ) && surf.w > 0 && surf.h > 0;

				if ( st == scan::state::scanning ) m_frozen_hold = 8;
				else if ( m_frozen_hold > 0 ) --m_frozen_hold;
				auto* texture = now_shot.texture;
				if ( m_frozen && ( st == scan::state::scanning || m_frozen_hold > 0 ) ) texture = m_frozen.Get( );
				else if ( m_frozen ) m_retired.push_back( std::move( m_frozen ) );

				// chip do zoom (canto de baixo): fica fora da area de pintura
				char zoom[ 16 ]{};
				std::snprintf( zoom, sizeof( zoom ), "%d%%", static_cast< int >( m_zoom * 100.0f + 0.5f ) );
				const auto zw = xdraw::measure_text( zoom, tiny ).first + 18.0f;
				const xui::rect zr{ view.right( ) - 10.0f - zw, view.bottom( ) - 8.0f - 24.0f, zw, 24.0f };
				const auto inside = !m_blocked && m_mouse_free && m_active_bar < 0 && in.in_rect( view ) && !in.in_rect( zr );

				if ( has_frame )
				{
					// frame inteiro cabendo na vista com zoom 1
					const auto aspect = now_shot.w / now_shot.h;
					auto bw = view.w - 24.0f, bh = bw / aspect;
					if ( bh > view.h - 24.0f ) { bh = view.h - 24.0f; bw = bh * aspect; }

					auto dw = bw * m_zoom, dh = bh * m_zoom;
					auto ox = view.center_x( ) - m_fx * dw, oy = view.center_y( ) - m_fy * dh;

					// roda: zoom em torno do cursor
					if ( inside && in.scroll_delta != 0.0f && !m_stroking )
					{
						const auto ax = ( in.mouse_x - ox ) / dw, ay = ( in.mouse_y - oy ) / dh;
						m_zoom = std::clamp( m_zoom * std::pow( 1.2f, in.scroll_delta ), 1.0f, 10.0f );
						dw = bw * m_zoom;
						dh = bh * m_zoom;
						m_fx = ax - ( in.mouse_x - view.center_x( ) ) / dw;
						m_fy = ay - ( in.mouse_y - view.center_y( ) ) / dh;
					}

					// botao direito: gira a arma (a mesma rotacao do preview do menu)
					if ( !m_rotating && inside && !m_stroking && in.rmb_clicked ) m_rotating = true;
					if ( m_rotating )
					{
						if ( !in.rmb_down ) m_rotating = false;
						else if ( in.mouse_delta_x( ) != 0.0f || in.mouse_delta_y( ) != 0.0f )
						{
							rx += in.mouse_delta_x( ) * 0.55f;
							ry -= in.mouse_delta_y( ) * 0.45f;
							features::preview::set_rotation( rx, ry );
						}
					}

					// ferramenta Move: arrasta a vista
					if ( !m_panning && inside && !m_stroking && g_tool == tool::move && in.mouse_clicked ) m_panning = true;
					if ( m_panning )
					{
						if ( !in.mouse_down ) m_panning = false;
						else
						{
							m_fx -= in.mouse_delta_x( ) / dw;
							m_fy -= in.mouse_delta_y( ) / dh;
						}
					}
					m_fx = std::clamp( m_fx, 0.0f, 1.0f );
					m_fy = std::clamp( m_fy, 0.0f, 1.0f );
					ox = view.center_x( ) - m_fx * dw;
					oy = view.center_y( ) - m_fy * dh;

					// mouse em fracao do frame e em pixel do mapa
					const auto nx = ( in.mouse_x - ox ) / dw, ny = ( in.mouse_y - oy ) / dh;
					const auto can_paint = mapped && !m_rotating;
					const auto mx = mapped ? nx * static_cast< float >( surf.w ) : 0.0f, my = mapped ? ny * static_cast< float >( surf.h ) : 0.0f;
					// o tamanho do pincel e em pixel de TELA: vira raio em pixel do mapa
					const auto radius = mapped ? std::max( 0.5f, g_size * 0.5f * static_cast< float >( surf.w ) / dw ) : 1.0f;

					if ( m_stroking )
					{
						if ( in.mouse_down && can_paint ) this->stroke_to( surf, mx, my, radius, nx, ny );
						else this->stroke_end( );
					}
					else if ( inside && !m_panning && !m_rotating && in.mouse_clicked && g_tool != tool::move )
					{
						if ( !can_paint )
						{
							this->say( st == scan::state::failed ? std::string{ scan::error( ) } : std::string{ "Reading the weapon surface..." } );
						}
						else if ( g_tool == tool::brush || g_tool == tool::eraser )
						{
							this->stroke_begin( surf, mx, my, radius, nx, ny, g_size / dw );
						}
						else
						{
							const auto ix = static_cast< int >( mx ), iy = static_cast< int >( my );
							const auto index = static_cast< std::size_t >( std::clamp( iy, 0, surf.h - 1 ) ) * surf.w + static_cast< std::size_t >( std::clamp( ix, 0, surf.w - 1 ) );
							if ( ix >= 0 && iy >= 0 && ix < surf.w && iy < surf.h && surf.u[ index ] != scan::k_none )
							{
								const auto tx = std::min( k_n - 1, static_cast< int >( static_cast< float >( surf.u[ index ] ) * k_map_to_texel ) );
								const auto ty = std::min( k_n - 1, static_cast< int >( static_cast< float >( surf.v[ index ] ) * k_map_to_texel ) );
								if ( g_tool == tool::fill ) this->fill( tx, ty );
								else
								{
									std::uint8_t c[ 3 ]{};
									this->composite( tx, ty, c );
									g_color = xdraw::color{ c[ 0 ], c[ 1 ], c[ 2 ], 255 };
									g_tool = tool::brush;
								}
							}
						}
					}

					dl.push_clip( view.x + 1.0f, view.y + 1.0f, view.w - 2.0f, view.h - 2.0f );
					if ( texture ) dl.image( ox, oy, dw, dh, texture );

					// tracos ainda nao refletidos na arma
					for ( const auto& t : m_trails )
					{
						const auto count = t.points.size( ) / 2;
						const auto width = std::max( 1.5f, t.width * dw );
						if ( count == 1 )
						{
							dl.circle_filled( ox + t.points[ 0 ] * dw, oy + t.points[ 1 ] * dh, width * 0.5f, t.color );
							continue;
						}
						std::vector<float> pts( t.points.size( ) );
						for ( std::size_t k = 0; k < count; ++k )
						{
							pts[ k * 2 ] = ox + t.points[ k * 2 ] * dw;
							pts[ k * 2 + 1 ] = oy + t.points[ k * 2 + 1 ] * dh;
						}
						dl.polyline( pts, t.color, false, width );
						dl.circle_filled( pts[ 0 ], pts[ 1 ], width * 0.5f, t.color );
						dl.circle_filled( pts[ pts.size( ) - 2 ], pts[ pts.size( ) - 1 ], width * 0.5f, t.color );
					}

					// cursor do pincel no tamanho real
					if ( inside && !m_panning && !m_rotating && ( g_tool == tool::brush || g_tool == tool::eraser ) )
					{
						const auto r = std::max( g_size * 0.5f, 1.5f );
						if ( g_square )
						{
							dl.rect( in.mouse_x - r, in.mouse_y - r, r * 2.0f, r * 2.0f, xdraw::color{ 0, 0, 0, 170 }, 2.5f );
							dl.rect( in.mouse_x - r, in.mouse_y - r, r * 2.0f, r * 2.0f, xdraw::color{ 255, 255, 255, 235 }, 1.0f );
						}
						else
						{
							dl.circle( in.mouse_x, in.mouse_y, r, xdraw::color{ 0, 0, 0, 170 }, 2.5f );
							dl.circle( in.mouse_x, in.mouse_y, r, xdraw::color{ 255, 255, 255, 235 }, 1.0f );
						}
					}
					dl.pop_clip( );
				}
				else if ( m_stroking )
				{
					this->stroke_end( );
				}

				// estado no canto, dica embaixo, zoom
				const auto now = std::chrono::steady_clock::now( );
				char reading[ 48 ]{};
				std::snprintf( reading, sizeof( reading ), "Reading the weapon surface... %d%%", static_cast< int >( scan::progress( ) * 100.0f ) );
				const char* state = !has_frame ? "Waiting for the 3D preview..."
					: st == scan::state::preparing ? "Preparing the 3D reader..."
					: st == scan::state::scanning ? reading
					: st == scan::state::failed ? scan::error( )
					: ( m_apply_pending || m_trails_waiting ) ? "Updating the weapon..." : "";
				const std::string_view shown = ( !m_status.empty( ) && now < m_status_until ) ? std::string_view{ m_status } : std::string_view{ state };
				if ( !shown.empty( ) )
				{
					const auto tw = xdraw::measure_text( shown, tiny ).first;
					dl.rect_filled( view.right( ) - 8.0f - tw - 18.0f, view.y + 8.0f, tw + 18.0f, 24.0f, xdraw::color{ 10, 10, 14, 170 }, xdraw::corner_radius{ 8.0f } );
					label_right( view.right( ) - 17.0f, view.y + 8.0f, 24.0f, shown, xdraw::color{ 127, 214, 210, 255 }, tiny );
				}

				{
					// pilula escura atras da dica: ela fica por cima da imagem
					const auto hint = xui::truncate( "Drag: paint  -  Right drag: rotate  -  Wheel: zoom  -  Ctrl+Z: undo", view.w - 110.0f );
					const auto hw = xdraw::measure_text( hint, tiny ).first;
					dl.rect_filled( view.x + 8.0f, view.bottom( ) - 8.0f - 24.0f, hw + 18.0f, 24.0f, xdraw::color{ 10, 10, 14, 170 }, xdraw::corner_radius{ 8.0f } );
					label( view.x + 17.0f, view.bottom( ) - 8.0f - 24.0f, 24.0f, hint, xdraw::color{ 200, 200, 212, 255 }, tiny );
				}

				dl.rect_filled( zr.x, zr.y, zr.w, zr.h, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( hot( zr ) ? 44 : 26 ) }, xdraw::corner_radius{ 8.0f } );
				label( zr.x + 9.0f, zr.y, zr.h, zoom, xdraw::color{ 255, 255, 255, 240 }, tiny );
				if ( this->clicked( zr ) )
				{
					m_zoom = 1.0f;
					m_fx = m_fy = 0.5f;
				}
			}
		};

		inline constexpr std::uintptr_t k_overlay_id{ 0x70616E745F656401ull };

	} // namespace detail

	[[nodiscard]] inline bool is_open( )
	{
		return xui::overlays::is_open( detail::k_overlay_id );
	}

	inline void open( open_args args )
	{
		if ( is_open( ) || args.def <= 0 || args.kit <= 0 ) return;
		xui::overlays::add( std::make_unique<detail::editor>( detail::k_overlay_id, std::move( args ) ) );
	}

} // namespace rendering::paint_editor
