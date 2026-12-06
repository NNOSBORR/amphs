#include <pch/pch.hpp>
#include <core/player_vote.hpp>
#include <core/player_reputation.hpp>
#include <core/features/misc/region_changer.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/settings.hpp>
#include <utilities/security/security.hpp>
#include <utilities/steam/steam.hpp>
#include <utilities/session/session.hpp>
#include <utilities/session/subscription_label.hpp>
#include <external/config.hpp>
#include <core/systems/systems.hpp>
#include <core/resources/weapons/weapon_icons.hpp>
#include <core/features/features.hpp>

#include <core/rendering/rendering.hpp>
#include "chams_material_picker.hpp"
#include "shader_sky_picker.hpp"
#include <external/xdraw/xui/capsule_motion.hpp>
#include <external/xdraw/xui/liquid_motion.hpp>
#include "menu_theme.hpp"

namespace rendering {
	// Island (2026-11-10): menu SEM janela. m_x/m_y/m_w/m_h e so um retangulo
	// de layout invisivel (posicao, escala, hit-test): no topo a ilha de
	// navegacao, logo abaixo a sub-barra de pilulas com as sub-abas, e no resto
	// os cards flutuando soltos sobre o jogo (cada um com o proprio vidro).
	static constexpr float k_island_h = 54.0f;
	static constexpr float k_island_gap = 12.0f;    // ilha -> sub-barra
	static constexpr float k_subbar_h = 36.0f;
	static constexpr float k_body_gap = 16.0f;      // (sub-barra | ilha) -> corpo
	// calha da scrollbar que o begin_column reserva a direita de cada coluna: o
	// corpo passa isso da borda pra o card da coluna direita alinhar com a ilha
	static constexpr float k_column_gutter = 14.0f;
	// telas que nao sao feitas de cards (Inventory, Lua, Configs, List,
	// Recorder) moram num painel de vidro unico com esta margem interna
	static constexpr float k_panel_pad = 14.0f;
	static constexpr float k_panel_rounding = 22.0f;

	void glass_panel( xdraw::draw_list& dl, const xui::rect& r, float rounding, bool shadow )
	{
		if ( r.w <= 0.0f || r.h <= 0.0f )
		{
			return;
		}

		const auto& st = xui::ctx( ).style;
		// forca da sombra = "Shadow" do popup da conta (style.card_shadow)
		const auto shadow_k = std::clamp( st.card_shadow, 0.0f, 3.0f );
		if ( shadow && shadow_k > 0.01f )
		{
			for ( int i = 1; i <= 6; ++i )
			{
				const auto g = static_cast< float >( i ) * 4.0f;
				const auto a = std::min( 255.0f, ( 21.0f - static_cast< float >( i ) * 3.0f ) * shadow_k );
				dl.rect_filled( r.x - g, r.y - g + 8.0f, r.w + g * 2.0f, r.h + g * 2.0f,
					xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( a ) }, xdraw::corner_radius{ rounding + g } );
			}
		}
		dl.rect_filled_blurred( r.x, r.y, r.w, r.h, xdraw::corner_radius{ rounding } );
		dl.rect_filled( r.x, r.y, r.w, r.h, st.card_glass_bg, xdraw::corner_radius{ rounding } );
		dl.rect( r.x, r.y, r.w, r.h, st.card_glass_border, xdraw::corner_radius{ rounding }, 1.0f );
	}

	namespace detail {


		static constexpr xdraw::color k_chroma_r{ 255, 48, 82, 255 };
		static constexpr xdraw::color k_chroma_c{ 38, 188, 255, 255 };

		static void chroma_outline( xdraw::draw_list& dl, float x, float y, float w, float h, float rounding, float ox, std::uint8_t a, float thickness )
		{
			if ( a == 0 )
			{
				return;
			}

			const float oy = ox * 0.35f;
			dl.rect( x - ox, y - oy, w, h, k_chroma_r.alpha( a ), xdraw::corner_radius{ rounding }, thickness );
			dl.rect( x + ox, y + oy, w, h, k_chroma_c.alpha( a ), xdraw::corner_radius{ rounding }, thickness );
		}

		static void chroma_text( xdraw::draw_list& dl, float x, float y, const char* str, std::uint8_t a )
		{
			if ( a == 0 || !str )
			{
				return;
			}

			dl.text( x - 0.8f, y, str, k_chroma_r.alpha( a ) );
			dl.text( x + 0.8f, y, str, k_chroma_c.alpha( a ) );
		}

		static float pill_u( int i, int salt )
		{
			auto h = static_cast< std::uint32_t >( i * 747796405u + salt * 2891336453u );
			h ^= h >> 16;
			h *= 0x7feb352du;
			h ^= h >> 15;
			return static_cast< float >( h & 0x00ffffffu ) * ( 1.0f / 16777215.0f );
		}

		enum class prop_kind : std::uint8_t { capsule, syringe, tablet, vial, molecule };

		struct fall_prop
		{
			float x{}, y{}, size{}, angle{}, spin{}, vy{}, phase{}, sway{};
			float depth{ 1.0f }; // 0 = longe (menor/lento/apagado), 1 = perto
			prop_kind kind{ prop_kind::capsule };
		};

		struct xform2
		{
			float cx{}, cy{}, c{ 1.0f }, s{}, scale{ 1.0f };

			void map( float x, float y, float& ox, float& oy ) const
			{
				ox = this->cx + ( x * this->c - y * this->s ) * this->scale;
				oy = this->cy + ( x * this->s + y * this->c ) * this->scale;
			}

			void line( xdraw::draw_list& dl, float x0, float y0, float x1, float y1, xdraw::color col, float th ) const
			{
				float ax{}, ay{}, bx{}, by{};
				this->map( x0, y0, ax, ay );
				this->map( x1, y1, bx, by );
				dl.line( ax, ay, bx, by, col, th );
			}

			void circle( xdraw::draw_list& dl, float x, float y, float r, xdraw::color col, float th ) const
			{
				float px{}, py{};
				this->map( x, y, px, py );
				dl.circle( px, py, r * this->scale, col, th, 0, true );
			}
		};

		static xform2 make_xf( float cx, float cy, float scale, float angle )
		{
			return xform2{ cx, cy, std::cos( angle ), std::sin( angle ), scale };
		}

		static void draw_one_pill( xdraw::draw_list& dl, float x, float y, float w, float h, std::uint8_t a );

		static void seed_prop( fall_prop& p, int i, float ww, float wh, bool from_top )
		{
			const auto roll = pill_u( i, 3 );
			if ( roll < 0.26f )
			{
				p.kind = prop_kind::capsule;
				p.size = 28.0f + pill_u( i, 4 ) * 18.0f;
			}
			else if ( roll < 0.54f )
			{
				p.kind = prop_kind::syringe;
				p.size = 38.0f + pill_u( i, 4 ) * 22.0f;
			}
			else if ( roll < 0.74f )
			{
				p.kind = prop_kind::tablet;
				p.size = 16.0f + pill_u( i, 4 ) * 10.0f;
			}
			else if ( roll < 0.90f )
			{
				p.kind = prop_kind::vial;
				p.size = 26.0f + pill_u( i, 4 ) * 14.0f;
			}
			else
			{
				p.kind = prop_kind::molecule;
				p.size = 34.0f + pill_u( i, 4 ) * 16.0f;
			}

			// parallax: cada prop vive numa camada de profundidade que dita
			// tamanho, velocidade e alpha — longe = menor, mais lento, mais fraco
			p.depth = 0.35f + pill_u( i, 12 ) * 0.65f;
			p.size *= 0.55f + p.depth * 0.60f;

			p.x = 12.0f + pill_u( i, 1 ) * std::max( 8.0f, ww - 24.0f );
			p.y = from_top
				? ( -p.size - 10.0f - pill_u( i, 6 ) * ( wh * 0.9f ) )
				: ( pill_u( i, 2 ) * ( wh + p.size ) - p.size * 0.5f );
			p.vy = ( 20.0f + pill_u( i, 7 ) * 42.0f ) * ( 0.45f + p.depth * 0.85f );
			p.phase = pill_u( i, 8 ) * 6.2831853f;
			p.sway = 4.0f + pill_u( i, 9 ) * 11.0f;
			p.angle = ( pill_u( i, 10 ) - 0.5f ) * 6.2831853f;
			p.spin = ( pill_u( i, 11 ) - 0.5f ) * 1.1f;
		}

		static void draw_capsule_prop( xdraw::draw_list& dl, float x, float y, float size, float angle, std::uint8_t a )
		{
			const bool vertical = std::abs( std::sin( angle ) ) > 0.55f;
			const float w = vertical ? size * 0.38f : size;
			const float h = vertical ? size : size * 0.38f;
			const float px = x - w * 0.5f;
			const float py = y - h * 0.5f;
			draw_one_pill( dl, px, py, w, h, a );
		}

		static void draw_syringe( xdraw::draw_list& dl, float cx, float cy, float scale, float angle, std::uint8_t a )
		{
			if ( a == 0 )
			{
				return;
			}

			const auto xf = make_xf( cx, cy, scale, angle );
			const auto col = tokens::col_text.alpha( a );
			const auto red = k_chroma_r.alpha( static_cast< std::uint8_t >( std::min( 36, static_cast< int >( a ) ) ) );
			const auto cyan = k_chroma_c.alpha( static_cast< std::uint8_t >( std::min( 36, static_cast< int >( a ) ) ) );
			const auto xf_r = make_xf( cx - 0.7f, cy - 0.25f, scale, angle );
			const auto xf_c = make_xf( cx + 0.7f, cy + 0.25f, scale, angle );

			auto body = [ & ]( const xform2& t, xdraw::color stroke )
				{
					t.line( dl, -16.0f, -4.6f, 12.0f, -4.6f, stroke, 1.05f );
					t.line( dl, -16.0f, 4.6f, 12.0f, 4.6f, stroke, 1.05f );
					t.line( dl, 12.0f, -4.6f, 12.0f, 4.6f, stroke, 1.05f );
					t.line( dl, -16.0f, -7.2f, -16.0f, 7.2f, stroke, 1.15f );
					t.line( dl, 12.0f, -2.4f, 16.5f, -2.4f, stroke, 1.0f );
					t.line( dl, 12.0f, 2.4f, 16.5f, 2.4f, stroke, 1.0f );
					t.line( dl, 16.5f, -2.4f, 16.5f, 2.4f, stroke, 1.0f );
					t.line( dl, 16.5f, 0.0f, 35.0f, 0.0f, stroke, 1.15f );
					t.line( dl, 35.0f, 0.0f, 37.4f, 1.0f, stroke, 0.95f );
					t.line( dl, -16.0f, 0.0f, -29.0f, 0.0f, stroke, 1.0f );
					t.line( dl, -29.0f, -6.4f, -29.0f, 6.4f, stroke, 1.2f );
					t.line( dl, -31.2f, -6.4f, -26.8f, -6.4f, stroke, 1.0f );
					t.line( dl, -31.2f, 6.4f, -26.8f, 6.4f, stroke, 1.0f );
					for ( auto i = 0; i < 5; ++i )
					{
						const float tx = -11.0f + static_cast< float >( i ) * 5.2f;
						t.line( dl, tx, -4.6f, tx, -2.1f, stroke, 0.9f );
					}
					t.circle( dl, 37.6f, 1.3f, 1.15f, stroke, 0.9f );
				};

			body( xf_r, red );
			body( xf_c, cyan );
			body( xf, col );
		}

		static void draw_tablet( xdraw::draw_list& dl, float cx, float cy, float r, float angle, std::uint8_t a )
		{
			if ( a == 0 )
			{
				return;
			}

			const auto col = tokens::col_text.alpha( a );
			dl.circle( cx, cy, r, col, 1.05f );
			const float c = std::cos( angle );
			const float s = std::sin( angle );
			const float d = r * 0.72f;
			dl.line( cx - c * d, cy - s * d, cx + c * d, cy + s * d, col, 1.0f );
		}

		static void draw_vial( xdraw::draw_list& dl, float cx, float cy, float scale, float angle, std::uint8_t a )
		{
			if ( a == 0 )
			{
				return;
			}

			const auto xf = make_xf( cx, cy, scale, angle );
			const auto col = tokens::col_text.alpha( a );
			xf.line( dl, -5.0f, -11.0f, 5.0f, -11.0f, col, 1.0f );
			xf.line( dl, -5.0f, -11.0f, -5.0f, 10.0f, col, 1.0f );
			xf.line( dl, 5.0f, -11.0f, 5.0f, 10.0f, col, 1.0f );
			xf.line( dl, -5.0f, 10.0f, 5.0f, 10.0f, col, 1.0f );
			xf.line( dl, -2.6f, -11.0f, -2.6f, -15.2f, col, 1.0f );
			xf.line( dl, 2.6f, -11.0f, 2.6f, -15.2f, col, 1.0f );
			xf.line( dl, -3.4f, -15.2f, 3.4f, -15.2f, col, 1.15f );
			xf.line( dl, -3.4f, -15.2f, -3.4f, -17.4f, col, 1.0f );
			xf.line( dl, 3.4f, -15.2f, 3.4f, -17.4f, col, 1.0f );
			xf.line( dl, -3.4f, -17.4f, 3.4f, -17.4f, col, 1.15f );
			xf.line( dl, -3.2f, 2.0f, 3.2f, 2.0f, col, 0.9f );
		}

		static void draw_molecule( xdraw::draw_list& dl, float cx, float cy, float scale, float angle, std::uint8_t a )
		{
			if ( a == 0 )
			{
				return;
			}

			const auto xf = make_xf( cx, cy, scale, angle );
			const auto col = tokens::col_text.alpha( a );
			constexpr float k_r{ 9.0f };
			float hx[ 6 ]{}, hy[ 6 ]{};
			for ( auto i = 0; i < 6; ++i )
			{
				const float ang = static_cast< float >( i ) * 1.0471976f;
				hx[ i ] = std::cos( ang ) * k_r;
				hy[ i ] = std::sin( ang ) * k_r;
			}
			for ( auto i = 0; i < 6; ++i )
			{
				const auto n = ( i + 1 ) % 6;
				xf.line( dl, hx[ i ], hy[ i ], hx[ n ], hy[ n ], col, 1.05f );
				xf.circle( dl, hx[ i ], hy[ i ], 1.15f, col, 0.9f );
			}
			xf.line( dl, hx[ 0 ], hy[ 0 ], hx[ 0 ] + 8.0f, hy[ 0 ] + 4.5f, col, 1.05f );
			xf.line( dl, hx[ 0 ] + 8.0f, hy[ 0 ] + 4.5f, hx[ 0 ] + 16.5f, hy[ 0 ] + 1.0f, col, 1.05f );
			xf.line( dl, hx[ 0 ] + 16.5f, hy[ 0 ] + 1.0f, hx[ 0 ] + 21.0f, hy[ 0 ] + 7.0f, col, 1.0f );
			xf.circle( dl, hx[ 0 ] + 8.0f, hy[ 0 ] + 4.5f, 1.15f, col, 0.9f );
			xf.circle( dl, hx[ 0 ] + 16.5f, hy[ 0 ] + 1.0f, 1.15f, col, 0.9f );
			xf.circle( dl, hx[ 0 ] + 21.0f, hy[ 0 ] + 7.0f, 1.6f, col, 1.0f );
		}

		static void draw_one_pill( xdraw::draw_list& dl, float x, float y, float w, float h, std::uint8_t a )
		{
			if ( a == 0 || w <= 1.0f || h <= 1.0f )
			{
				return;
			}

			const bool horizontal = w >= h;
			const float rr = std::min( w, h ) * 0.5f;
			const auto stroke = tokens::col_text.alpha( a );
			chroma_outline( dl, x, y, w, h, rr, 0.7f, static_cast< std::uint8_t >( std::min( 40, static_cast< int >( a ) ) ), 1.0f );

			// metade "sólida" da cápsula; a outra metade fica só no contorno
			const auto fill = tokens::col_text.alpha( static_cast< std::uint8_t >( static_cast< float >( a ) * 0.28f ) );
			if ( horizontal )
			{
				dl.push_clip( x, y, w * 0.5f, h );
			}
			else
			{
				dl.push_clip( x, y, w, h * 0.5f );
			}
			dl.rect_filled( x, y, w, h, fill, xdraw::corner_radius{ rr } );
			dl.pop_clip( );

			dl.rect( x, y, w, h, stroke, xdraw::corner_radius{ rr }, 1.0f );

			// costura no meio + linha secundária mais fraca (banda da cápsula)
			const auto seam2 = tokens::col_text.alpha( static_cast< std::uint8_t >( static_cast< float >( a ) * 0.45f ) );
			const bool detailed = std::min( w, h ) >= 8.0f;
			if ( horizontal )
			{
				dl.line( x + w * 0.5f, y + 1.5f, x + w * 0.5f, y + h - 1.5f, stroke, 1.0f );
				if ( detailed )
				{
					dl.line( x + w * 0.5f + 2.4f, y + 2.0f, x + w * 0.5f + 2.4f, y + h - 2.0f, seam2, 1.0f );
					dl.line( x + rr * 0.7f, y + h * 0.28f, x + rr * 1.6f, y + h * 0.28f, stroke, 1.1f );
				}
			}
			else
			{
				dl.line( x + 1.5f, y + h * 0.5f, x + w - 1.5f, y + h * 0.5f, stroke, 1.0f );
				if ( detailed )
				{
					dl.line( x + 2.0f, y + h * 0.5f + 2.4f, x + w - 2.0f, y + h * 0.5f + 2.4f, seam2, 1.0f );
					dl.line( x + w * 0.28f, y + rr * 0.7f, x + w * 0.28f, y + rr * 1.6f, stroke, 1.1f );
				}
			}
		}

		static void draw_prop( xdraw::draw_list& dl, const fall_prop& p, float px, float py, std::uint8_t a )
		{
			const float sc = p.size / 36.0f;
			switch ( p.kind )
			{
			case prop_kind::capsule:
				draw_capsule_prop( dl, px, py, p.size, p.angle, a );
				break;
			case prop_kind::syringe:
				draw_syringe( dl, px, py, sc, p.angle, a );
				break;
			case prop_kind::tablet:
				draw_tablet( dl, px, py, p.size * 0.42f, p.angle, a );
				break;
			case prop_kind::vial:
				draw_vial( dl, px, py, sc * 1.15f, p.angle, a );
				break;
			case prop_kind::molecule:
				draw_molecule( dl, px, py, sc * 1.05f, p.angle, a );
				break;
			}
		}

		struct bg_bubble
		{
			float x{}, y{}, r{}, vy{}, phase{}, sway{}, depth{};
		};

		static void seed_bubble( bg_bubble& b, int i, float ww, float wh, bool from_bottom )
		{
			b.depth = 0.3f + pill_u( i, 21 ) * 0.7f;
			b.r = 1.0f + b.depth * 1.9f;
			b.x = 8.0f + pill_u( i, 22 ) * std::max( 8.0f, ww - 16.0f );
			b.y = from_bottom
				? ( wh + b.r + pill_u( i, 23 ) * wh * 0.4f )
				: ( pill_u( i, 23 ) * wh );
			b.vy = ( 9.0f + pill_u( i, 24 ) * 14.0f ) * ( 0.5f + b.depth );
			b.phase = pill_u( i, 25 ) * 6.2831853f;
			b.sway = 2.0f + pill_u( i, 26 ) * 5.0f;
		}

		// estado de um campo de pílulas: cada superfície (menu, popup) tem o seu
		// para os reseeds por tamanho não brigarem entre chamadas
		struct pill_field
		{
			static constexpr int k_count{ 30 };
			static constexpr int k_bubbles{ 18 };

			fall_prop pills[ k_count ]{};
			bg_bubble bubbles[ k_bubbles ]{};
			bool inited{};
			float time{};
			float last_w{};
			float last_h{};

			int count{ k_count };          // props ativos (<= k_count)
			int bubble_count{ k_bubbles }; // bolhas ativas (<= k_bubbles)
			float size_mult{ 1.0f };       // escala dos props (popup usa < 1)
			bool watermarks{ true };       // marcas d'água grandes de fundo
		};

		static void draw_falling_pills( pill_field& st, xdraw::draw_list& dl, float wx, float wy, float ww, float wh, float reveal, float dt, bool cascade )
		{
			const int count = std::clamp( st.count, 0, pill_field::k_count );
			const int bubble_count = std::clamp( st.bubble_count, 0, pill_field::k_bubbles );

			auto reseed = [ & ]( fall_prop& p, int idx, bool from_top )
				{
					seed_prop( p, idx, ww, wh, from_top );
					p.size *= st.size_mult;
				};

			if ( !st.inited || std::abs( st.last_w - ww ) > 2.0f || std::abs( st.last_h - wh ) > 2.0f )
			{
				for ( auto i = 0; i < pill_field::k_count; ++i )
				{
					reseed( st.pills[ i ], i, false );
				}
				for ( auto i = 0; i < pill_field::k_bubbles; ++i )
				{
					seed_bubble( st.bubbles[ i ], i, ww, wh, false );
				}
				st.inited = true;
				st.last_w = ww;
				st.last_h = wh;
			}

			if ( cascade )
			{
				for ( auto i = 0; i < pill_field::k_count; ++i )
				{
					reseed( st.pills[ i ], i + 97, true );
				}
			}

			st.time += dt;
			const float time = st.time;

			// marcas d'água grandes respirando devagar em vez de alpha fixo
			if ( st.watermarks )
			{
				const float breathe = 0.5f + 0.5f * std::sin( time * 0.35f );
				const auto a_mark = static_cast< std::uint8_t >( ( 11.0f + 8.0f * breathe ) * reveal );
				draw_syringe( dl, wx + ww * 0.20f, wy + wh * 0.74f, 1.55f, -0.55f + time * 0.04f, a_mark );
				draw_syringe( dl, wx + ww * 0.82f, wy + wh * 0.22f, 1.28f, 0.72f - time * 0.03f, a_mark );
				draw_molecule( dl, wx + ww * 0.58f, wy + wh * 0.62f, 1.85f, time * 0.07f, a_mark );
				draw_vial( dl, wx + ww * 0.12f, wy + wh * 0.28f, 1.35f, 0.18f, a_mark );
			}

			// bolhas subindo: contraponto de movimento às pílulas que caem
			for ( auto i = 0; i < bubble_count; ++i )
			{
				auto& b = st.bubbles[ i ];
				b.y -= b.vy * dt;
				if ( b.y < -b.r * 2.0f )
				{
					seed_bubble( b, i + static_cast< int >( time * 11.0f ) + 7, ww, wh, true );
				}

				const float bx = wx + b.x + std::sin( time * 0.8f + b.phase ) * b.sway;
				const float by = wy + b.y;

				float fade = 1.0f;
				if ( b.y < 26.0f )
				{
					fade = std::clamp( b.y / 26.0f, 0.0f, 1.0f );
				}

				const auto ba = static_cast< std::uint8_t >( 26.0f * reveal * fade * ( 0.45f + b.depth * 0.55f ) );
				if ( ba == 0 )
				{
					continue;
				}
				dl.circle_filled( bx, by, b.r * 0.55f, tokens::col_text.alpha( ba ) );
				if ( b.r > 2.0f )
				{
					dl.circle( bx, by, b.r, tokens::col_text.alpha( static_cast< std::uint8_t >( ba / 2 ) ), 1.0f );
				}
			}

			const auto a_base = 44.0f * reveal;

			// física uma vez, desenho em duas passadas: camada de trás primeiro,
			// props próximos por cima — dá leitura de profundidade de graça
			float px[ pill_field::k_count ]{}, py[ pill_field::k_count ]{};
			std::uint8_t pa[ pill_field::k_count ]{};
			for ( auto i = 0; i < count; ++i )
			{
				auto& p = st.pills[ i ];
				p.y += p.vy * dt;
				p.angle += p.spin * dt;
				if ( p.y > wh + p.size )
				{
					reseed( p, i + static_cast< int >( time * 17.0f ) + 13, true );
					p.y = -p.size - 6.0f;
				}

				// duas harmônicas de balanço: quebra o vai-e-vem mecânico
				px[ i ] = wx + p.x
					+ std::sin( time * 1.15f + p.phase ) * p.sway
					+ std::sin( time * 0.24f + p.phase * 0.5f ) * 6.0f;
				py[ i ] = wy + p.y;

				float fade = 1.0f;
				if ( p.y < 22.0f )
				{
					fade = std::clamp( ( p.y + p.size ) / 34.0f, 0.0f, 1.0f );
				}
				else if ( p.y + p.size * 0.4f > wh - 18.0f )
				{
					fade = std::clamp( ( wh - p.y ) / 34.0f, 0.0f, 1.0f );
				}

				const float twinkle = 0.82f + 0.18f * std::sin( time * 0.9f + p.phase * 2.1f );
				pa[ i ] = static_cast< std::uint8_t >( a_base * fade * ( 0.40f + 0.60f * p.depth ) * twinkle );
			}

			for ( auto pass = 0; pass < 2; ++pass )
			{
				for ( auto i = 0; i < count; ++i )
				{
					const bool is_near = st.pills[ i ].depth >= 0.62f;
					if ( ( pass == 1 ) != is_near )
					{
						continue;
					}
					draw_prop( dl, st.pills[ i ], px[ i ], py[ i ], pa[ i ] );
				}
			}
		}

	} // namespace detail

	// fundo "amphs" reutilizável: caixinhas de HUD e popups ganham o mesmo campo
	// de pílulas do menu; cada id tem estado próprio, então caixas de tamanhos
	// diferentes não brigam no reseed
	void amphs_box_bg( xdraw::draw_list& dl, std::uintptr_t id, float x, float y, float w, float h, float alpha )
	{
		// visual minimalista (aprovado 2026-10-05): menu, popups e widgets do HUD
		// ficam so no vidro, sem as pilulas. Desligado aqui pra valer em todos os
		// chamadores de uma vez; o campo continua abaixo caso volte.
		constexpr bool k_falling_pills{ false };
		if ( !k_falling_pills || w < 20.0f || h < 14.0f || alpha <= 0.02f )
		{
			return;
		}

		static std::map<std::uintptr_t, detail::pill_field> s_fields{};

		// ids transientes (hit log usa o endereço da entrada) acumulariam campos
		// pra sempre; o clear ocasional só custa um reseed visual de um frame
		if ( s_fields.size( ) > 256 )
		{
			s_fields.clear( );
		}

		auto& st = s_fields[ id ];

		// densidade e escala proporcionais à caixa: chip de watermark fica com
		// meia dúzia de props miúdos, card do bomb timer um pouco mais cheio
		const auto area = w * h;
		st.count = std::clamp( static_cast< int >( area / 2500.0f ), 4, 14 );
		st.bubble_count = std::clamp( static_cast< int >( area / 6000.0f ), 2, 10 );
		st.size_mult = std::clamp( std::min( w, h ) / 90.0f, 0.30f, 0.55f );
		st.watermarks = false;

		dl.push_clip( x, y, w, h );
		detail::draw_falling_pills( st, dl, x, y, w, h, alpha, xdraw::delta_time( ), false );
		dl.pop_clip( );
	}

	namespace svgs {

		constexpr auto logo = R"(<svg width="17" height="14" viewBox="0 0 17 14" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M0.148138 10.5306L7.19953 0.643266C7.81122 -0.214422 9.08773 -0.214422 9.69942 0.643266L16.7254 10.4949C17.099 11.0189 16.7236 11.7453 16.0792 11.7453H14.5344C14.1378 11.7453 13.7815 11.5036 13.6355 11.1356L11.5458 5.86857C11.4326 5.58318 11.1562 5.3957 10.8486 5.3957C10.7131 5.3957 10.6149 5.52457 10.651 5.65485L12.6899 12.9972C12.8299 13.5014 12.4499 14 11.9256 14H10.5367C10.2323 14 9.97322 13.7786 9.92648 13.4784L8.68012 4.66254C8.64757 4.45362 8.28767 4.45728 8.24676 4.66475L6.57384 13.5028C6.51683 13.7917 6.26301 14 5.96795 14H4.58215C4.04293 14 3.66094 13.4746 3.8282 12.9631L6.17936 5.7721C6.23588 5.59921 6.10678 5.4216 5.92452 5.4216H5.87377C5.57672 5.4216 5.30764 5.59658 5.1877 5.86781L2.81532 11.2326C2.65733 11.5899 2.29903 11.8169 1.9078 11.8076L0.775512 11.7808C0.139818 11.7656 -0.220464 11.0476 0.148214 10.5306H0.148138Z" fill="#111111"/> </svg>)";
		constexpr auto search = R"(<svg width="16" height="16" viewBox="0 0 16 16" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2 6.66667C2 7.2795 2.12071 7.88634 2.35523 8.45252C2.58975 9.01871 2.93349 9.53316 3.36683 9.9665C3.80017 10.3998 4.31462 10.7436 4.88081 10.9781C5.447 11.2126 6.05383 11.3333 6.66667 11.3333C7.2795 11.3333 7.88634 11.2126 8.45252 10.9781C9.01871 10.7436 9.53316 10.3998 9.9665 9.9665C10.3998 9.53316 10.7436 9.01871 10.9781 8.45252C11.2126 7.88634 11.3333 7.2795 11.3333 6.66667C11.3333 6.05383 11.2126 5.447 10.9781 4.88081C10.7436 4.31462 10.3998 3.80017 9.9665 3.36683C9.53316 2.93349 9.01871 2.58975 8.45252 2.35523C7.88634 2.12071 7.2795 2 6.66667 2C6.05383 2 5.447 2.12071 4.88081 2.35523C4.31462 2.58975 3.80017 2.93349 3.36683 3.36683C2.93349 3.80017 2.58975 4.31462 2.35523 4.88081C2.12071 5.447 2 6.05383 2 6.66667Z" stroke="white" stroke-width="1.3" stroke-linecap="round" stroke-linejoin="round"/><path d="M14 14L10 10" stroke="white" stroke-width="1.3" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		constexpr auto settings = R"(<svg width="14" height="14" viewBox="0 0 14 14" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M11.5937 3.65661C11.7942 3.77063 11.9607 3.93601 12.0761 4.13573C12.1914 4.33546 12.2514 4.56231 12.25 4.79294V9.04194C12.25 9.51386 11.9916 9.94903 11.5745 10.1783L7.637 12.6691C7.44179 12.7763 7.2227 12.8325 7 12.8325C6.7773 12.8325 6.55821 12.7763 6.363 12.6691L2.4255 10.1783C2.22143 10.0668 2.05107 9.90245 1.93224 9.70255C1.81341 9.50265 1.75047 9.2745 1.75 9.04194V4.79236C1.75 4.32044 2.00842 3.88586 2.4255 3.65661L6.363 1.33494C6.56398 1.22413 6.78975 1.16602 7.01925 1.16602C7.24875 1.16602 7.47452 1.22413 7.6755 1.33494L11.613 3.65661H11.5937Z" stroke="#111111" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M5.25 7C5.25 7.46413 5.43437 7.90925 5.76256 8.23744C6.09075 8.56563 6.53587 8.75 7 8.75C7.46413 8.75 7.90925 8.56563 8.23744 8.23744C8.56563 7.90925 8.75 7.46413 8.75 7C8.75 6.53587 8.56563 6.09075 8.23744 5.76256C7.90925 5.43437 7.46413 5.25 7 5.25C6.53587 5.25 6.09075 5.43437 5.76256 5.76256C5.43437 6.09075 5.25 6.53587 5.25 7Z" stroke="#111111" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		constexpr auto tab_legit = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><circle cx="12" cy="12" r="7" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M12 2.5V6.5M12 17.5V21.5M2.5 12H6.5M17.5 12H21.5" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/><circle cx="12" cy="12" r="1.7" fill="white"/></svg>)";
		// Players tab: person bust (amphs's MDL2 E77B "Contact" glyph redrawn as SVG,
		// matching the stroke style of the other tab icons).
		constexpr auto tab_player = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2.2 12C4.1 7.9 7.7 5.5 12 5.5C16.3 5.5 19.9 7.9 21.8 12C19.9 16.1 16.3 18.5 12 18.5C7.7 18.5 4.1 16.1 2.2 12Z" fill="white"/><circle cx="12" cy="12" r="3.6" fill="black" fill-opacity="0.38"/><circle cx="12" cy="12" r="1.9" fill="white"/></svg>)";
		constexpr auto tab_world = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><circle cx="5" cy="6.5" r="1.7" fill="white"/><circle cx="5" cy="12" r="1.7" fill="white"/><circle cx="5" cy="17.5" r="1.7" fill="white"/><path d="M9.5 6.5H20M9.5 12H20M9.5 17.5H20" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		// Skins tab: canvas + pen (amphs's MDL2 E771 "Personalize" glyph redrawn as SVG,
		// matching the stroke style of the other tab icons).
		constexpr auto tab_skins = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8.6 8.2V7.1C8.6 5.2 10.1 3.6 12 3.6C13.9 3.6 15.4 5.2 15.4 7.1V8.2" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M5.3 8.2H18.7L19.6 19.1C19.7 20.1 18.9 20.9 17.9 20.9H6.1C5.1 20.9 4.3 20.1 4.4 19.1L5.3 8.2Z" fill="white"/></svg>)";
		constexpr auto tab_movement = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><circle cx="15.2" cy="4.6" r="2.1" fill="white"/><path d="M6.6 10.4L10.3 7.9L13.9 9.4L16.4 12.2H19.8M13.2 9.2L10.7 14.2L15.3 16.3L14.6 20.2M10.7 14.2L7.3 18.2H3.6" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		constexpr auto tab_misc = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><rect x="3.5" y="3.5" width="7.4" height="7.4" rx="2.2" fill="white"/><rect x="13.1" y="3.5" width="7.4" height="7.4" rx="2.2" fill="white"/><rect x="3.5" y="13.1" width="7.4" height="7.4" rx="2.2" fill="white"/><rect x="13.1" y="13.1" width="7.4" height="7.4" rx="2.2" fill="white"/></svg>)";
		constexpr auto tab_config = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2.8 7.2C2.8 5.9 3.8 4.9 5.1 4.9H9.1C9.7 4.9 10.3 5.2 10.7 5.6L11.9 6.9H18.9C20.2 6.9 21.2 7.9 21.2 9.2V17.1C21.2 18.4 20.2 19.4 18.9 19.4H5.1C3.8 19.4 2.8 18.4 2.8 17.1V7.2Z" fill="white"/></svg>)";
		// Grenades tab: corpo da granada + alavanca + argola do pino, mesmo traco das outras.
		constexpr auto tab_grenades = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><circle cx="11" cy="15" r="5.6" fill="white"/><path d="M9 9.6V7.2H13V9.6" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/><path d="M13 7.2L17 5.6" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/><circle cx="18" cy="8.7" r="1.9" stroke="white" stroke-width="1.9"/></svg>)";
		constexpr auto tab_lua = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8 7L3 12L8 17M16 7L21 12L16 17M13.7 4.5L10.3 19.5" stroke="white" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/></svg>)";

		constexpr auto cfg_folder_black = R"(<svg width="15" height="13" viewBox="0 0 15 13" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2.25 0.75H5.25L7.5 3H12.75C13.1478 3 13.5294 3.15804 13.8107 3.43934C14.092 3.72064 14.25 4.10218 14.25 4.5V10.5C14.25 10.8978 14.092 11.2794 13.8107 11.5607C13.5294 11.842 13.1478 12 12.75 12H2.25C1.85218 12 1.47064 11.842 1.18934 11.5607C0.908035 11.2794 0.75 10.8978 0.75 10.5V2.25C0.75 1.85218 0.908035 1.47064 1.18934 1.18934C1.47064 0.908035 1.85218 0.75 2.25 0.75Z" stroke="#111111" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		constexpr auto cfg_folder_dim = R"(<svg width="15" height="13" viewBox="0 0 15 13" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M2.25 0.75H5.25L7.5 3H12.75C13.1478 3 13.5294 3.15804 13.8107 3.43934C14.092 3.72064 14.25 4.10218 14.25 4.5V10.5C14.25 10.8978 14.092 11.2794 13.8107 11.5607C13.5294 11.842 13.1478 12 12.75 12H2.25C1.85218 12 1.47064 11.842 1.18934 11.5607C0.908035 11.2794 0.75 10.8978 0.75 10.5V2.25C0.75 1.85218 0.908035 1.47064 1.18934 1.18934C1.47064 0.908035 1.85218 0.75 2.25 0.75Z" stroke="#ADC0FF" stroke-opacity="0.32" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		constexpr auto cfg_cloud_black = R"(<svg width="17" height="12" viewBox="0 0 17 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.24275 10.4998C2.31375 10.4998 0.75 8.99454 0.75 7.13754C0.75 5.28129 2.31375 3.77604 4.24275 3.77604C4.5375 2.45454 5.58825 1.37604 6.999 0.946291C8.409 0.517291 9.966 0.801541 11.082 1.69629C12.198 2.58879 12.7035 3.95154 12.4095 5.27304H13.152C14.5867 5.27304 15.75 6.44304 15.75 7.88754C15.75 9.33279 14.5867 10.5028 13.1512 10.5028H4.24275" stroke="#111111" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		constexpr auto cfg_cloud_dim = R"(<svg width="17" height="12" viewBox="0 0 17 12" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M4.24275 10.4998C2.31375 10.4998 0.75 8.99454 0.75 7.13754C0.75 5.28129 2.31375 3.77604 4.24275 3.77604C4.5375 2.45454 5.58825 1.37604 6.999 0.946291C8.409 0.517291 9.966 0.801541 11.082 1.69629C12.198 2.58879 12.7035 3.95154 12.4095 5.27304H13.152C14.5867 5.27304 15.75 6.44304 15.75 7.88754C15.75 9.33279 14.5867 10.5028 13.1512 10.5028H4.24275" stroke="#ADC0FF" stroke-opacity="0.32" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		constexpr auto cfg_plus = R"(<svg width="16" height="15" viewBox="0 0 16 15" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M8 4V11M4 7.5H12" stroke="#ADC0FF" stroke-width="1.5" stroke-linecap="round"/></svg>)";

		// User popup row icons (white stroke -> tinted at draw time)
		constexpr auto icon_palette = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M12 21.5a9.5 9.5 0 1 1 9.5-9.5c0 1.9-1.4 3.3-3.3 3.3h-2.4a1.9 1.9 0 0 0-1.9 1.9c0 .5.2.9.5 1.3.3.4.5.8.5 1.3 0 .9-.8 1.7-1.7 1.7H12Z" stroke="white" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/><circle cx="7.6" cy="12" r="1.1" fill="white"/><circle cx="9.4" cy="7.6" r="1.1" fill="white"/><circle cx="14.2" cy="7.2" r="1.1" fill="white"/><circle cx="17" cy="10.8" r="1.1" fill="white"/></svg>)";
		constexpr auto icon_moon = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M21 12.79A9 9 0 1 1 11.21 3 7 7 0 0 0 21 12.79Z" stroke="white" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>)";
		// capsula com a metade esquerda solida + brilho na ponta, mesmo desenho
		// das capsulas do resto do menu (draw_capsule_icon / draw_one_pill)
		constexpr auto icon_gear_light = R"(<svg width="24" height="24" viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M12 8H7.2A4 4 0 0 0 7.2 16H12Z" fill="white" fill-opacity="0.42"/><rect x="3.2" y="8" width="17.6" height="8" rx="4" stroke="white" stroke-width="1.7"/><path d="M12 8.85V15.15" stroke="white" stroke-width="1.55" stroke-linecap="round"/><path d="M5.5 10.6A2.9 2.9 0 0 1 7.6 9.5" stroke="white" stroke-width="1.1" stroke-linecap="round"/></svg>)";

		constexpr auto intro_splash_logo = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 4421.68 3676.26" width="4421.68" height="3676.26"><path fill="#FFFFFF" d="M38.84,2765.23L1886.62,168.91c160.29-225.22,494.79-225.22,655.08,0l1841.11,2586.94c97.92,137.59-.45,328.33-169.32,328.33h-404.81c-103.92,0-197.3-63.46-235.56-160.09l-547.58-1383.07c-29.67-74.94-102.1-124.17-182.71-124.17h0c-35.51,0-61.24,33.84-51.76,68.05l534.27,1928.03c36.69,132.4-62.89,263.32-200.28,263.32h-363.96c-79.77,0-147.65-58.14-159.9-136.97l-326.6-2314.95c-8.53-54.86-102.84-53.9-113.56.58l-438.38,2320.78c-14.94,75.86-81.45,130.56-158.77,130.56h-363.14c-141.3,0-241.4-137.96-197.57-272.29l616.11-1888.27c14.81-45.4-19.02-92.04-66.78-92.04h-13.3c-77.84,0-148.35,45.95-179.78,117.17l-621.67,1408.75c-41.4,93.82-135.29,153.43-237.81,150.99l-296.71-7.06c-166.58-3.97-260.99-192.52-164.38-328.27Z"/></svg>)";

	} // namespace svgs

	namespace images {

		inline unsigned char user[ 9427 ]
		{
			0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
			0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x40,
			0x08, 0x06, 0x00, 0x00, 0x00, 0xAA, 0x69, 0x71, 0xDE, 0x00, 0x00, 0x20,
			0x00, 0x49, 0x44, 0x41, 0x54, 0x78, 0x5E, 0x95, 0x7B, 0x7B, 0xB0, 0x5C,
			0x77, 0x7D, 0xDF, 0xE7, 0xBC, 0xCF, 0xD9, 0xF7, 0xEE, 0x7D, 0x3F, 0xA4,
			0x7B, 0xAF, 0x64, 0xCB, 0xB2, 0x84, 0x65, 0xD9, 0x80, 0x1B, 0x5E, 0xB1,
			0x0D, 0x43, 0x03, 0x89, 0xE9, 0x98, 0x4C, 0x3B, 0xD3, 0x36, 0x9D, 0x89,
			0x9B, 0xBF, 0xC0, 0x43, 0x06, 0xE8, 0xA4, 0x09, 0xB4, 0x4C, 0x63, 0x1E,
			0x2D, 0x0E, 0x93, 0x74, 0x4C, 0xD2, 0x4C, 0x0A, 0x69, 0xB0, 0x29, 0x84,
			0xDA, 0x10, 0x63, 0x91, 0x31, 0x8D, 0x81, 0xDA, 0xC6, 0x01, 0x0C, 0x18,
			0xB0, 0x15, 0x5B, 0x96, 0x91, 0x6C, 0x59, 0x57, 0xD2, 0x7D, 0xDF, 0xBD,
			0x77, 0xDF, 0x7B, 0xDE, 0xE7, 0x74, 0x3E, 0xDF, 0xDF, 0xAE, 0x12, 0x1A,
			0x3A, 0x69, 0x7F, 0x9A, 0xD5, 0xEE, 0xDD, 0x3D, 0xE7, 0xF7, 0xF8, 0x3E,
			0x3F, 0xDF, 0xC7, 0xD1, 0xF0, 0xFF, 0x30, 0xEE, 0xB8, 0xEB, 0xB7, 0x6E,
			0xCB, 0x92, 0xFC, 0x4E, 0x18, 0xDA, 0xAD, 0x69, 0x9E, 0x2D, 0x5B, 0x86,
			0x59, 0x33, 0x0C, 0x03, 0xB6, 0x6D, 0xE2, 0xC2, 0x85, 0x8B, 0x30, 0x74,
			0x03, 0x5A, 0x66, 0x22, 0x03, 0x90, 0x66, 0x09, 0x34, 0x2D, 0x87, 0xA6,
			0x03, 0x49, 0x12, 0x5F, 0x9D, 0xC3, 0x32, 0x4D, 0x58, 0x96, 0x83, 0x38,
			0xCE, 0x90, 0xE7, 0x19, 0xD2, 0x34, 0x86, 0x6E, 0x68, 0xD0, 0x32, 0x0D,
			0x96, 0x6D, 0xC1, 0xF1, 0x5C, 0x2C, 0x1F, 0x38, 0x80, 0x63, 0xC7, 0xAF,
			0xC1, 0x95, 0x8D, 0x5D, 0x5C, 0xBE, 0x72, 0x05, 0xAE, 0x6B, 0x63, 0xA2,
			0xDA, 0xC0, 0xBB, 0xDE, 0xF1, 0x56, 0x9C, 0x7F, 0xE5, 0x55, 0x3C, 0xF5,
			0xF4, 0x0F, 0xB0, 0xBB, 0xBB, 0x8B, 0xE1, 0x70, 0x28, 0x73, 0x6A, 0x59,
			0x8E, 0x2C, 0x4D, 0xA1, 0xEB, 0x3A, 0x12, 0x7F, 0x00, 0x2D, 0xEC, 0xB5,
			0x35, 0x4D, 0x3B, 0x9D, 0x66, 0xF9, 0xDF, 0xE8, 0x5A, 0x72, 0xEA, 0xF4,
			0x8F, 0xBF, 0xFB, 0xED, 0xD1, 0xF2, 0xFF, 0xD7, 0xA1, 0x5D, 0xFD, 0xF4,
			0x73, 0xC6, 0x5B, 0x7F, 0xF9, 0x37, 0xEE, 0x32, 0xCB, 0xCE, 0xEF, 0xC2,
			0xB0, 0x96, 0x4D, 0xCB, 0x52, 0x0B, 0x25, 0x3C, 0xA0, 0x06, 0x5D, 0x37,
			0x51, 0x2C, 0x78, 0xB8, 0x74, 0x79, 0x55, 0xFE, 0xCE, 0x13, 0x0D, 0x39,
			0x6F, 0xD2, 0x72, 0xA4, 0xA4, 0x44, 0x0E, 0x64, 0x59, 0x86, 0x2C, 0x57,
			0x44, 0x20, 0x01, 0xB2, 0x3C, 0x87, 0x6D, 0xB9, 0x20, 0xF1, 0x82, 0x70,
			0x80, 0x7A, 0xBD, 0x8E, 0xF6, 0x7E, 0x5B, 0xE6, 0xF2, 0x0A, 0x05, 0x94,
			0x4B, 0x25, 0x38, 0x8E, 0x85, 0x24, 0x4B, 0x10, 0x45, 0x09, 0xCA, 0x95,
			0xA2, 0xAC, 0x57, 0x74, 0xCB, 0x88, 0x92, 0x10, 0xED, 0xCE, 0x3E, 0xFA,
			0xBD, 0x3E, 0x82, 0xC0, 0x47, 0x9E, 0x03, 0x79, 0x9C, 0x5E, 0x25, 0x72,
			0x1E, 0xFA, 0x40, 0xD8, 0x17, 0xE2, 0x1A, 0xBA, 0x29, 0xFB, 0xD0, 0x35,
			0x6D, 0xB5, 0x56, 0x9B, 0xBC, 0xE7, 0xDB, 0x8F, 0x3F, 0xFC, 0x79, 0xB9,
			0xE8, 0xE7, 0x8C, 0x9F, 0x4B, 0x80, 0xDB, 0xFE, 0xF9, 0x7B, 0x96, 0xE3,
			0x7E, 0xF0, 0x88, 0x61, 0x18, 0x27, 0xB9, 0x71, 0xC3, 0xB2, 0x60, 0xBA,
			0x36, 0xB2, 0x34, 0x93, 0x43, 0x19, 0x86, 0x09, 0x43, 0xB7, 0x50, 0x2A,
			0x97, 0x70, 0xF9, 0xF2, 0x45, 0xE4, 0x79, 0x8E, 0x3C, 0xD3, 0x40, 0x11,
			0xE0, 0x67, 0xE8, 0xBA, 0x4C, 0x9D, 0xA6, 0xA9, 0x6C, 0x28, 0xCF, 0x32,
			0xE8, 0x5C, 0x49, 0xD7, 0x85, 0x58, 0x8E, 0x6B, 0x0B, 0x85, 0xAA, 0xD5,
			0x8A, 0x70, 0xD4, 0x75, 0x3C, 0x00, 0x26, 0x6C, 0xDB, 0x86, 0xA6, 0x67,
			0xD0, 0x34, 0x1D, 0x79, 0x06, 0x98, 0x16, 0x10, 0xC7, 0x31, 0x6C, 0xDB,
			0x43, 0x9A, 0x66, 0x08, 0xC3, 0x21, 0x7C, 0xDF, 0x47, 0x1C, 0x47, 0x6A,
			0xEE, 0x20, 0x82, 0x1F, 0x86, 0x08, 0xE3, 0x10, 0x55, 0x5D, 0x87, 0x6D,
			0xE5, 0x08, 0xC3, 0x10, 0x1A, 0x74, 0xE4, 0xE0, 0x3C, 0xC0, 0xD4, 0xC2,
			0x32, 0x72, 0xBB, 0xB0, 0x5A, 0xB5, 0xBD, 0xDB, 0x4F, 0x3D, 0x78, 0xDF,
			0xEA, 0xD5, 0x43, 0x8E, 0xC6, 0xDF, 0x23, 0xC0, 0xC9, 0xDB, 0xFE, 0xC5,
			0xAF, 0x5B, 0x86, 0x76, 0x9F, 0x57, 0x2A, 0xD4, 0x38, 0x81, 0x69, 0x98,
			0x80, 0x6D, 0xC2, 0x73, 0x5D, 0x64, 0x79, 0x06, 0x6D, 0x74, 0x0B, 0xDF,
			0xC9, 0xB5, 0xCD, 0xCD, 0x4D, 0xE1, 0x82, 0xA6, 0x19, 0xC8, 0x13, 0xF5,
			0x4B, 0xAE, 0x41, 0x0E, 0x8D, 0x5C, 0x87, 0xAE, 0x6B, 0xC2, 0x79, 0x52,
			0x47, 0xD3, 0x35, 0x98, 0xA6, 0x89, 0xE9, 0xE9, 0x06, 0x7A, 0xBD, 0x0E,
			0xE2, 0x24, 0xC5, 0x44, 0xA3, 0x0E, 0x5E, 0xDA, 0x6E, 0xF7, 0x65, 0x5E,
			0x4A, 0x87, 0x10, 0x34, 0xCF, 0x61, 0x59, 0x06, 0xA2, 0x30, 0x80, 0xA1,
			0xB9, 0x32, 0x2F, 0x0F, 0x17, 0xC5, 0x31, 0x72, 0x4A, 0x5C, 0x1A, 0x23,
			0x0C, 0x03, 0x74, 0xBB, 0x2D, 0xA4, 0x49, 0x88, 0x42, 0x9E, 0xC3, 0x71,
			0x80, 0x3C, 0x4D, 0x60, 0x59, 0xB6, 0xEC, 0x89, 0x73, 0x95, 0x26, 0xE6,
			0x60, 0x14, 0x4B, 0xA8, 0x96, 0x8A, 0x6D, 0xCB, 0xB5, 0xFF, 0xF5, 0xC3,
			0x9F, 0xFD, 0xD4, 0x29, 0x59, 0x68, 0x34, 0x7E, 0x86, 0x00, 0x47, 0x5E,
			0xFB, 0x8F, 0xEF, 0x74, 0x9D, 0xC2, 0x23, 0x5E, 0xA9, 0x08, 0xC7, 0x75,
			0x90, 0xE9, 0x9A, 0x4C, 0x42, 0xF1, 0x77, 0x1C, 0x47, 0x38, 0x23, 0x07,
			0xCA, 0x48, 0x5D, 0x0D, 0xAE, 0xEB, 0xA2, 0xD9, 0x6C, 0x8E, 0xD4, 0xC2,
			0x80, 0x01, 0x1D, 0x51, 0x9C, 0x20, 0xCB, 0xD5, 0xC4, 0x59, 0xAA, 0x09,
			0xE7, 0x93, 0x34, 0x85, 0x69, 0x1B, 0xC2, 0xF5, 0x4A, 0xB5, 0x82, 0x5F,
			0x7E, 0xC7, 0xDB, 0xF0, 0xCC, 0x8F, 0x7F, 0x8C, 0xDD, 0xDD, 0x26, 0xDE,
			0x78, 0xCB, 0xEB, 0xD0, 0xE9, 0x0E, 0x70, 0xFA, 0xF9, 0xB3, 0xF2, 0x3B,
			0x39, 0xAF, 0x76, 0x45, 0x3B, 0xA2, 0x21, 0x89, 0x22, 0x04, 0x7E, 0x88,
			0x1E, 0x45, 0x3F, 0x1C, 0x22, 0xA2, 0xA8, 0xF3, 0x02, 0x12, 0x95, 0x36,
			0x20, 0x4B, 0x90, 0x65, 0x29, 0x6A, 0xAE, 0x03, 0xDB, 0x02, 0x32, 0x2D,
			0x83, 0x8E, 0x0C, 0x49, 0x94, 0xCA, 0xDE, 0x2B, 0xD3, 0x0B, 0xB0, 0xCB,
			0x35, 0x54, 0x0A, 0x1E, 0x92, 0x24, 0xC4, 0x85, 0x17, 0x4F, 0xDF, 0x75,
			0xFE, 0xF9, 0x1F, 0x5C, 0x55, 0x89, 0xAB, 0x04, 0x38, 0x79, 0xF2, 0xB6,
			0xE5, 0x41, 0x96, 0x3D, 0x67, 0x7A, 0xE5, 0x9A, 0xED, 0xB8, 0x28, 0x14,
			0x8B, 0x30, 0x1C, 0x4B, 0x0E, 0x3F, 0x3E, 0x2C, 0x39, 0x65, 0x9A, 0x86,
			0x88, 0x97, 0x65, 0x2A, 0x9B, 0x50, 0x2C, 0x14, 0xE0, 0xB9, 0x1E, 0xCE,
			0xBF, 0xFC, 0x32, 0xB7, 0x8C, 0x38, 0x4A, 0xE5, 0x7A, 0x12, 0x4B, 0xAE,
			0xA7, 0x38, 0x23, 0x47, 0x9A, 0x27, 0xA2, 0x3A, 0xAE, 0xEB, 0xC1, 0xF3,
			0x1C, 0xF4, 0x07, 0x1D, 0x51, 0x0F, 0xCB, 0xF6, 0xA0, 0xC3, 0x40, 0x14,
			0x45, 0xA0, 0xE2, 0x24, 0x71, 0x2A, 0xFB, 0xC9, 0xF5, 0x5C, 0x08, 0x4B,
			0x6D, 0xDA, 0xDC, 0x58, 0x13, 0x89, 0x08, 0xA3, 0x08, 0xD5, 0x52, 0x15,
			0xC3, 0xD6, 0x1E, 0x92, 0x2C, 0x85, 0x67, 0x39, 0x88, 0xC2, 0xA1, 0x88,
			0xBA, 0xE7, 0x9A, 0xD0, 0x40, 0x9B, 0x93, 0x22, 0x4A, 0x22, 0x98, 0x1A,
			0x19, 0x67, 0xC3, 0xAD, 0x34, 0x60, 0x15, 0x6B, 0x70, 0x4D, 0x0D, 0x49,
			0x1C, 0x61, 0xEB, 0xF2, 0xAB, 0xED, 0x74, 0x18, 0xDD, 0xB4, 0xBA, 0x7A,
			0x5A, 0xD4, 0xE1, 0x2A, 0x01, 0x8E, 0x1C, 0x7D, 0xED, 0x45, 0x98, 0xCE,
			0xB2, 0xDB, 0x98, 0x81, 0xAE, 0x1B, 0x28, 0x97, 0xCB, 0xC8, 0x74, 0x5D,
			0x24, 0x21, 0x49, 0x52, 0x94, 0x4A, 0xE5, 0x91, 0xFE, 0x73, 0x9B, 0x14,
			0x4F, 0x45, 0x80, 0x38, 0x8A, 0x61, 0x5B, 0x0E, 0xBA, 0xDD, 0x1E, 0xD2,
			0x3C, 0x45, 0x96, 0x92, 0x2B, 0x39, 0x2C, 0xDB, 0x14, 0xFD, 0xD5, 0x60,
			0x88, 0xED, 0xA0, 0x57, 0xD0, 0xF9, 0x5F, 0x4E, 0xE2, 0x68, 0x88, 0x92,
			0x80, 0x64, 0x81, 0xA5, 0x5B, 0xC2, 0x69, 0x4D, 0x53, 0x36, 0x26, 0x0C,
			0x42, 0xF8, 0x7E, 0x0F, 0xA6, 0x69, 0xC3, 0x2D, 0x14, 0x51, 0x28, 0x78,
			0x58, 0x5D, 0x3D, 0x0F, 0xDD, 0xD4, 0x11, 0xFB, 0x3E, 0x56, 0x0E, 0xDF,
			0x88, 0x4B, 0x17, 0x9F, 0x47, 0x9E, 0x6A, 0x98, 0x99, 0x5E, 0xC2, 0xA5,
			0x57, 0x9E, 0xC5, 0xFC, 0xD2, 0xF5, 0x30, 0xB4, 0x18, 0x83, 0xBD, 0x35,
			0xA4, 0x29, 0x25, 0x30, 0x13, 0x15, 0xA0, 0x64, 0x04, 0x71, 0x8E, 0xFA,
			0xC4, 0x02, 0xEA, 0x93, 0x13, 0xD8, 0x6F, 0xEE, 0x22, 0x8B, 0xFA, 0xE8,
			0x75, 0x3A, 0xA7, 0xD7, 0x57, 0xCF, 0xDC, 0x74, 0x95, 0x00, 0xEF, 0xFA,
			0xD5, 0xDF, 0xB8, 0xEB, 0xE5, 0x73, 0x2F, 0xDE, 0x9F, 0x99, 0x16, 0x6A,
			0xB3, 0x4B, 0xEA, 0x00, 0x86, 0x01, 0xDD, 0xB1, 0xE0, 0x7A, 0x14, 0x9D,
			0x04, 0x9E, 0x57, 0x14, 0x97, 0x63, 0x5A, 0xA6, 0x4C, 0x4C, 0xF1, 0x2A,
			0x16, 0x8B, 0xF0, 0xFD, 0x00, 0xF5, 0xDA, 0x24, 0xFA, 0xFD, 0x3E, 0xFD,
			0x12, 0xFC, 0xA1, 0x2F, 0xEA, 0x50, 0xA9, 0x96, 0xB1, 0xB9, 0xB9, 0x21,
			0x2E, 0x91, 0x84, 0xA3, 0xA5, 0xA7, 0xCB, 0x4B, 0x13, 0x08, 0x01, 0xC8,
			0x4D, 0xCD, 0x00, 0xD2, 0x24, 0x86, 0x69, 0xE8, 0xD0, 0xF4, 0x1C, 0xDD,
			0xEE, 0x10, 0xA5, 0x42, 0x15, 0xD3, 0x53, 0x0B, 0xB0, 0x6D, 0x0B, 0x81,
			0x3F, 0x44, 0x77, 0xB0, 0x87, 0xED, 0x9D, 0x4D, 0x58, 0xB6, 0x81, 0xA8,
			0xDF, 0x13, 0x63, 0x18, 0xC5, 0x3E, 0x97, 0x92, 0x39, 0xC3, 0xE1, 0x10,
			0xA6, 0x6D, 0xC3, 0xA5, 0x8A, 0xC5, 0x7D, 0x38, 0x76, 0x11, 0x9A, 0x6E,
			0xA0, 0xDB, 0x6D, 0x0A, 0x83, 0x5A, 0x9D, 0x96, 0xD8, 0xB1, 0x6B, 0x8E,
			0x1C, 0xC3, 0xD6, 0xF6, 0x3E, 0xE6, 0x66, 0x67, 0xD0, 0xDC, 0x5D, 0x43,
			0x6B, 0x7B, 0xF7, 0xAE, 0xDD, 0xDD, 0xD5, 0xCF, 0x0B, 0x01, 0xDE, 0xF8,
			0xA6, 0x7F, 0x72, 0xB1, 0xD5, 0x6F, 0x2D, 0xC3, 0x76, 0x51, 0x9D, 0x9C,
			0x11, 0xF1, 0xE5, 0xC1, 0xD3, 0x24, 0x81, 0x6D, 0xD9, 0x88, 0xF2, 0x54,
			0x0E, 0xCB, 0xCD, 0xD3, 0x88, 0xE9, 0x59, 0x8A, 0xDC, 0xD4, 0x50, 0xAB,
			0xD5, 0x50, 0x2E, 0x55, 0x11, 0xC7, 0x09, 0xB6, 0xB6, 0xD7, 0x51, 0x2E,
			0x57, 0xD0, 0xEB, 0x0E, 0xC5, 0x9A, 0x0F, 0x86, 0xCA, 0xA8, 0xD1, 0x67,
			0x6B, 0x79, 0x82, 0xC5, 0xB9, 0x05, 0x6C, 0x37, 0x77, 0xE0, 0x07, 0xB4,
			0xD2, 0xB6, 0xD8, 0x89, 0x24, 0x89, 0x60, 0x68, 0xF4, 0x1A, 0x54, 0x67,
			0x7A, 0x0C, 0xA0, 0x58, 0xA8, 0xC0, 0x71, 0x3C, 0x0C, 0x86, 0x5D, 0x24,
			0x49, 0x80, 0x30, 0x4C, 0x50, 0xF0, 0x8A, 0x70, 0x2D, 0x1D, 0xDD, 0xBD,
			0x3D, 0x6C, 0x6D, 0x5C, 0x46, 0xB5, 0x31, 0x83, 0xB9, 0x52, 0x05, 0xE7,
			0x2E, 0x9C, 0x41, 0x66, 0x16, 0x10, 0xC7, 0x43, 0x78, 0x16, 0x5D, 0x73,
			0x06, 0xDB, 0x74, 0xE5, 0xFE, 0x4E, 0x67, 0x4F, 0x3C, 0x45, 0xAF, 0xD7,
			0x13, 0xA6, 0xD5, 0x1B, 0x0D, 0x74, 0x7A, 0x3D, 0xAC, 0x2C, 0x1F, 0x46,
			0xBF, 0xD7, 0xC4, 0xE6, 0xE6, 0xEE, 0x6A, 0x6B, 0xFB, 0xD2, 0x8A, 0x76,
			0xC7, 0x9D, 0x77, 0xDD, 0x36, 0xE8, 0x07, 0x4F, 0x36, 0xDB, 0x4D, 0x24,
			0xD0, 0xE1, 0x94, 0x2A, 0x98, 0x9C, 0x9C, 0x42, 0xA9, 0x54, 0x44, 0xB3,
			0xB9, 0x07, 0xDB, 0xB1, 0x91, 0x1B, 0xBA, 0x18, 0x41, 0x5A, 0x75, 0xEA,
			0x71, 0x4E, 0xEE, 0x39, 0x06, 0x3C, 0xCF, 0x83, 0x65, 0xB9, 0xE8, 0x75,
			0xFB, 0x98, 0x9C, 0xAA, 0xCB, 0xBB, 0x6D, 0xBB, 0x98, 0x9C, 0x98, 0xC0,
			0xC6, 0xF6, 0x26, 0x82, 0xD0, 0x47, 0x30, 0xA4, 0xCF, 0x4E, 0x51, 0xF0,
			0x0A, 0x18, 0xFA, 0x43, 0x51, 0x0B, 0x9E, 0x38, 0x0A, 0x63, 0x44, 0x51,
			0x08, 0xC7, 0xB2, 0x44, 0x42, 0xE2, 0x2C, 0x41, 0xB5, 0x5A, 0x46, 0xA7,
			0xD3, 0x43, 0xC1, 0x75, 0x10, 0x25, 0x09, 0x0C, 0x8A, 0x7D, 0x98, 0x62,
			0x72, 0x6A, 0x1A, 0x7E, 0xBF, 0x8B, 0xBD, 0xCD, 0x4D, 0xEC, 0xEF, 0x6E,
			0x61, 0x72, 0x6E, 0x11, 0x27, 0x0F, 0x2F, 0xE3, 0x3B, 0xDF, 0x79, 0x0A,
			0xB9, 0x55, 0x40, 0x18, 0xF9, 0xB0, 0x8D, 0x1C, 0xFD, 0x7E, 0x1B, 0xAE,
			0xE3, 0x08, 0x30, 0xA3, 0x9D, 0xE2, 0x1C, 0xDD, 0x6E, 0x57, 0xEC, 0x58,
			0xB5, 0x5A, 0xC5, 0xA0, 0xDF, 0x13, 0xC9, 0x0E, 0xC2, 0x48, 0xDC, 0xF8,
			0xE4, 0xE4, 0xD4, 0xED, 0xDA, 0x1F, 0x7F, 0xF6, 0x6B, 0xF7, 0x05, 0x51,
			0xF8, 0xFE, 0x07, 0xBE, 0xF8, 0x39, 0x84, 0x71, 0x04, 0xA7, 0x58, 0x15,
			0x4E, 0x52, 0xC7, 0x69, 0x78, 0xE8, 0xEA, 0x68, 0x70, 0x1C, 0xCB, 0x41,
			0x92, 0xE7, 0x22, 0xFA, 0x5A, 0x92, 0xC2, 0x2D, 0x17, 0xC4, 0x30, 0x1A,
			0xA6, 0x2B, 0xFA, 0x5D, 0x29, 0x15, 0x71, 0xE5, 0xF2, 0x26, 0x0E, 0x1F,
			0x5E, 0x41, 0x1A, 0xA7, 0x08, 0xD3, 0x10, 0x99, 0x96, 0x23, 0xF6, 0x03,
			0xC4, 0x71, 0x88, 0xCB, 0xAB, 0x97, 0x61, 0xDA, 0x96, 0x48, 0x50, 0x10,
			0x84, 0xF2, 0xEE, 0xFB, 0x43, 0xE4, 0x49, 0x8A, 0x28, 0x8E, 0x10, 0x67,
			0x19, 0x56, 0x96, 0x96, 0x64, 0xC3, 0x51, 0x40, 0xDF, 0x1E, 0x89, 0x21,
			0x26, 0x71, 0x28, 0x1A, 0x06, 0x34, 0x74, 0x5A, 0x2D, 0x4C, 0xD4, 0x6A,
			0x98, 0x9C, 0x9D, 0x45, 0x14, 0xC5, 0xD8, 0xDB, 0xDB, 0x41, 0x63, 0x72,
			0x5A, 0x54, 0x6A, 0xD8, 0xEB, 0x61, 0xF5, 0xD5, 0xF3, 0xC8, 0x82, 0x21,
			0x7D, 0x30, 0xC2, 0x70, 0x20, 0xF6, 0x60, 0x30, 0xF0, 0x51, 0xAF, 0x4F,
			0xA2, 0x50, 0xAC, 0xA2, 0x3F, 0x18, 0x0A, 0x06, 0x19, 0x0E, 0xFA, 0xA8,
			0x14, 0x4B, 0x28, 0x95, 0x2A, 0x9F, 0xD6, 0xEE, 0xBD, 0xEF, 0xC1, 0x27,
			0xBB, 0xFD, 0xEE, 0x6D, 0xA7, 0x4E, 0x3D, 0x84, 0x38, 0xCD, 0xE0, 0xD0,
			0x62, 0x16, 0x3C, 0xD8, 0x8E, 0x23, 0xE8, 0x8D, 0xD4, 0xA3, 0x2F, 0xB3,
			0x6D, 0x07, 0x61, 0x10, 0x89, 0x78, 0x53, 0x67, 0x0D, 0xCB, 0x40, 0xBD,
			0x5A, 0xC3, 0x1B, 0x6F, 0xB9, 0x09, 0xF5, 0x72, 0x15, 0x3F, 0x79, 0xF1,
			0xA7, 0x68, 0xED, 0x75, 0x05, 0x98, 0x24, 0x71, 0x8C, 0x0C, 0xB1, 0x7C,
			0x9E, 0xA8, 0xD7, 0xD0, 0x6E, 0xB5, 0xC5, 0x46, 0x88, 0x71, 0x4A, 0x53,
			0x91, 0x02, 0x7A, 0x91, 0x34, 0x89, 0xC4, 0x95, 0x19, 0xBA, 0x0E, 0x53,
			0x33, 0xC5, 0xF0, 0x3A, 0xAE, 0x0B, 0x3F, 0x0C, 0x60, 0xB9, 0xB6, 0x18,
			0xE3, 0x3E, 0xB9, 0x66, 0x5A, 0x62, 0x7F, 0x28, 0xD2, 0x13, 0x13, 0x13,
			0x22, 0x8D, 0x51, 0x18, 0xC2, 0x8F, 0x42, 0x0C, 0x7C, 0x5F, 0x30, 0x09,
			0x99, 0x95, 0x25, 0x09, 0x06, 0xED, 0x36, 0xC2, 0xB0, 0x8B, 0xC9, 0x89,
			0x69, 0x91, 0xC6, 0x6E, 0x7F, 0x28, 0x67, 0x21, 0x3A, 0x1D, 0x0C, 0x06,
			0xD0, 0x0D, 0x1D, 0xA6, 0xAE, 0x23, 0x8B, 0xC4, 0xD8, 0x9E, 0xD6, 0x3E,
			0xF8, 0x91, 0x4F, 0xB7, 0x92, 0x24, 0xA9, 0x3D, 0xFE, 0xAD, 0x47, 0x91,
			0xEB, 0x26, 0x0A, 0xD5, 0x49, 0xE4, 0x5A, 0x0E, 0xC7, 0xB2, 0x95, 0xD8,
			0xEB, 0x3A, 0x0C, 0xD3, 0x80, 0x65, 0x3B, 0x42, 0x75, 0x82, 0x13, 0xAA,
			0x01, 0xF1, 0x40, 0xA5, 0x54, 0xC6, 0xB5, 0x4B, 0x8B, 0x38, 0x38, 0xB7,
			0x80, 0x2C, 0xD3, 0xD0, 0x6A, 0xB5, 0x85, 0x73, 0xE2, 0xBF, 0x73, 0x88,
			0x58, 0x73, 0xD0, 0x88, 0xF2, 0x00, 0x61, 0x18, 0x63, 0x18, 0x10, 0xC9,
			0x25, 0xE2, 0x59, 0xE8, 0xC3, 0xC9, 0x2D, 0x8B, 0x08, 0x90, 0xD0, 0x36,
			0xA7, 0xB1, 0xD4, 0x85, 0x48, 0x74, 0x97, 0x3A, 0xBD, 0x45, 0xAC, 0x88,
			0x1E, 0x04, 0x01, 0x2A, 0xD5, 0xAA, 0x10, 0x4B, 0x33, 0x0C, 0x0C, 0xBA,
			0x3D, 0x98, 0x8E, 0x8D, 0x30, 0x89, 0xC4, 0x75, 0x96, 0x4B, 0x45, 0x05,
			0xD2, 0x08, 0xBF, 0xD3, 0x4C, 0xD4, 0x8D, 0x73, 0x11, 0x94, 0x51, 0x6A,
			0xDB, 0x9D, 0x0E, 0x0A, 0x86, 0x25, 0xA0, 0xAC, 0xD7, 0xEF, 0xA3, 0xD1,
			0x68, 0x20, 0x4C, 0xC2, 0xB6, 0xF6, 0x89, 0x3F, 0xF8, 0x62, 0x4E, 0x11,
			0xFE, 0x8B, 0xAF, 0x7C, 0x11, 0x7E, 0x9C, 0xA2, 0xD2, 0x98, 0x46, 0x9C,
			0xD3, 0x98, 0x98, 0x30, 0x4C, 0x13, 0x05, 0xD7, 0x93, 0x49, 0xE8, 0x53,
			0x05, 0xA2, 0xE6, 0x8A, 0x13, 0x24, 0x4E, 0xA3, 0x52, 0xC5, 0xDB, 0x7F,
			0xF1, 0x76, 0x41, 0x7D, 0xBB, 0xFB, 0x7B, 0xD8, 0xDA, 0xDD, 0x11, 0xBF,
			0x92, 0x26, 0x29, 0x79, 0x82, 0x92, 0x4D, 0x83, 0x44, 0xAF, 0x91, 0xC0,
			0x73, 0x1D, 0x41, 0x7E, 0x3E, 0xED, 0x87, 0xFC, 0xAA, 0xCB, 0x3C, 0x19,
			0x9D, 0x38, 0x63, 0x0B, 0x8B, 0x7E, 0x5C, 0x83, 0x4E, 0x9C, 0x91, 0xE5,
			0xA2, 0x2E, 0x06, 0x17, 0xD6, 0x20, 0x04, 0x10, 0x88, 0xCB, 0x03, 0x25,
			0xA9, 0x80, 0x23, 0x12, 0x15, 0x86, 0xAE, 0xF4, 0xBC, 0xDF, 0x83, 0x67,
			0xDA, 0x8A, 0x60, 0x29, 0x2D, 0x99, 0x86, 0xFD, 0x76, 0x4B, 0x24, 0xD8,
			0xB0, 0x6C, 0x71, 0xDD, 0x9D, 0x76, 0x5B, 0x24, 0x35, 0x45, 0x8E, 0xED,
			0x8D, 0x4D, 0xD4, 0xAA, 0x55, 0x44, 0x44, 0xB0, 0xBF, 0xFF, 0x87, 0x5F,
			0xCE, 0x19, 0x95, 0x3D, 0xF4, 0x95, 0x2F, 0xA0, 0xD5, 0xE9, 0xC1, 0x72,
			0x8B, 0xD0, 0x3D, 0x0F, 0xB6, 0x65, 0x09, 0x01, 0x4A, 0x85, 0x82, 0x6C,
			0xB0, 0x50, 0x28, 0x21, 0x8C, 0xE8, 0x15, 0x0C, 0x71, 0x5D, 0x04, 0x37,
			0x8B, 0xD3, 0x33, 0x78, 0xE7, 0x5B, 0xDF, 0x2E, 0x81, 0x8F, 0x9F, 0xC6,
			0x22, 0x62, 0x9D, 0x76, 0x07, 0xAE, 0x63, 0xA0, 0x68, 0x1B, 0x30, 0x88,
			0xFB, 0x2D, 0x53, 0x22, 0x44, 0xBA, 0x22, 0x9E, 0x47, 0xEC, 0x86, 0x80,
			0x24, 0xE5, 0x32, 0x39, 0x67, 0x10, 0xC7, 0x82, 0x20, 0x83, 0x38, 0x45,
			0x4C, 0xC2, 0x20, 0x17, 0x60, 0xC4, 0x43, 0x52, 0xB4, 0xE9, 0xAA, 0x48,
			0x04, 0xEE, 0x83, 0xC4, 0x26, 0x47, 0x39, 0x87, 0x7C, 0xB6, 0x15, 0x1E,
			0x71, 0x89, 0x98, 0x32, 0x4D, 0xA4, 0x87, 0x51, 0x6A, 0x42, 0xDB, 0x41,
			0xC4, 0x92, 0xA9, 0xA8, 0x74, 0x7D, 0x73, 0x5D, 0x3C, 0x41, 0x14, 0x46,
			0x62, 0x4B, 0x68, 0xE3, 0x08, 0xAB, 0x85, 0x00, 0x96, 0x65, 0xE2, 0x2B,
			0x8F, 0x3C, 0x88, 0xED, 0xDD, 0x5D, 0x78, 0x85, 0x0A, 0xB4, 0x82, 0xAB,
			0x90, 0x94, 0x49, 0xE4, 0xE6, 0x4A, 0x94, 0x57, 0x2C, 0x95, 0xC4, 0x0D,
			0xDA, 0x36, 0x17, 0xA6, 0x14, 0x64, 0x98, 0x6E, 0xD4, 0x71, 0xC7, 0xDB,
			0xDF, 0xA1, 0x16, 0xE1, 0xC2, 0xA6, 0x89, 0x38, 0x0C, 0x11, 0xF8, 0x7D,
			0x74, 0xDA, 0x3B, 0x82, 0x17, 0xE8, 0xEF, 0xD5, 0x20, 0x7C, 0x36, 0x95,
			0x5A, 0x09, 0x4C, 0xCE, 0x91, 0xA4, 0x11, 0xA2, 0x28, 0x80, 0xE3, 0x39,
			0x28, 0x16, 0x4A, 0xF0, 0x68, 0xA8, 0xBA, 0x01, 0x82, 0x90, 0xB1, 0x85,
			0x8A, 0xA9, 0xB2, 0x5C, 0x97, 0xE8, 0x90, 0x78, 0x22, 0xA5, 0xEF, 0x64,
			0x90, 0x25, 0x10, 0x98, 0xF6, 0x24, 0x11, 0x69, 0xA1, 0x6D, 0x21, 0x91,
			0x53, 0xFA, 0x51, 0x4D, 0x79, 0x2C, 0xC7, 0xB4, 0xC4, 0x85, 0x13, 0x4F,
			0x50, 0x6D, 0x88, 0x47, 0x4D, 0xC3, 0x12, 0xF5, 0x13, 0x28, 0x27, 0x73,
			0x01, 0xDA, 0x7D, 0x7F, 0xF2, 0x88, 0x48, 0xC0, 0x57, 0xBF, 0xF6, 0x55,
			0x6C, 0x6C, 0xAE, 0xA3, 0x54, 0xA9, 0xC3, 0x2B, 0x95, 0x10, 0x65, 0x29,
			0xF4, 0x34, 0x83, 0xE5, 0xB9, 0xD0, 0x0D, 0xBA, 0xBC, 0x02, 0x74, 0x8D,
			0x22, 0xA5, 0x21, 0x8D, 0x13, 0x10, 0xD9, 0x97, 0x8B, 0x25, 0xBC, 0xFB,
			0x57, 0xEE, 0x80, 0xA5, 0x99, 0x32, 0x69, 0xBB, 0xD5, 0x42, 0xAB, 0xD5,
			0x42, 0x10, 0x76, 0x11, 0xC7, 0x3E, 0x82, 0x30, 0x84, 0xE5, 0x38, 0x08,
			0x43, 0x5F, 0xB8, 0x99, 0xD2, 0x38, 0xA6, 0x8C, 0xD8, 0x22, 0x84, 0x51,
			0x20, 0x06, 0xCE, 0xF3, 0x5C, 0x31, 0x7E, 0x74, 0x8D, 0x0B, 0xF3, 0x07,
			0x31, 0x33, 0xB5, 0x20, 0x44, 0xEB, 0x74, 0xF7, 0xE4, 0x60, 0x3A, 0x91,
			0xA2, 0x01, 0xE8, 0x06, 0x75, 0x99, 0x87, 0x31, 0x90, 0xA7, 0xE4, 0x2A,
			0x23, 0xD3, 0x5C, 0x38, 0x2D, 0x73, 0xA7, 0x04, 0x67, 0x26, 0x72, 0x83,
			0xEA, 0x64, 0x09, 0x43, 0xD2, 0x8C, 0xB0, 0x38, 0x16, 0xBB, 0x94, 0x84,
			0x31, 0xA8, 0x64, 0x8E, 0x61, 0x8A, 0x51, 0x75, 0x3D, 0x7A, 0x2F, 0x0D,
			0xDA, 0x7F, 0xF9, 0xEC, 0x5F, 0xE6, 0x46, 0x0E, 0x9C, 0xFA, 0xC6, 0xD7,
			0x71, 0x79, 0x63, 0x4D, 0xE0, 0x27, 0x5D, 0x5F, 0x4C, 0xF1, 0xCB, 0x32,
			0xC1, 0x01, 0x34, 0x80, 0xF4, 0xF9, 0x24, 0x80, 0x69, 0x68, 0x12, 0xA1,
			0x51, 0x2C, 0xCB, 0xA5, 0x32, 0xFE, 0xD5, 0xAF, 0xFE, 0x33, 0x24, 0x61,
			0x84, 0xED, 0xED, 0x4D, 0x09, 0x58, 0xC4, 0x6D, 0x21, 0x85, 0x1F, 0x0C,
			0x24, 0xF8, 0x60, 0x1C, 0x4F, 0x03, 0x48, 0x71, 0xE3, 0xE6, 0x07, 0x7D,
			0x5A, 0x62, 0x0D, 0xDB, 0x3B, 0x5B, 0x22, 0xBA, 0x14, 0x2F, 0x82, 0xAC,
			0x5A, 0xB5, 0x0E, 0xC3, 0xB4, 0x45, 0x12, 0x0E, 0x1D, 0x3A, 0x2C, 0x3A,
			0xDF, 0xEF, 0x0F, 0x10, 0x65, 0x4C, 0x9E, 0xA4, 0xC8, 0x72, 0xEE, 0x87,
			0xD0, 0xD9, 0x10, 0x75, 0x22, 0xDA, 0xA3, 0x2A, 0x90, 0x40, 0x9C, 0x47,
			0xE2, 0x0F, 0x50, 0x5A, 0x32, 0x44, 0x59, 0x82, 0x30, 0x49, 0x44, 0xDC,
			0xE3, 0x2C, 0x16, 0xAB, 0xCF, 0x98, 0x44, 0xCB, 0x35, 0xF9, 0x9D, 0x21,
			0xF5, 0xD0, 0xF7, 0xC5, 0xC0, 0x6A, 0x9F, 0xF9, 0xDC, 0x5F, 0x31, 0xBA,
			0xC4, 0xA9, 0xC7, 0xFE, 0x27, 0x2E, 0x5D, 0xBE, 0x04, 0xA7, 0xE0, 0x29,
			0xB4, 0xA7, 0xEB, 0xB0, 0x5C, 0x07, 0x45, 0xAF, 0x20, 0x14, 0x36, 0x19,
			0xFC, 0xF0, 0x65, 0x30, 0xBC, 0x4B, 0x84, 0x8A, 0xCC, 0xE4, 0xFC, 0xD3,
			0x77, 0xDE, 0x81, 0xB5, 0xD5, 0x55, 0x5C, 0xBA, 0xF4, 0x2A, 0xD2, 0x2C,
			0x13, 0x95, 0xA1, 0x4A, 0x31, 0x54, 0x4D, 0xB3, 0x10, 0x9B, 0x9B, 0x6B,
			0x58, 0x58, 0x58, 0xC4, 0xFE, 0x7E, 0x0B, 0x85, 0x42, 0x01, 0xC3, 0x61,
			0x5F, 0xBC, 0x89, 0x69, 0x9B, 0xE2, 0xA7, 0xE3, 0x90, 0xD1, 0x5C, 0x26,
			0x3A, 0x5E, 0x28, 0x14, 0x51, 0xAD, 0xD6, 0x51, 0xAD, 0xD5, 0x31, 0xD9,
			0x98, 0x92, 0x7B, 0x06, 0x61, 0x20, 0xFB, 0x11, 0x9D, 0x50, 0x69, 0x26,
			0x15, 0x6E, 0x8F, 0xB0, 0x01, 0x89, 0xC2, 0xBD, 0xF2, 0x1A, 0x8A, 0xBE,
			0x78, 0x28, 0x7A, 0x2D, 0x31, 0x7E, 0xFC, 0x3D, 0x17, 0x48, 0x4D, 0xD7,
			0x4A, 0xF7, 0x1B, 0x25, 0x8C, 0x40, 0xA8, 0x82, 0xA9, 0x18, 0x49, 0xED,
			0xCF, 0x1E, 0xF8, 0x46, 0x4E, 0xA4, 0xF7, 0xD8, 0xE3, 0xDF, 0xC2, 0xD9,
			0xF3, 0xE7, 0x64, 0x0D, 0x5B, 0x42, 0x4B, 0xA5, 0xAB, 0xE4, 0x0E, 0xAD,
			0xAF, 0x61, 0x12, 0xC4, 0xD0, 0x77, 0x87, 0x22, 0xFA, 0xBD, 0x6E, 0x17,
			0x33, 0x93, 0xD3, 0xB8, 0xF9, 0xBA, 0xE3, 0x58, 0xBD, 0xF4, 0x0A, 0xCE,
			0x9D, 0x3B, 0x23, 0x22, 0x55, 0x2A, 0x7A, 0x82, 0x19, 0x18, 0xCC, 0xD0,
			0x65, 0x5E, 0x59, 0xBB, 0x84, 0xA3, 0x47, 0x8F, 0xCA, 0xA1, 0x7B, 0xBD,
			0x2E, 0xBA, 0xFD, 0x0E, 0x6C, 0xD3, 0xC6, 0xD4, 0xCC, 0x14, 0xAE, 0xAC,
			0xAD, 0x49, 0x08, 0xCD, 0xF9, 0x1D, 0xDB, 0x91, 0x83, 0x50, 0xD5, 0x88,
			0x44, 0xA7, 0xA7, 0x66, 0xC5, 0x8F, 0xEF, 0x36, 0x5B, 0xF0, 0xA3, 0x00,
			0x09, 0xD5, 0x91, 0xEE, 0x92, 0xFF, 0xC8, 0x6D, 0x3D, 0x87, 0x26, 0xB6,
			0x88, 0xC1, 0xC5, 0x28, 0xD9, 0xC2, 0x37, 0xE6, 0x12, 0xA0, 0x8B, 0xBE,
			0xCB, 0xB5, 0x3A, 0x64, 0x1F, 0xC4, 0x02, 0xF4, 0x06, 0xC4, 0x1B, 0x74,
			0xC1, 0x4C, 0xC9, 0x85, 0x49, 0x08, 0xED, 0x73, 0x7F, 0xFE, 0x78, 0x4E,
			0x8A, 0x3D, 0xFA, 0xD8, 0x5F, 0xE1, 0xEC, 0x4F, 0xCF, 0x08, 0x75, 0x1D,
			0xB7, 0x20, 0x01, 0x06, 0x75, 0x9F, 0x5C, 0xA3, 0xA8, 0xE5, 0x39, 0x93,
			0x19, 0x06, 0xB4, 0x11, 0x90, 0x69, 0x54, 0x6B, 0xB8, 0xE1, 0xF0, 0x75,
			0xE8, 0xF7, 0xF6, 0x71, 0xE5, 0xCA, 0x2A, 0xF6, 0xF6, 0xB7, 0xD1, 0x6A,
			0x35, 0x65, 0xD3, 0x2B, 0x2B, 0xCB, 0x28, 0x78, 0x25, 0x09, 0x7B, 0xD7,
			0xD6, 0xD7, 0x30, 0x3B, 0x3B, 0x27, 0x52, 0xC4, 0xB8, 0x60, 0x18, 0x0C,
			0x51, 0x70, 0x5D, 0x01, 0x3C, 0xDB, 0xBB, 0x3B, 0x82, 0x06, 0x2B, 0x95,
			0x8A, 0xA0, 0x43, 0xC7, 0x72, 0x25, 0xB4, 0x9E, 0x98, 0x98, 0x94, 0x38,
			0x83, 0xA0, 0xC7, 0x75, 0x2B, 0x68, 0xEE, 0xEF, 0x23, 0x4D, 0x08, 0x6E,
			0xD5, 0xDA, 0x54, 0x09, 0x0E, 0x09, 0xD8, 0x46, 0x61, 0x39, 0xC3, 0x6D,
			0xEE, 0x5D, 0xCF, 0xA9, 0x08, 0x74, 0xB3, 0xCA, 0x38, 0x12, 0x85, 0x12,
			0x70, 0x89, 0x21, 0xD4, 0x35, 0x58, 0xBA, 0x23, 0x60, 0x88, 0x20, 0xCB,
			0xB4, 0x34, 0x68, 0xF7, 0x7F, 0xE9, 0x89, 0x9C, 0x9C, 0xFB, 0xD6, 0x53,
			0x4F, 0xE2, 0xB9, 0xE7, 0x9F, 0x13, 0xAA, 0x91, 0xD2, 0x34, 0x24, 0x14,
			0x3B, 0xD7, 0xA5, 0xFE, 0x17, 0x45, 0xA4, 0xE2, 0x28, 0x10, 0x3F, 0x6C,
			0x1A, 0x06, 0x5E, 0x77, 0xFC, 0x04, 0x22, 0xBF, 0x8F, 0xFD, 0xBD, 0x6D,
			0xB4, 0xDA, 0x4D, 0x39, 0xDC, 0xD6, 0xD6, 0x86, 0x60, 0xEE, 0xB5, 0x2B,
			0x97, 0xD1, 0xDA, 0x6F, 0xC9, 0xC1, 0x7E, 0xE9, 0x9D, 0xEF, 0x44, 0xBD,
			0xDE, 0xC0, 0x60, 0xD0, 0x47, 0xBB, 0xDD, 0x11, 0x6E, 0x71, 0x7B, 0xB4,
			0xD8, 0xBB, 0xCD, 0x5D, 0x21, 0x30, 0x5F, 0xD4, 0x79, 0x12, 0x80, 0xA8,
			0xB1, 0x24, 0xB9, 0x41, 0x47, 0x02, 0x97, 0xC5, 0xC5, 0x65, 0xB1, 0xDC,
			0xFB, 0xED, 0xF6, 0x48, 0xE7, 0x55, 0x5E, 0x92, 0x86, 0x34, 0x0E, 0x63,
			0xE8, 0x96, 0x21, 0xDA, 0x01, 0x23, 0x17, 0xC9, 0xD0, 0x61, 0x8A, 0x5D,
			0xA1, 0x6A, 0x84, 0x51, 0xC8, 0xD4, 0x88, 0xC4, 0x14, 0x24, 0x00, 0x53,
			0x76, 0xB4, 0x6D, 0x54, 0x39, 0x1A, 0x5A, 0x4B, 0x07, 0xB4, 0xCF, 0xFF,
			0x8F, 0x27, 0x73, 0xEA, 0xDF, 0x13, 0x4F, 0x3E, 0x81, 0xEF, 0x9E, 0xFE,
			0x91, 0x58, 0x73, 0x8B, 0xE2, 0xEB, 0x2A, 0x14, 0x48, 0x5D, 0x17, 0xA8,
			0x4A, 0x3D, 0x4C, 0x33, 0x49, 0x42, 0x1C, 0x59, 0x39, 0x0C, 0x33, 0x8F,
			0x71, 0x65, 0xFD, 0x22, 0x9A, 0xCD, 0x4D, 0xC5, 0x3D, 0xDB, 0x45, 0xBD,
			0x3E, 0x81, 0xC6, 0x44, 0x05, 0x3F, 0x79, 0xF6, 0xC7, 0x58, 0x7D, 0xF5,
			0xA2, 0x70, 0xF9, 0xE0, 0xD2, 0x12, 0xEE, 0xF8, 0x95, 0x77, 0xE1, 0xE5,
			0x57, 0x5E, 0x16, 0x71, 0xA5, 0x7F, 0x27, 0xC6, 0x28, 0x95, 0xCB, 0x92,
			0x4D, 0xDA, 0xD9, 0xD9, 0xB9, 0x0A, 0x71, 0xE7, 0xE6, 0x16, 0xB0, 0xD7,
			0x6C, 0x8A, 0x27, 0xA1, 0x08, 0x5F, 0x7F, 0xFD, 0x0D, 0x98, 0x9E, 0x99,
			0xC5, 0xD4, 0xD4, 0xB4, 0x24, 0x5B, 0x78, 0x3D, 0x11, 0xA1, 0x21, 0x2E,
			0x5A, 0x01, 0x9F, 0x38, 0x4D, 0x11, 0xF8, 0x03, 0x84, 0x49, 0x30, 0x4A,
			0xBD, 0xF1, 0x37, 0x45, 0x14, 0x72, 0x99, 0x49, 0x12, 0x12, 0x9D, 0x36,
			0x83, 0xEB, 0xD0, 0xED, 0x12, 0xDE, 0xE7, 0x29, 0x33, 0x47, 0x80, 0xF6,
			0xE5, 0x87, 0x9F, 0xCE, 0x49, 0xD9, 0x27, 0xFF, 0xFA, 0x29, 0x3C, 0xF1,
			0xA3, 0xEF, 0xC1, 0xA6, 0x85, 0x25, 0x1D, 0x6D, 0x0B, 0xAE, 0xE3, 0xCA,
			0xC1, 0x69, 0xD0, 0xE8, 0x09, 0xE8, 0xE7, 0xAF, 0x5B, 0x3A, 0x04, 0xCF,
			0x34, 0xD1, 0x6C, 0x6E, 0x61, 0x7D, 0x63, 0x4D, 0xFC, 0x3B, 0x45, 0x9C,
			0x8B, 0x31, 0x9A, 0x63, 0x54, 0xF8, 0xD0, 0x83, 0x7F, 0x8E, 0xCB, 0x97,
			0x2E, 0x09, 0x97, 0xDE, 0x72, 0xEB, 0x2F, 0xE2, 0x2D, 0x6F, 0xB9, 0x15,
			0x2F, 0xBE, 0xF4, 0x22, 0x62, 0x26, 0x29, 0x92, 0x14, 0xD3, 0x53, 0x53,
			0x62, 0x5B, 0xBE, 0xF0, 0x85, 0x2F, 0x88, 0x0B, 0xEC, 0x74, 0x3A, 0xB2,
			0xCE, 0x0D, 0x27, 0x4E, 0x48, 0x46, 0x97, 0x1E, 0x87, 0x61, 0xEC, 0xCC,
			0xF4, 0x1C, 0x96, 0x97, 0xAF, 0xC5, 0xC4, 0xE4, 0x24, 0x1A, 0x13, 0x2A,
			0xE7, 0xD0, 0x6E, 0xB7, 0x85, 0xD3, 0xC8, 0x12, 0x49, 0x8E, 0x6A, 0x86,
			0xB2, 0x37, 0xB4, 0x23, 0xC4, 0x02, 0xBE, 0x1F, 0x21, 0x8C, 0x87, 0xC8,
			0x33, 0x7A, 0x1D, 0x13, 0x96, 0xAE, 0x54, 0x59, 0x11, 0x81, 0x18, 0x22,
			0x16, 0x95, 0x48, 0xA3, 0x50, 0x08, 0xA2, 0x7D, 0xE5, 0xE1, 0xA7, 0x73,
			0x6E, 0xFE, 0xBB, 0x4F, 0x7F, 0x0F, 0xDF, 0x7A, 0xFA, 0x29, 0x94, 0x2A,
			0x15, 0x11, 0x35, 0xD1, 0xB1, 0x71, 0xD6, 0x27, 0x8E, 0x25, 0x9B, 0xB3,
			0x34, 0x33, 0x8B, 0xC3, 0x07, 0x0F, 0xA2, 0xB9, 0xBB, 0x23, 0xE2, 0x4B,
			0x4A, 0xAF, 0x1C, 0xBE, 0x66, 0xE4, 0xE6, 0x22, 0xB8, 0xB6, 0x85, 0x42,
			0xC1, 0xC6, 0xDA, 0xFA, 0x15, 0x3C, 0xFF, 0xC2, 0x69, 0x54, 0xCA, 0x65,
			0x71, 0x8D, 0xE5, 0x4A, 0x19, 0xC5, 0x32, 0x6D, 0x82, 0x07, 0xBF, 0x3F,
			0x90, 0xC3, 0xEF, 0xED, 0xED, 0xE1, 0xA9, 0xA7, 0x9E, 0x12, 0x97, 0x44,
			0x1B, 0x44, 0x49, 0x39, 0x79, 0xE2, 0xA4, 0xA8, 0x0E, 0xA5, 0x81, 0x40,
			0x8B, 0xEB, 0xCF, 0xCE, 0x2C, 0xCA, 0xE1, 0x1B, 0x8D, 0x3A, 0x2A, 0xE5,
			0x0A, 0x9A, 0xCD, 0x7D, 0xB1, 0xE8, 0x14, 0x63, 0xAA, 0x52, 0x18, 0x2B,
			0xEC, 0xCF, 0xDC, 0x05, 0xBD, 0x12, 0x25, 0x56, 0x88, 0x91, 0xA7, 0xA2,
			0x96, 0x49, 0x14, 0x4A, 0x9E, 0x81, 0x1A, 0x20, 0x12, 0xA1, 0x8D, 0x20,
			0x78, 0xC6, 0x6C, 0x75, 0x0E, 0xED, 0xE1, 0x47, 0x7E, 0x90, 0x53, 0x24,
			0xBE, 0xF7, 0xF4, 0xF7, 0xF0, 0xD8, 0x77, 0x9F, 0x10, 0x43, 0xE1, 0x7A,
			0x25, 0x71, 0x4B, 0x02, 0x43, 0x47, 0xD9, 0x1B, 0x42, 0xE2, 0x5B, 0x8E,
			0x1D, 0x47, 0x9E, 0x04, 0x58, 0xDB, 0x58, 0x07, 0x01, 0x1E, 0x39, 0x46,
			0xA4, 0x25, 0x0B, 0x32, 0xD8, 0x09, 0x02, 0xE8, 0x5A, 0x82, 0x38, 0x51,
			0xE1, 0x2E, 0xF5, 0xF9, 0xC5, 0xB3, 0x2F, 0x08, 0x90, 0xB9, 0xFE, 0xFA,
			0xEB, 0xC5, 0xA6, 0xEC, 0xEF, 0xED, 0x61, 0x67, 0x6B, 0x1B, 0x6B, 0x6B,
			0x6B, 0xC2, 0xFD, 0x73, 0xE7, 0xCE, 0x89, 0x3A, 0xBC, 0xE1, 0x4D, 0x6F,
			0x14, 0x02, 0xAC, 0xAF, 0x6D, 0x60, 0x63, 0x63, 0x5D, 0x36, 0x4A, 0xBB,
			0x30, 0x37, 0xBB, 0x88, 0x03, 0x07, 0x96, 0x84, 0x78, 0x93, 0x93, 0x13,
			0x02, 0x9D, 0x99, 0x54, 0x21, 0xFC, 0x64, 0x44, 0x98, 0xA4, 0x14, 0xED,
			0x44, 0xA0, 0x34, 0xDF, 0xC5, 0x1C, 0x18, 0x74, 0xD9, 0xB6, 0x78, 0x2D,
			0x9E, 0x9E, 0xC4, 0x61, 0x84, 0xCA, 0x5A, 0x84, 0xF8, 0x7E, 0x21, 0x88,
			0x09, 0x5D, 0x33, 0xA0, 0x7D, 0xF5, 0xD4, 0x0F, 0x73, 0xFA, 0xEE, 0xEF,
			0xFD, 0xF0, 0x07, 0xF8, 0xE6, 0x77, 0x9E, 0x10, 0x98, 0xC9, 0xC5, 0x18,
			0x07, 0xF0, 0x50, 0x94, 0x06, 0x12, 0xE0, 0xC8, 0x81, 0x25, 0xCC, 0x4F,
			0x32, 0x9D, 0xDD, 0xC6, 0xAB, 0xAF, 0x5E, 0xC4, 0x81, 0xA5, 0x15, 0x2C,
			0x2E, 0x2E, 0x0A, 0x07, 0x95, 0x0F, 0x57, 0x78, 0x81, 0x49, 0x4A, 0x12,
			0xC5, 0x1F, 0x0E, 0x44, 0x5F, 0xF7, 0xF6, 0x77, 0x25, 0x9B, 0x3B, 0x31,
			0xD1, 0x90, 0x08, 0x6E, 0x10, 0x04, 0xD8, 0x58, 0x5F, 0x97, 0x7B, 0x8E,
			0x1F, 0x3F, 0x8E, 0x5A, 0xAD, 0x8E, 0x4E, 0xB7, 0xCB, 0x74, 0x26, 0xFC,
			0x41, 0x80, 0x2C, 0x05, 0x0A, 0x05, 0x57, 0xE6, 0x22, 0x91, 0x38, 0xEF,
			0xA1, 0x95, 0xEB, 0xC4, 0x2B, 0xB0, 0x0E, 0x61, 0x1B, 0x16, 0x86, 0x41,
			0xA4, 0x22, 0x49, 0xB2, 0x95, 0x0A, 0xAB, 0xEB, 0x92, 0x4B, 0x1C, 0x0C,
			0x09, 0xBE, 0x98, 0x48, 0xE5, 0xF7, 0xAC, 0x8D, 0x18, 0x92, 0x95, 0xA6,
			0xFB, 0xA3, 0xA1, 0x1F, 0xE3, 0x87, 0x24, 0x24, 0xC1, 0x22, 0x41, 0x8B,
			0x42, 0x00, 0x4A, 0xC0, 0xB3, 0xA7, 0x9F, 0xC5, 0x37, 0xFF, 0xFA, 0x09,
			0x41, 0x5E, 0xF4, 0xC5, 0xE4, 0xBC, 0xC2, 0xDB, 0x29, 0x6A, 0xE5, 0x0A,
			0x4E, 0x5E, 0x73, 0x2D, 0xF6, 0x5B, 0xBB, 0xE8, 0xB4, 0x5B, 0xD8, 0xD9,
			0xD9, 0xC5, 0xEB, 0x6F, 0xF9, 0x05, 0x31, 0x72, 0xE4, 0xF4, 0x70, 0x30,
			0x90, 0xBA, 0x01, 0xAD, 0x2F, 0x5D, 0xCB, 0xFA, 0xFA, 0x1A, 0x06, 0x83,
			0x1E, 0x0E, 0x1C, 0x5C, 0x84, 0x1F, 0xFA, 0x78, 0xE9, 0xCC, 0x19, 0xA4,
			0x03, 0x95, 0xA8, 0x18, 0xE6, 0x99, 0x64, 0x6D, 0xAA, 0xF5, 0xBA, 0x78,
			0x07, 0x26, 0x5F, 0x18, 0xBA, 0x3A, 0xB6, 0x05, 0x66, 0xA3, 0x59, 0x39,
			0xA2, 0x11, 0x2E, 0x16, 0x4B, 0xB8, 0x70, 0xE1, 0x02, 0x2E, 0x5D, 0xBE,
			0x88, 0x99, 0x99, 0x19, 0xCC, 0xCF, 0x2D, 0x0A, 0x3E, 0x70, 0x99, 0xA5,
			0x36, 0x6D, 0xC9, 0xEA, 0x04, 0xBE, 0x2F, 0x35, 0x02, 0xE5, 0xAA, 0x55,
			0x80, 0x45, 0x83, 0x4C, 0x95, 0x8D, 0x29, 0xFA, 0xA3, 0xCA, 0x14, 0x63,
			0x15, 0x1E, 0x9C, 0x5C, 0x17, 0x00, 0x45, 0x09, 0x31, 0x34, 0x51, 0x5D,
			0xED, 0x91, 0xAF, 0x3D, 0x93, 0x93, 0xDB, 0xA7, 0x9F, 0x3F, 0x8D, 0xC7,
			0x9E, 0xFC, 0x86, 0xC4, 0x00, 0x9E, 0x57, 0x51, 0x7E, 0x94, 0x30, 0x34,
			0x4E, 0x70, 0xF2, 0xE8, 0x31, 0x54, 0x3C, 0x1B, 0x9B, 0xDB, 0x1B, 0xB8,
			0xF8, 0xEA, 0xCB, 0x12, 0xAB, 0xBF, 0xF1, 0x4D, 0xB7, 0x5F, 0xF5, 0xB3,
			0x4C, 0x37, 0xF3, 0xF0, 0xF4, 0xFD, 0x51, 0xE4, 0xC3, 0xB0, 0x72, 0xB4,
			0xDB, 0x2D, 0x38, 0x8E, 0x8D, 0x43, 0x87, 0x0F, 0xE3, 0xD9, 0x67, 0x9E,
			0xC1, 0x15, 0x82, 0xAC, 0x5C, 0x43, 0xA0, 0x6B, 0x38, 0x78, 0xF8, 0x90,
			0x10, 0x2E, 0x4D, 0x32, 0x51, 0x03, 0xCE, 0xC7, 0xBF, 0x49, 0x8C, 0x46,
			0x7D, 0x4A, 0xF2, 0x06, 0xCC, 0x0D, 0x10, 0x23, 0x7C, 0xFF, 0x07, 0xDF,
			0x91, 0x8C, 0xF4, 0xEC, 0xCC, 0x3C, 0xA6, 0xA7, 0x67, 0x50, 0x2B, 0x97,
			0x60, 0xD8, 0x0E, 0xF2, 0x8C, 0x59, 0x67, 0xE2, 0x02, 0x95, 0x7F, 0x90,
			0x78, 0x61, 0xC4, 0x79, 0x4A, 0x2D, 0xD5, 0x81, 0xC4, 0x88, 0xFC, 0x40,
			0x24, 0x99, 0x36, 0x85, 0x48, 0x82, 0xAE, 0x9C, 0xDE, 0x82, 0xEB, 0xF1,
			0xA5, 0xFD, 0xC5, 0x57, 0xBF, 0x2F, 0x5E, 0xE0, 0xCC, 0x8B, 0x67, 0xF1,
			0x97, 0xDF, 0x78, 0x18, 0x9A, 0x6E, 0xC2, 0x29, 0xD7, 0x25, 0xE9, 0xC0,
			0x0C, 0xCB, 0x42, 0x7D, 0x0A, 0x33, 0x13, 0x35, 0x04, 0x41, 0x1F, 0x5B,
			0x5B, 0x9B, 0x78, 0xFE, 0x85, 0x67, 0xB1, 0xBC, 0x74, 0x18, 0xB7, 0xDF,
			0xFE, 0x4B, 0x02, 0x6A, 0x06, 0xFD, 0x8E, 0xD4, 0xF3, 0xC8, 0x39, 0x1A,
			0x99, 0x42, 0xD1, 0x41, 0xB7, 0xD7, 0x96, 0x78, 0x81, 0xAA, 0xB5, 0xB8,
			0x78, 0x40, 0x28, 0xFD, 0xF9, 0x3F, 0xFB, 0x6F, 0xC2, 0xA5, 0x37, 0xDF,
			0xFE, 0x56, 0xF9, 0x7E, 0x6D, 0x6D, 0xFD, 0xAA, 0xB8, 0xCE, 0xCD, 0xCE,
			0x0A, 0xCC, 0xF5, 0x8A, 0x45, 0x78, 0x4E, 0x59, 0xB0, 0x88, 0x02, 0x3C,
			0x31, 0x5E, 0x38, 0xF3, 0x9C, 0x14, 0x50, 0xAE, 0x3F, 0x7A, 0x1C, 0xF3,
			0x0B, 0x8B, 0xB0, 0x4D, 0x1D, 0xA5, 0x72, 0x05, 0x05, 0xAF, 0x2E, 0xF8,
			0x80, 0x63, 0xEC, 0xDE, 0x58, 0x0F, 0xA0, 0x41, 0x64, 0xDA, 0x8B, 0x81,
			0x12, 0x89, 0x98, 0xC5, 0xAA, 0x9E, 0xC0, 0xDF, 0xE9, 0x01, 0x98, 0xCF,
			0x20, 0x63, 0xD5, 0x2B, 0x85, 0xF6, 0xE8, 0xD7, 0x9F, 0x15, 0xEF, 0xF9,
			0x37, 0xA7, 0x4F, 0xE3, 0xD1, 0x6F, 0x9E, 0x92, 0xD0, 0xD7, 0x2E, 0x37,
			0xE8, 0x02, 0x30, 0x5D, 0xA9, 0x61, 0xAE, 0x56, 0x47, 0xAF, 0xD7, 0x44,
			0x73, 0x8F, 0xFE, 0x79, 0x1F, 0x17, 0x2E, 0x9C, 0xC7, 0xFC, 0xFC, 0x02,
			0x6E, 0xBF, 0xFD, 0x6D, 0x82, 0xA8, 0x94, 0x21, 0x4A, 0x60, 0xEA, 0x2A,
			0xF4, 0x94, 0x7C, 0x35, 0x72, 0x29, 0x60, 0x12, 0x3C, 0xF1, 0xC5, 0x0D,
			0x5C, 0x78, 0xE5, 0x15, 0xCC, 0xCE, 0xCC, 0x60, 0x66, 0x66, 0x56, 0x54,
			0x77, 0x6B, 0x7B, 0x4B, 0xC4, 0x91, 0x6A, 0x40, 0x22, 0x14, 0x8A, 0x25,
			0xF9, 0x3B, 0x62, 0xDA, 0xCD, 0x71, 0x45, 0x77, 0xBB, 0xBD, 0x2E, 0x5E,
			0x7E, 0xF9, 0x65, 0x5C, 0xB8, 0xF0, 0x32, 0x8E, 0x5C, 0x7B, 0x14, 0x07,
			0x97, 0x56, 0x50, 0xAB, 0x57, 0xD0, 0xA8, 0x35, 0x50, 0x2A, 0x4E, 0x8A,
			0xA1, 0x24, 0x11, 0x49, 0x00, 0x0E, 0x39, 0x24, 0xE3, 0x8B, 0x51, 0x71,
			0x45, 0xEC, 0x83, 0x49, 0x43, 0xAE, 0xD4, 0x83, 0x49, 0x58, 0x56, 0x96,
			0x48, 0x5C, 0x66, 0xA4, 0xA5, 0xA4, 0xF7, 0xE8, 0xD7, 0x9F, 0xCB, 0x99,
			0x02, 0x3B, 0x7B, 0xE6, 0x0C, 0x1E, 0x7E, 0xF4, 0x21, 0x40, 0x37, 0x61,
			0x17, 0x6B, 0x92, 0xA1, 0x79, 0xCD, 0xCA, 0xB5, 0x08, 0x7A, 0x2D, 0xAC,
			0x6D, 0xAC, 0x22, 0xCF, 0x13, 0xAC, 0xAF, 0x6F, 0x08, 0xDA, 0xA3, 0xDF,
			0x7F, 0xC3, 0x1B, 0xDE, 0x8C, 0x7A, 0x6D, 0x42, 0x96, 0x19, 0x0E, 0x07,
			0x12, 0xAD, 0x11, 0xBD, 0x71, 0x21, 0xBA, 0x69, 0x2E, 0x46, 0x5D, 0xA3,
			0x38, 0x53, 0x94, 0x77, 0xF7, 0x9A, 0xE2, 0xFF, 0x4B, 0xC5, 0xA2, 0x88,
			0xAD, 0xE4, 0x01, 0x5C, 0x57, 0xA2, 0x40, 0xF1, 0xFB, 0xFD, 0x81, 0xDC,
			0xCB, 0x00, 0x85, 0x1B, 0xA4, 0x0D, 0x22, 0x41, 0x2E, 0x5E, 0xBC, 0x88,
			0xE7, 0x4E, 0xFF, 0x08, 0x37, 0x9E, 0xB8, 0x09, 0x07, 0x0F, 0x1C, 0x92,
			0x6C, 0xF5, 0xC4, 0x64, 0x03, 0x13, 0x8D, 0x45, 0x1C, 0x3C, 0xB0, 0x2C,
			0x78, 0x81, 0xC0, 0x89, 0x84, 0xE0, 0x81, 0x78, 0x0F, 0xDD, 0x33, 0x0F,
			0x3F, 0x1C, 0xFA, 0xF0, 0xE3, 0x81, 0x44, 0x8F, 0x34, 0xBA, 0x9C, 0xDF,
			0xD4, 0xB9, 0xB7, 0x58, 0x82, 0x32, 0x32, 0x49, 0x7B, 0xE4, 0xD4, 0x33,
			0xA2, 0x02, 0xE7, 0xCF, 0xBF, 0x84, 0x87, 0xBE, 0xF6, 0x25, 0xC0, 0xB0,
			0x61, 0x78, 0x14, 0x31, 0x17, 0x0B, 0xD5, 0x0A, 0xF6, 0x9A, 0x1B, 0x02,
			0x84, 0x68, 0xD4, 0x36, 0xB7, 0xB6, 0xE4, 0xD0, 0xF3, 0xF3, 0x73, 0xC2,
			0xD9, 0xE5, 0xA5, 0x65, 0x09, 0x97, 0x39, 0x31, 0xAB, 0xBC, 0x92, 0xD4,
			0x74, 0x54, 0x50, 0x43, 0x77, 0xCA, 0xB1, 0xBF, 0xBF, 0x2F, 0xE2, 0x48,
			0x7D, 0x63, 0x78, 0x4A, 0xE3, 0x43, 0x15, 0x48, 0xD2, 0x18, 0x96, 0x63,
			0xC3, 0x95, 0x42, 0x26, 0x33, 0x40, 0x0A, 0x98, 0xD0, 0x75, 0xF1, 0x30,
			0x34, 0x94, 0x49, 0x9C, 0xE0, 0xCC, 0xD9, 0x33, 0x78, 0xE5, 0x95, 0xF3,
			0x98, 0x9A, 0x9E, 0xC6, 0xF1, 0x63, 0xAF, 0x41, 0xA5, 0x52, 0xC5, 0x81,
			0x83, 0x07, 0xE0, 0xB9, 0x55, 0x5C, 0x77, 0xED, 0x31, 0x14, 0x8B, 0x65,
			0x71, 0x97, 0x44, 0x94, 0x04, 0x49, 0x44, 0x9A, 0x54, 0x35, 0xC6, 0x21,
			0x84, 0xC2, 0xCC, 0x07, 0x70, 0x5E, 0x7A, 0x2B, 0xE6, 0x39, 0x09, 0xDC,
			0x18, 0x25, 0xAA, 0x9C, 0x64, 0x0E, 0xED, 0xC1, 0x2F, 0x7F, 0x27, 0x67,
			0x9C, 0x7E, 0xF9, 0xCA, 0x2A, 0xBE, 0x7C, 0xEA, 0x21, 0xC0, 0x24, 0x01,
			0x0A, 0x12, 0x77, 0xBB, 0x48, 0x11, 0x0C, 0xDA, 0x12, 0x4E, 0x52, 0x05,
			0x0A, 0xC5, 0x02, 0x0E, 0xAF, 0x5C, 0x2B, 0x9B, 0x20, 0xE5, 0xA9, 0x6B,
			0xB4, 0xD0, 0x22, 0xBA, 0xCC, 0xF1, 0x3B, 0x8E, 0x84, 0xB4, 0xF4, 0xBB,
			0x9D, 0x6E, 0x07, 0x51, 0x1C, 0xCA, 0xF7, 0xD4, 0x69, 0x46, 0x88, 0xE4,
			0xC2, 0x18, 0xF5, 0x95, 0x2B, 0x15, 0xE1, 0x18, 0x8D, 0x13, 0xD7, 0x27,
			0x11, 0x09, 0x91, 0x69, 0xB8, 0xC8, 0x3D, 0x72, 0x67, 0x73, 0x73, 0x4B,
			0x6A, 0x0B, 0x9C, 0x83, 0xE9, 0xF2, 0xEB, 0x8E, 0x1E, 0xC5, 0xDC, 0xEC,
			0x1C, 0xE6, 0xE6, 0xE6, 0xE0, 0x79, 0x65, 0xCC, 0xCF, 0x1E, 0xC4, 0xD2,
			0xD2, 0x61, 0xB9, 0x97, 0x2E, 0x97, 0x48, 0x91, 0x49, 0x96, 0x20, 0x18,
			0xCA, 0x9E, 0x78, 0x40, 0x29, 0xBA, 0x64, 0x39, 0xE2, 0x24, 0x42, 0x24,
			0x39, 0x00, 0x62, 0x88, 0x5C, 0x31, 0x8E, 0xD5, 0xEE, 0x07, 0xBE, 0xF8,
			0x78, 0x4E, 0x2E, 0x30, 0x67, 0xF6, 0xC8, 0xD7, 0x4F, 0x81, 0x65, 0x8B,
			0x9C, 0xA9, 0x6F, 0x4D, 0x87, 0xDF, 0x6A, 0xA3, 0xD7, 0xDE, 0x45, 0xBF,
			0xBB, 0x87, 0x89, 0x46, 0x03, 0xF3, 0xF3, 0xF3, 0x58, 0x5E, 0xA2, 0x05,
			0x67, 0xBD, 0x30, 0x41, 0xA7, 0xD3, 0x42, 0xA7, 0xDB, 0x12, 0x1F, 0x3D,
			0x33, 0x33, 0x25, 0x70, 0x93, 0x6E, 0x93, 0x81, 0xCF, 0x70, 0x30, 0x94,
			0x8D, 0x0D, 0xFC, 0xA1, 0xB8, 0x49, 0x42, 0x72, 0x8A, 0x2F, 0x03, 0x1D,
			0x65, 0xA5, 0x53, 0x91, 0x18, 0xC2, 0x53, 0x6E, 0x9E, 0x1B, 0x66, 0x06,
			0x87, 0x28, 0x91, 0x87, 0xDD, 0xDD, 0xDD, 0x91, 0xBE, 0x01, 0xA9, 0x48,
			0xA5, 0x29, 0x5E, 0x7C, 0xF1, 0x05, 0x14, 0xCA, 0x25, 0xBC, 0xFE, 0xE6,
			0xD7, 0x4B, 0x70, 0xC6, 0xDF, 0x18, 0x7B, 0x1C, 0x3F, 0x76, 0x93, 0x60,
			0x09, 0xA5, 0xD7, 0x54, 0x83, 0x44, 0x98, 0xD3, 0xED, 0x76, 0xE4, 0xE0,
			0x8C, 0x20, 0x99, 0xA7, 0x90, 0x0D, 0xD0, 0x1F, 0x66, 0x39, 0x06, 0xC3,
			0x0E, 0x86, 0x3E, 0x13, 0x33, 0x06, 0xB4, 0xCF, 0x3C, 0xF0, 0x58, 0x4E,
			0xB1, 0xB9, 0x7C, 0xF9, 0x32, 0xBE, 0xFF, 0xCC, 0xF7, 0x11, 0x64, 0x09,
			0xAC, 0x82, 0x27, 0xED, 0x27, 0xBD, 0xBD, 0x0E, 0xFA, 0xAD, 0x6D, 0xF8,
			0xFD, 0x7D, 0x1C, 0x3A, 0x74, 0x48, 0x12, 0x1B, 0xAC, 0x03, 0x56, 0x2B,
			0x0D, 0xB1, 0xC0, 0xED, 0x4E, 0x13, 0x9D, 0xEE, 0xBE, 0x88, 0x17, 0x97,
			0xA2, 0x44, 0x10, 0x15, 0x4A, 0x54, 0xA6, 0xEB, 0x72, 0x70, 0xA6, 0xA3,
			0xC9, 0x71, 0xC2, 0x4E, 0x82, 0x8F, 0x7A, 0xAD, 0x0E, 0xD7, 0xB6, 0x05,
			0x68, 0xD1, 0x3B, 0xB8, 0xCC, 0x3E, 0x31, 0x5B, 0x64, 0x1A, 0xE8, 0xEC,
			0xB7, 0x84, 0x18, 0xBC, 0x8E, 0x81, 0x11, 0x73, 0x02, 0x24, 0x0A, 0x8D,
			0xEF, 0xB9, 0x73, 0x3F, 0xC5, 0xFE, 0x5E, 0x13, 0xAF, 0x7D, 0xED, 0x6B,
			0x31, 0x39, 0x39, 0x2B, 0x87, 0x9B, 0x5F, 0x98, 0xC7, 0x75, 0xD7, 0x9E,
			0xC0, 0xC2, 0xFC, 0xA2, 0x24, 0x42, 0x78, 0x78, 0xA5, 0x02, 0xAC, 0x0D,
			0x76, 0xB1, 0xB9, 0xB9, 0x0E, 0xC7, 0x35, 0xE1, 0x07, 0x3E, 0x32, 0x86,
			0xC9, 0x62, 0x0C, 0x69, 0x14, 0x59, 0x45, 0xEA, 0xC0, 0x67, 0x5B, 0xCD,
			0xDD, 0xBF, 0xF3, 0x07, 0x39, 0x75, 0xA5, 0xDB, 0xE9, 0x48, 0x5F, 0x4E,
			0x4C, 0x1C, 0xE0, 0xB2, 0x08, 0x12, 0xC0, 0x1F, 0x0C, 0x30, 0x68, 0x6F,
			0x23, 0xF2, 0x7B, 0x78, 0xCD, 0xF1, 0x13, 0x42, 0x80, 0x5A, 0xB5, 0x21,
			0x65, 0x25, 0x26, 0x28, 0xF6, 0xF7, 0x77, 0x91, 0x66, 0x4C, 0x7A, 0xE6,
			0xE8, 0x74, 0xDB, 0x68, 0x77, 0x3B, 0xB2, 0x09, 0x1E, 0x98, 0x38, 0x9E,
			0x83, 0x9F, 0xA9, 0xF3, 0x24, 0xD2, 0xF8, 0x37, 0x1E, 0x98, 0xC8, 0x4D,
			0xAC, 0xB7, 0xC4, 0xB2, 0x8C, 0xF5, 0x54, 0x4E, 0x5F, 0xB9, 0xCE, 0x45,
			0x34, 0x1A, 0x53, 0xC2, 0x21, 0x72, 0xAF, 0xB5, 0xBF, 0x8F, 0xF3, 0xAF,
			0x9C, 0xC3, 0xE6, 0xC6, 0xBA, 0x48, 0xE2, 0x35, 0x87, 0xAF, 0x15, 0x97,
			0x4B, 0x5C, 0x30, 0x37, 0xBB, 0x84, 0x7F, 0x74, 0xCB, 0x9B, 0x65, 0x3D,
			0xAA, 0x0D, 0x5F, 0x8E, 0xE3, 0x8A, 0xDD, 0xA2, 0xFD, 0xB1, 0x1D, 0x03,
			0x7E, 0x10, 0x88, 0x41, 0xE4, 0xBA, 0x0C, 0x87, 0xB9, 0x87, 0x80, 0x45,
			0x55, 0x4A, 0xC0, 0xAF, 0xFD, 0xE6, 0x47, 0xF3, 0xFE, 0x70, 0x20, 0x19,
			0x9E, 0xD6, 0xEE, 0x9E, 0xB8, 0x36, 0xE6, 0x04, 0x59, 0x47, 0x4B, 0x69,
			0xC1, 0x7B, 0x4D, 0x24, 0x41, 0x1F, 0x37, 0xDC, 0x70, 0x23, 0xE6, 0x66,
			0xE7, 0xE1, 0x78, 0x1E, 0x1C, 0x93, 0x46, 0x4C, 0xB9, 0x9F, 0x20, 0x18,
			0x48, 0xFE, 0x8F, 0x46, 0x32, 0x66, 0x76, 0x46, 0x57, 0x45, 0x53, 0x4A,
			0x1C, 0xD3, 0xE4, 0xE4, 0x06, 0xC5, 0x5B, 0x0D, 0x02, 0xA4, 0xAE, 0xAA,
			0x1C, 0x51, 0xF7, 0x89, 0x35, 0x18, 0x94, 0x80, 0xF5, 0x7D, 0x26, 0x42,
			0x1A, 0xB2, 0x79, 0x62, 0xD6, 0x72, 0xB9, 0x0A, 0xC7, 0xB5, 0x24, 0xE7,
			0xCF, 0xBD, 0xED, 0xEE, 0x6E, 0x63, 0x6D, 0x63, 0x0D, 0x96, 0xAE, 0xE3,
			0xC8, 0x91, 0xEB, 0xE0, 0x38, 0x05, 0xC4, 0x51, 0x82, 0x6B, 0xAF, 0xB9,
			0x1E, 0xB7, 0xDE, 0xFA, 0x36, 0xB1, 0x2F, 0xE4, 0xFE, 0x78, 0x70, 0x5E,
			0x96, 0xEC, 0x0D, 0xCB, 0x14, 0x95, 0xE4, 0x7E, 0xC8, 0x71, 0x7E, 0x4E,
			0xF2, 0x14, 0xA6, 0xAE, 0xB2, 0xC6, 0xDA, 0xBF, 0xFC, 0xCD, 0x8F, 0x8A,
			0x0A, 0x74, 0xDB, 0x6D, 0xEC, 0x6E, 0x6E, 0x09, 0xD5, 0xDD, 0x62, 0x01,
			0x9D, 0x4E, 0x1B, 0x59, 0x14, 0x21, 0xF5, 0x07, 0xC8, 0x93, 0x21, 0x4E,
			0x9C, 0xB8, 0x11, 0x33, 0xD3, 0xF3, 0x42, 0x79, 0x72, 0x92, 0x06, 0x4F,
			0x08, 0x10, 0x06, 0x18, 0xFA, 0x7D, 0xD1, 0x2F, 0x7E, 0xA6, 0x0B, 0x22,
			0xA2, 0x63, 0x7E, 0x80, 0x9B, 0xA0, 0x01, 0x93, 0x0A, 0xB1, 0xA6, 0xBA,
			0x4D, 0xB8, 0xA9, 0x62, 0xB1, 0x30, 0xFA, 0x2D, 0x12, 0xAE, 0xF0, 0x33,
			0x55, 0x86, 0xFA, 0xDE, 0x98, 0x9C, 0x94, 0xEB, 0x48, 0x04, 0xF6, 0x18,
			0x50, 0x12, 0x59, 0xD4, 0xA0, 0x71, 0xA3, 0x94, 0xF1, 0xEF, 0xC3, 0x87,
			0x8F, 0xE0, 0xE6, 0x9B, 0x7E, 0x01, 0xF3, 0x73, 0xF3, 0x28, 0x57, 0xAA,
			0xF0, 0x58, 0xCB, 0xD0, 0x35, 0x99, 0x6F, 0x3C, 0x17, 0xDF, 0x39, 0x37,
			0x69, 0x4F, 0x69, 0xA3, 0xA0, 0xF1, 0xEF, 0x8D, 0x9D, 0x0D, 0xC4, 0x51,
			0x24, 0x99, 0x65, 0xBA, 0x5F, 0xED, 0xD7, 0xDF, 0xFF, 0x89, 0x9C, 0x3F,
			0xB4, 0xF7, 0xF7, 0xB1, 0x76, 0xF9, 0x12, 0x74, 0x76, 0x55, 0x14, 0x3C,
			0x11, 0xA5, 0x54, 0x08, 0xD0, 0x93, 0x72, 0xF8, 0x89, 0x1B, 0x6E, 0x14,
			0x10, 0x43, 0xFD, 0xA4, 0x3B, 0xE3, 0x26, 0x29, 0xD6, 0xD4, 0xDD, 0x5C,
			0xCB, 0x04, 0xFF, 0x48, 0x45, 0x36, 0xA4, 0x7F, 0x67, 0xD5, 0x58, 0xD5,
			0x16, 0x89, 0x0A, 0x29, 0x72, 0xDC, 0x10, 0x8D, 0x13, 0xEF, 0xA3, 0xB8,
			0xF2, 0x6F, 0xBA, 0xAF, 0xF1, 0xC1, 0xB9, 0x07, 0x7E, 0x9E, 0x99, 0x9B,
			0x13, 0xC9, 0x21, 0x8E, 0xA7, 0xA4, 0x70, 0x90, 0xD0, 0x14, 0x69, 0xA6,
			0xD7, 0x39, 0xC7, 0xF4, 0xCC, 0x0C, 0x6E, 0xBE, 0xF1, 0x4D, 0x38, 0x79,
			0xF2, 0x66, 0x99, 0x67, 0x4C, 0x5C, 0x75, 0x5D, 0xF8, 0x33, 0xDF, 0x71,
			0x5E, 0x69, 0xAB, 0xA3, 0x5B, 0x66, 0xD1, 0x34, 0x0E, 0xB1, 0xBD, 0xB5,
			0x8D, 0x7E, 0x77, 0x20, 0x73, 0x6B, 0xBF, 0x76, 0xF7, 0x3D, 0x92, 0x15,
			0x66, 0x8C, 0x7F, 0xE5, 0xD2, 0x25, 0x98, 0xAE, 0x87, 0x82, 0xE7, 0xC9,
			0x44, 0x84, 0x8D, 0x41, 0xAF, 0x0B, 0x5B, 0xD7, 0x70, 0xC3, 0xB1, 0x63,
			0x68, 0xD4, 0x27, 0x11, 0x52, 0x7F, 0xC3, 0x80, 0xDD, 0x48, 0x22, 0x05,
			0x1C, 0x34, 0x5C, 0xCC, 0xDB, 0xF3, 0x7A, 0x26, 0x1F, 0x99, 0x72, 0x6E,
			0xD4, 0xEB, 0x88, 0x25, 0x77, 0x9F, 0x88, 0xA8, 0x32, 0xFB, 0xCB, 0x03,
			0x32, 0x75, 0x95, 0x31, 0x7C, 0x65, 0x77, 0x57, 0x14, 0x0A, 0x17, 0xAA,
			0x95, 0xAA, 0xB8, 0x49, 0x12, 0x9D, 0x9B, 0xA6, 0x14, 0x8A, 0x0D, 0xF2,
			0x7D, 0x39, 0x0C, 0x3D, 0x07, 0x0F, 0xC4, 0xBF, 0xBB, 0xDD, 0xB6, 0x54,
			0xA9, 0x8E, 0x1F, 0x3D, 0x89, 0x9B, 0x6F, 0xBE, 0x45, 0x72, 0x00, 0x1C,
			0x24, 0x32, 0xF7, 0x4C, 0xE9, 0x64, 0xAE, 0x81, 0x6A, 0x47, 0x7B, 0x42,
			0xD5, 0x60, 0xBC, 0xC2, 0xB8, 0x64, 0x38, 0xA4, 0x24, 0x68, 0x42, 0x44,
			0xBA, 0x4C, 0x06, 0x61, 0xDA, 0x7B, 0x7E, 0xFB, 0x3F, 0x4B, 0x1E, 0x75,
			0x75, 0xF5, 0x02, 0x36, 0xD6, 0xD6, 0xC0, 0x42, 0x21, 0x6F, 0x54, 0xAD,
			0x68, 0x89, 0x94, 0xAA, 0x6D, 0x2D, 0xC3, 0xB1, 0x23, 0xD7, 0x60, 0x6A,
			0x62, 0x56, 0xA2, 0x2F, 0x96, 0xC6, 0xD4, 0xEF, 0xB1, 0xA0, 0x39, 0x5E,
			0x47, 0xEA, 0x7A, 0x05, 0x0F, 0x5E, 0xC1, 0x55, 0xF1, 0xBA, 0xF8, 0xF2,
			0x40, 0x52, 0xE4, 0x0C, 0x7A, 0xA8, 0xF3, 0x6C, 0x54, 0xE0, 0xA1, 0x2D,
			0x93, 0xDD, 0x5F, 0x4A, 0x35, 0x94, 0xEE, 0x26, 0x98, 0x99, 0x9E, 0x15,
			0xFD, 0xDF, 0xDB, 0xDB, 0x85, 0x1F, 0x0E, 0x25, 0xDD, 0xA5, 0xA2, 0x4B,
			0x65, 0x44, 0x49, 0x6C, 0x96, 0xBA, 0x87, 0x43, 0x4A, 0x91, 0x85, 0xF9,
			0xF9, 0x25, 0xBC, 0xEE, 0x75, 0x6F, 0x40, 0xA9, 0x50, 0x14, 0x02, 0xB0,
			0xC0, 0x42, 0x09, 0xE0, 0x8B, 0xAA, 0xA0, 0xD4, 0x81, 0xAD, 0x3C, 0xE6,
			0x08, 0x95, 0xF2, 0x5D, 0xA9, 0x1C, 0x89, 0x44, 0x66, 0xF4, 0x06, 0x3D,
			0x68, 0xFF, 0xFE, 0xDE, 0xFF, 0x9E, 0xF7, 0xFC, 0x01, 0x5E, 0x3A, 0xFB,
			0x02, 0xAE, 0x5C, 0xB9, 0x24, 0x3A, 0x2E, 0xF5, 0x3F, 0x82, 0x07, 0x26,
			0x15, 0xD9, 0x89, 0x99, 0x84, 0xB8, 0x66, 0x65, 0x19, 0x73, 0xD3, 0x07,
			0x54, 0xAE, 0x30, 0x23, 0x8A, 0x62, 0x82, 0x61, 0x28, 0x39, 0x39, 0xEA,
			0x5F, 0xD1, 0x2D, 0xAA, 0x74, 0xB8, 0xAD, 0x0B, 0xF6, 0x1F, 0x1B, 0x40,
			0x52, 0x5C, 0xAC, 0xAE, 0x10, 0x43, 0xF5, 0x07, 0x70, 0x0D, 0xC2, 0xE3,
			0x71, 0xF2, 0x92, 0xDC, 0x2A, 0x15, 0xAB, 0xB2, 0xA9, 0xAD, 0xED, 0x0D,
			0xB1, 0x25, 0x2E, 0x8B, 0x31, 0x0C, 0xB1, 0x19, 0xDD, 0x59, 0xE6, 0xD5,
			0x7C, 0x03, 0xE7, 0xF5, 0xDC, 0x02, 0xAA, 0xD5, 0x49, 0x9C, 0xBC, 0xF1,
			0xF5, 0x23, 0x2C, 0xA1, 0x5A, 0xEA, 0xC6, 0x9E, 0x87, 0x6B, 0x11, 0xE9,
			0x71, 0x1D, 0x42, 0xDE, 0x56, 0xBB, 0x35, 0x92, 0x22, 0x1D, 0x7E, 0x30,
			0x84, 0xCD, 0xF4, 0xBE, 0xF4, 0x30, 0x02, 0xDA, 0xEF, 0x7C, 0xFC, 0x4F,
			0xF3, 0x61, 0x14, 0xE0, 0xC5, 0x33, 0xCF, 0xE3, 0xE2, 0xEA, 0x05, 0x89,
			0xC5, 0xA5, 0x2B, 0x84, 0x5D, 0x59, 0xAC, 0xBD, 0x67, 0x31, 0x92, 0x28,
			0xC0, 0xF2, 0xE2, 0x01, 0x1C, 0x98, 0x3F, 0x24, 0x68, 0x90, 0x71, 0x01,
			0x4B, 0x57, 0x84, 0x9C, 0xAC, 0xBE, 0xB2, 0xDC, 0xC5, 0x44, 0x25, 0xB3,
			0xAF, 0xA2, 0x6B, 0x59, 0x82, 0xC1, 0x70, 0x28, 0x55, 0x1E, 0x8D, 0x29,
			0x68, 0x16, 0x32, 0x99, 0x4E, 0x67, 0x1E, 0x9E, 0x79, 0x3A, 0xE2, 0x82,
			0x51, 0x48, 0x3A, 0x2E, 0x9B, 0x11, 0xB2, 0x91, 0xD8, 0x04, 0x4E, 0xE4,
			0xB8, 0x74, 0x97, 0x49, 0x67, 0xA9, 0x85, 0x7C, 0x04, 0xAB, 0x29, 0x2D,
			0x2C, 0xBF, 0xD5, 0xEA, 0x13, 0x98, 0x68, 0x10, 0x1A, 0xDF, 0x28, 0x06,
			0x97, 0x44, 0x26, 0xAA, 0xE4, 0x7C, 0x7C, 0x71, 0xF0, 0x3B, 0xE6, 0x24,
			0x19, 0xF1, 0x11, 0x07, 0xB0, 0x22, 0xC5, 0x2A, 0x11, 0x2B, 0xD7, 0x9E,
			0xC0, 0x77, 0x66, 0x92, 0x72, 0x68, 0xBF, 0xF5, 0xD1, 0xCF, 0xE4, 0xCC,
			0x9F, 0x31, 0xE2, 0x7A, 0xE9, 0xA5, 0xB3, 0x18, 0x0C, 0x03, 0x94, 0x3C,
			0x17, 0x79, 0xC6, 0xCA, 0x6C, 0x2A, 0x21, 0x71, 0x12, 0x0E, 0x71, 0x60,
			0x7E, 0x01, 0x07, 0x16, 0x0E, 0x4B, 0x9A, 0x5C, 0x92, 0x0C, 0x4C, 0x37,
			0x33, 0xD3, 0x92, 0x5B, 0xA2, 0x4F, 0x24, 0x1A, 0xB2, 0x18, 0x6E, 0x51,
			0xD9, 0x8F, 0x5E, 0x6F, 0x28, 0x1C, 0x64, 0x62, 0x83, 0x2A, 0x62, 0x5A,
			0x2A, 0x6B, 0x43, 0xE4, 0x47, 0x4E, 0x88, 0x05, 0x26, 0xAD, 0x72, 0x72,
			0xB5, 0x0F, 0x7F, 0xA8, 0x22, 0x39, 0x09, 0x89, 0x3D, 0x0F, 0xC1, 0x60,
			0xA8, 0xF2, 0xF7, 0xAC, 0x16, 0xE7, 0x99, 0xCA, 0xF4, 0x12, 0x5C, 0x0D,
			0x7D, 0x54, 0x2A, 0x75, 0x51, 0x99, 0x1B, 0x4F, 0xDC, 0x8C, 0x52, 0xB1,
			0x24, 0x76, 0x42, 0x1A, 0x28, 0x85, 0xA8, 0xD6, 0x48, 0xEC, 0x55, 0x37,
			0x29, 0x07, 0xBF, 0xA7, 0xFD, 0xE0, 0xBE, 0x28, 0x95, 0x0C, 0xDE, 0x54,
			0x43, 0x82, 0x0E, 0xED, 0x3F, 0xDE, 0xF7, 0x60, 0x1E, 0x44, 0x21, 0x76,
			0x9B, 0x3B, 0x78, 0xE9, 0xA7, 0x2F, 0xE1, 0xDC, 0xF9, 0x97, 0xE0, 0xDA,
			0x1E, 0xF2, 0x54, 0x05, 0x15, 0xA4, 0x20, 0xA2, 0x00, 0x45, 0xB7, 0x80,
			0x23, 0x47, 0x8E, 0x4A, 0x07, 0x98, 0x57, 0x60, 0xE5, 0x48, 0x71, 0x91,
			0x45, 0x4A, 0xB5, 0x88, 0xAA, 0xB6, 0x98, 0x96, 0x21, 0x62, 0x4A, 0xA4,
			0x48, 0x2E, 0x50, 0x44, 0x29, 0xBE, 0x54, 0x13, 0x85, 0xF3, 0x21, 0x1B,
			0x19, 0x8B, 0x2B, 0x37, 0x4A, 0x6B, 0x3F, 0xF6, 0x2C, 0x84, 0xBB, 0xAC,
			0x4C, 0x91, 0x53, 0xB2, 0x7E, 0x9C, 0x22, 0x8B, 0x13, 0x21, 0x2C, 0x53,
			0x5E, 0xFC, 0xBE, 0x56, 0x6B, 0x60, 0x66, 0x66, 0x01, 0xC7, 0xAE, 0xBF,
			0x41, 0x82, 0xB2, 0xB1, 0x9A, 0x91, 0x10, 0x54, 0x23, 0xEE, 0x8B, 0xDF,
			0x8D, 0xF5, 0x9D, 0x83, 0xEF, 0xFC, 0x9D, 0x6E, 0x98, 0xE8, 0x95, 0xC6,
			0x94, 0x6E, 0x5D, 0xFB, 0xFD, 0x3F, 0xFA, 0x4A, 0x9E, 0xEB, 0x40, 0xAB,
			0xD3, 0xC1, 0xA5, 0x2B, 0x97, 0xF0, 0x93, 0x9F, 0xFC, 0x48, 0x5A, 0x4F,
			0x68, 0xE5, 0x75, 0x81, 0xCF, 0x09, 0xF2, 0x38, 0x14, 0x00, 0xB2, 0x30,
			0xBF, 0x80, 0xC9, 0x89, 0x39, 0xC9, 0x16, 0xD9, 0x36, 0xAD, 0x35, 0x8B,
			0x10, 0x2C, 0x3B, 0xEB, 0x22, 0xDE, 0x74, 0x5D, 0x84, 0xAE, 0xBD, 0x7E,
			0x4F, 0x16, 0xE5, 0xA6, 0x54, 0x80, 0xA4, 0xF4, 0x97, 0x1B, 0xE0, 0x3B,
			0x39, 0x4C, 0x8E, 0x70, 0xB0, 0xCD, 0x8E, 0x05, 0x14, 0xEA, 0x2B, 0xBF,
			0x67, 0xEA, 0x5C, 0x5A, 0x5A, 0xD2, 0x54, 0x08, 0x13, 0xFA, 0x81, 0xE4,
			0x08, 0x99, 0x30, 0x11, 0xCE, 0x01, 0x92, 0x43, 0x58, 0x9C, 0x5F, 0xC1,
			0xCA, 0xCA, 0x11, 0x91, 0x0C, 0x51, 0x95, 0x51, 0xB8, 0x4B, 0x02, 0xD0,
			0x06, 0x70, 0xF0, 0x7B, 0x12, 0x9A, 0x84, 0xE0, 0x7A, 0x24, 0x0A, 0xDF,
			0xB9, 0x07, 0x21, 0x3C, 0x3B, 0x5C, 0x3F, 0xF1, 0x7B, 0x9F, 0xCF, 0x0D,
			0x69, 0x35, 0x89, 0xE5, 0x46, 0x5A, 0xE6, 0xED, 0x9D, 0x5D, 0xEC, 0x6C,
			0x6F, 0x09, 0xF4, 0x1C, 0xF4, 0x5B, 0xD0, 0x52, 0xF6, 0xF2, 0xA4, 0x98,
			0xA8, 0x37, 0x30, 0x3B, 0xB7, 0x28, 0x93, 0xBB, 0xAE, 0x25, 0xA5, 0xEF,
			0x54, 0xFA, 0x86, 0x98, 0x3E, 0xD7, 0x10, 0x8C, 0x90, 0x18, 0x4B, 0xDF,
			0xE3, 0x98, 0x80, 0x0B, 0x31, 0x9D, 0xCD, 0xB4, 0xD5, 0xD8, 0x47, 0xF3,
			0xA0, 0x54, 0x1B, 0xBE, 0x2B, 0x63, 0xC5, 0xCA, 0x8D, 0x21, 0x9C, 0x57,
			0xFE, 0x3F, 0x81, 0x5D, 0xF0, 0x10, 0x07, 0x0A, 0x58, 0x8D, 0x0F, 0x45,
			0xA2, 0xF0, 0xA0, 0x8D, 0xC6, 0x04, 0xE6, 0x67, 0x97, 0xB1, 0xB0, 0x70,
			0x50, 0x0E, 0xC8, 0x75, 0x78, 0x58, 0x5E, 0xC7, 0x75, 0x68, 0x93, 0xB8,
			0x1F, 0x1E, 0x9C, 0x83, 0x92, 0xC5, 0x9C, 0x01, 0x7F, 0xE7, 0xF5, 0x24,
			0x02, 0xE7, 0x13, 0xA2, 0xDC, 0x73, 0xEF, 0xFD, 0x39, 0x7F, 0x20, 0xB7,
			0x38, 0x11, 0xA9, 0x4E, 0x3F, 0xDE, 0xE9, 0x77, 0x71, 0xFA, 0xF4, 0x73,
			0xD8, 0x58, 0xBB, 0x88, 0x9C, 0x25, 0x6E, 0x31, 0x32, 0x06, 0xA6, 0xA7,
			0x66, 0xA4, 0x2C, 0xCE, 0xFA, 0x3A, 0xF5, 0x9E, 0xE6, 0x89, 0x06, 0x8B,
			0x8A, 0xC0, 0x7C, 0xBD, 0x74, 0x83, 0x6A, 0x54, 0x0D, 0xD5, 0xAC, 0x4C,
			0x2A, 0xD3, 0xBD, 0x29, 0x37, 0x36, 0x94, 0x75, 0xB8, 0x59, 0x6E, 0x8E,
			0x2F, 0x82, 0xA0, 0x31, 0x47, 0x78, 0x38, 0x4A, 0x0B, 0xF7, 0xC1, 0x7B,
			0x79, 0x1D, 0xDF, 0x39, 0x68, 0x27, 0x48, 0x3C, 0xE6, 0x1D, 0x27, 0x26,
			0xA6, 0xB0, 0xB0, 0xB0, 0x82, 0x89, 0xC6, 0xA4, 0xEA, 0x36, 0xA1, 0x8D,
			0x60, 0x47, 0xCB, 0x08, 0x5A, 0x73, 0x8C, 0xCF, 0xC4, 0xB9, 0x39, 0x0F,
			0xB1, 0x01, 0xD7, 0xE3, 0x5E, 0x98, 0x2A, 0x53, 0x5E, 0x20, 0x87, 0xF6,
			0xD1, 0x4F, 0x3D, 0xC0, 0x2A, 0xA2, 0x74, 0x54, 0xD0, 0x28, 0xF1, 0x07,
			0x02, 0x97, 0xF6, 0xB0, 0x2F, 0x76, 0xE1, 0xFC, 0xF9, 0xB3, 0xD8, 0xDE,
			0x5A, 0x43, 0xEC, 0xF7, 0xC5, 0xFF, 0xD3, 0xEA, 0x4E, 0x4F, 0x4E, 0x49,
			0xC7, 0x08, 0x23, 0x3A, 0x59, 0x58, 0xAA, 0xC7, 0xAC, 0x28, 0x09, 0xDC,
			0x97, 0x0D, 0x31, 0xE5, 0x34, 0x1E, 0xDC, 0x14, 0x89, 0xC5, 0x96, 0x18,
			0xD7, 0x2D, 0xC8, 0x45, 0x5C, 0x5C, 0x81, 0x2D, 0x55, 0x80, 0xE1, 0x20,
			0x01, 0xA4, 0x09, 0x6A, 0x54, 0x67, 0x18, 0x13, 0x93, 0x98, 0x83, 0x9B,
			0xE7, 0xEF, 0xE5, 0x72, 0x03, 0xAE, 0x53, 0xC0, 0xF2, 0xD2, 0x35, 0x62,
			0x60, 0x59, 0x55, 0xA6, 0x4A, 0x32, 0x9E, 0xE0, 0x3A, 0xBC, 0x9F, 0xD7,
			0x91, 0x00, 0x3C, 0x17, 0x2B, 0x5C, 0x9C, 0x8B, 0x04, 0x26, 0x06, 0x21,
			0xD7, 0x29, 0x6D, 0x63, 0x1B, 0xA1, 0x7D, 0xEA, 0xBE, 0x2F, 0xE5, 0x34,
			0x2C, 0xD4, 0x75, 0x5A, 0x67, 0x6E, 0x48, 0x5A, 0x5B, 0x12, 0x56, 0x56,
			0x7C, 0x0C, 0x82, 0x3E, 0xCE, 0x9D, 0x3B, 0x8B, 0x9F, 0x9E, 0xF9, 0x89,
			0x64, 0x58, 0x39, 0xEF, 0xE4, 0xD4, 0x94, 0xC2, 0xFB, 0x8E, 0xAB, 0xAA,
			0xAE, 0xA3, 0xB6, 0x59, 0x2E, 0x4A, 0x2E, 0x70, 0x72, 0x22, 0x40, 0x79,
			0x97, 0xE7, 0x05, 0x94, 0x51, 0xE2, 0x26, 0xF8, 0xCE, 0xEB, 0xB8, 0x59,
			0xAE, 0xC7, 0x17, 0xDD, 0x1E, 0xFF, 0xE6, 0xEF, 0x24, 0x0C, 0x0F, 0x40,
			0x22, 0xB1, 0xD7, 0x87, 0x86, 0x73, 0xAC, 0xD3, 0x34, 0xA8, 0x86, 0x6E,
			0x4B, 0x9C, 0xB1, 0xB8, 0x78, 0x58, 0x70, 0x07, 0x25, 0x8B, 0x68, 0x50,
			0x63, 0x49, 0x8F, 0x6B, 0x11, 0x01, 0x72, 0x5F, 0xEC, 0x66, 0xE3, 0x66,
			0xA9, 0x1E, 0xC2, 0x85, 0x5C, 0x35, 0x6A, 0xF2, 0x01, 0x0B, 0xA6, 0x05,
			0xD8, 0x3D, 0x12, 0x46, 0xD0, 0x3E, 0xFE, 0x7B, 0x9F, 0x6B, 0x19, 0xBA,
			0x56, 0x23, 0x72, 0xE3, 0x84, 0x9C, 0x80, 0xDC, 0x23, 0x21, 0x7C, 0x3F,
			0x94, 0xBC, 0x7E, 0xAB, 0xD3, 0xC6, 0x77, 0xBF, 0xFD, 0xBF, 0xD0, 0x6A,
			0x6E, 0xCA, 0x04, 0xCC, 0xE6, 0xF0, 0x61, 0x07, 0x66, 0x7E, 0xB8, 0x00,
			0x45, 0x8D, 0x9B, 0x26, 0x11, 0x58, 0x53, 0xE0, 0xA0, 0xBA, 0x8C, 0xD5,
			0x8A, 0x87, 0x1B, 0x1F, 0x70, 0xAC, 0xC7, 0xFC, 0x9B, 0x2E, 0x4B, 0x11,
			0x5D, 0x45, 0x8B, 0xE2, 0x71, 0xE4, 0xE0, 0xCA, 0xB2, 0x53, 0x54, 0x49,
			0x00, 0xFA, 0x6C, 0xDA, 0x19, 0x02, 0x18, 0x56, 0x80, 0xE6, 0xE6, 0x0E,
			0x62, 0xF9, 0xD0, 0x11, 0x09, 0xA1, 0x39, 0x0F, 0x0D, 0x2F, 0xAF, 0xE1,
			0x9A, 0x24, 0x08, 0x09, 0x40, 0x89, 0x53, 0x84, 0x63, 0xDD, 0x40, 0xF5,
			0x3B, 0x73, 0x6D, 0x7E, 0x47, 0xCE, 0xF3, 0xBE, 0x4E, 0xB7, 0xDB, 0xD6,
			0x3E, 0xFA, 0x9F, 0xFE, 0xF4, 0x39, 0x3E, 0x19, 0xC2, 0x16, 0x36, 0xA5,
			0x77, 0x14, 0x23, 0x75, 0x28, 0x8A, 0x28, 0xD5, 0x81, 0x79, 0xB5, 0xAD,
			0x8D, 0x75, 0xFC, 0xF0, 0xFB, 0x4F, 0x49, 0x0F, 0xF0, 0xEC, 0xFC, 0x02,
			0x1C, 0xE9, 0xF4, 0xF4, 0xD1, 0x1F, 0x76, 0x95, 0x78, 0x85, 0xA1, 0xE8,
			0x2F, 0x11, 0x17, 0xEF, 0x25, 0xB7, 0x48, 0x10, 0x1E, 0x84, 0x8B, 0xF3,
			0xC5, 0xC5, 0x69, 0xF8, 0x44, 0xF7, 0x04, 0xA8, 0x28, 0xB7, 0xC8, 0x75,
			0x79, 0x0F, 0x5F, 0x1C, 0x4A, 0x84, 0x0D, 0x69, 0xA8, 0xE0, 0x7D, 0xFC,
			0x9E, 0x41, 0x33, 0x1F, 0xC8, 0xA0, 0xFD, 0x59, 0x5A, 0x39, 0x8A, 0x99,
			0xD9, 0x59, 0x59, 0x4F, 0xC4, 0x58, 0xDA, 0xF3, 0x15, 0x31, 0xA8, 0x4E,
			0x12, 0xE7, 0x8F, 0x4A, 0x7A, 0x64, 0x12, 0xC3, 0x7B, 0xFE, 0xCD, 0xC1,
			0xEB, 0x19, 0x0B, 0x88, 0xFA, 0x69, 0xDA, 0xB7, 0xB5, 0x7B, 0x3E, 0xFE,
			0x27, 0xF7, 0xA5, 0x39, 0xDE, 0x4F, 0x02, 0x8C, 0xAD, 0x24, 0xFB, 0x80,
			0xC6, 0x5C, 0xA3, 0x0F, 0xA6, 0x72, 0xF3, 0xB1, 0x99, 0x7E, 0xAF, 0x87,
			0x21, 0xCB, 0x5D, 0xBB, 0x3B, 0x18, 0xF6, 0x99, 0xFC, 0x08, 0xD1, 0xDC,
			0x6F, 0x22, 0xF0, 0x03, 0x74, 0x3B, 0x6C, 0x92, 0x0C, 0x04, 0x73, 0x13,
			0xE9, 0x31, 0x37, 0x58, 0xAB, 0xD7, 0x46, 0x71, 0x05, 0xAB, 0x33, 0x2C,
			0x74, 0x30, 0x68, 0x1A, 0x8B, 0xBF, 0x7A, 0xA4, 0x86, 0x1C, 0xE3, 0x06,
			0xC5, 0x8E, 0xB0, 0xFD, 0x6D, 0xB4, 0x79, 0x62, 0x09, 0x12, 0x98, 0xD7,
			0x52, 0xC5, 0x88, 0x50, 0x4B, 0xC5, 0x0A, 0xEA, 0xF5, 0x29, 0xD4, 0x1A,
			0x93, 0x98, 0x9A, 0x9A, 0x12, 0xF7, 0xC9, 0xB9, 0x19, 0x37, 0x48, 0x3A,
			0xDF, 0xB6, 0x65, 0xED, 0x70, 0xC8, 0x7D, 0xE8, 0x30, 0x18, 0x67, 0x50,
			0x0A, 0xA8, 0x76, 0x12, 0x64, 0x29, 0x69, 0x63, 0x38, 0x4C, 0x43, 0x1F,
			0xC4, 0xC1, 0xA7, 0xB5, 0x0F, 0x7D, 0xFC, 0x8F, 0x6E, 0xB3, 0x35, 0xF3,
			0x49, 0x66, 0x78, 0x28, 0x52, 0xA5, 0xA2, 0xEA, 0x08, 0x21, 0x57, 0xF9,
			0xAE, 0x4B, 0x42, 0x31, 0x91, 0x7E, 0x61, 0x42, 0x55, 0xB6, 0xD3, 0x52,
			0x1A, 0xFC, 0x41, 0x5F, 0xE2, 0xF5, 0x9D, 0xED, 0x0D, 0x09, 0x44, 0x5E,
			0xBD, 0xF8, 0xAA, 0xB8, 0x20, 0xE6, 0x11, 0x68, 0xB1, 0x49, 0x48, 0x76,
			0x9C, 0x0A, 0xD2, 0x5C, 0x33, 0x00, 0x00, 0x04, 0x8E, 0x49, 0x44, 0x41,
			0x54, 0x93, 0x4B, 0xFC, 0xCC, 0x85, 0x49, 0x75, 0x4A, 0x01, 0x0F, 0xC5,
			0xC1, 0x83, 0x52, 0x4A, 0xC6, 0xE8, 0x8D, 0x9F, 0x79, 0x08, 0x5A, 0xEC,
			0x71, 0x0E, 0x81, 0x04, 0x62, 0xEA, 0xBC, 0xE0, 0x96, 0xA5, 0x2F, 0x98,
			0x18, 0x80, 0xF3, 0x32, 0x82, 0x54, 0x4C, 0x62, 0x25, 0x4B, 0xF5, 0x32,
			0x92, 0xC7, 0x5C, 0x8B, 0x4C, 0x93, 0xB6, 0x3D, 0xCF, 0xA5, 0x5E, 0xA9,
			0x9E, 0x42, 0x43, 0x17, 0x10, 0xC5, 0x3D, 0x90, 0xD8, 0x4C, 0xDE, 0x64,
			0x59, 0x74, 0xBB, 0xC8, 0xC5, 0xC7, 0x3E, 0xF1, 0x5F, 0x2F, 0xC6, 0x59,
			0xB6, 0x4C, 0xC5, 0xF7, 0x46, 0x21, 0x2E, 0xB9, 0x43, 0xB2, 0x8E, 0x0D,
			0x1B, 0x07, 0x45, 0x2A, 0x91, 0xAA, 0x6C, 0x80, 0xBD, 0x9D, 0x5D, 0x59,
			0x9C, 0xDD, 0x5E, 0x53, 0x93, 0x13, 0x58, 0xDF, 0xD8, 0x10, 0x14, 0xB8,
			0xD7, 0xDC, 0x11, 0x6B, 0x4B, 0xDD, 0xED, 0xF6, 0x46, 0x4F, 0x85, 0x8C,
			0x5C, 0x14, 0x0F, 0xC3, 0x77, 0x4A, 0x05, 0xE7, 0xE7, 0x01, 0xC6, 0x1C,
			0x67, 0x6B, 0x0D, 0xAF, 0x23, 0x1C, 0x66, 0x6D, 0x91, 0xD9, 0x66, 0xAA,
			0x11, 0x5B, 0x70, 0x1D, 0xCB, 0xC3, 0xF4, 0xD4, 0x9C, 0x70, 0x9C, 0x1D,
			0x28, 0x62, 0xF8, 0xD8, 0xE8, 0x38, 0x4A, 0x80, 0x10, 0x38, 0x49, 0xFF,
			0x92, 0xA4, 0xD5, 0x4D, 0xA9, 0x6A, 0x69, 0x54, 0x33, 0x4A, 0x01, 0x09,
			0xCD, 0xB6, 0x5D, 0x96, 0xCF, 0xF8, 0x4E, 0x8F, 0x42, 0xBB, 0x92, 0x26,
			0xAB, 0xF7, 0xDC, 0xF3, 0xBE, 0x15, 0x21, 0xC0, 0x87, 0xFE, 0xDD, 0xA7,
			0xEE, 0xD2, 0x35, 0xEB, 0x7E, 0xDE, 0xAC, 0x7C, 0xBB, 0x2E, 0x78, 0x40,
			0x7A, 0x7D, 0x19, 0xE8, 0x8F, 0xA0, 0x24, 0x17, 0x24, 0x87, 0x68, 0x23,
			0xD8, 0x61, 0x21, 0x94, 0x1C, 0xA1, 0x2C, 0x72, 0x98, 0xE0, 0x86, 0xD7,
			0xB1, 0xBD, 0x8D, 0x19, 0x9C, 0xE6, 0xFE, 0xB6, 0x3C, 0xEA, 0x96, 0xC4,
			0x2A, 0x0E, 0x9F, 0x9D, 0x9B, 0x97, 0xEB, 0x18, 0x9B, 0x13, 0xA8, 0x90,
			0xB8, 0xD2, 0x07, 0x9A, 0x53, 0xB7, 0xAB, 0xE2, 0x52, 0xD7, 0xD7, 0x2E,
			0xA1, 0xB9, 0xBB, 0x8B, 0x95, 0x95, 0x6B, 0x46, 0x11, 0x9C, 0x21, 0x49,
			0x58, 0xA6, 0xC8, 0x8A, 0x95, 0xB2, 0x18, 0xBA, 0x8C, 0xCD, 0xD6, 0x42,
			0x2C, 0x85, 0xF5, 0x49, 0x28, 0xB6, 0xCD, 0x51, 0x52, 0xC9, 0x44, 0x31,
			0xB2, 0x0C, 0xF2, 0xD9, 0x25, 0xC2, 0x2E, 0x02, 0xE2, 0x09, 0x9D, 0x55,
			0xAC, 0x40, 0x82, 0x35, 0x02, 0x2D, 0x43, 0xCB, 0xEF, 0xFA, 0xC8, 0x47,
			0xEE, 0x56, 0x0F, 0x4C, 0x70, 0x7C, 0xF0, 0xDF, 0xDE, 0xFB, 0x9C, 0x6B,
			0xD9, 0x27, 0xA9, 0xBB, 0xF4, 0xC3, 0xFE, 0x70, 0x28, 0xD9, 0x9F, 0x9C,
			0xAE, 0x44, 0x8C, 0xB4, 0x32, 0x5C, 0x34, 0x30, 0x6C, 0x4E, 0x22, 0xA7,
			0x68, 0xC1, 0xC7, 0x9C, 0x20, 0xA2, 0x23, 0xB7, 0x39, 0xF8, 0x99, 0x8D,
			0x11, 0xEC, 0x08, 0x6B, 0xEF, 0xB7, 0xE0, 0xFB, 0x7D, 0x54, 0xEB, 0x35,
			0x14, 0x8A, 0x9E, 0x24, 0x43, 0x98, 0xD8, 0x5C, 0x5F, 0x5F, 0x97, 0xD4,
			0x18, 0xA5, 0x8A, 0x19, 0x5C, 0xB6, 0xC1, 0xB0, 0x0F, 0x91, 0x25, 0x71,
			0x1E, 0xA0, 0x52, 0xAD, 0xA1, 0x56, 0xAD, 0x49, 0xE8, 0xCB, 0x35, 0xE8,
			0x05, 0xD8, 0x09, 0x42, 0xB7, 0x4A, 0x55, 0xE4, 0xA1, 0x38, 0xF8, 0x9B,
			0x92, 0x08, 0x95, 0x69, 0x66, 0x98, 0x4D, 0xFC, 0x20, 0x3D, 0xC7, 0x44,
			0x87, 0xA3, 0x4C, 0x51, 0x1A, 0xA9, 0xEE, 0x53, 0x55, 0xF6, 0xCF, 0x56,
			0xEF, 0xF9, 0x0F, 0xEF, 0x5D, 0xE1, 0xFD, 0x57, 0x09, 0xF0, 0x81, 0x0F,
			0x7D, 0x72, 0x19, 0xB1, 0xF6, 0x9C, 0xE3, 0x38, 0x35, 0x1E, 0x94, 0x87,
			0x27, 0x60, 0xF0, 0x46, 0x2E, 0x8B, 0xFA, 0x4D, 0x09, 0xF9, 0xBB, 0xA2,
			0xCB, 0x05, 0xB8, 0x0F, 0x7E, 0xC7, 0x4D, 0x70, 0x01, 0x4A, 0x04, 0xC7,
			0x78, 0x83, 0xBC, 0x96, 0x7A, 0x4F, 0x5B, 0x40, 0x49, 0x61, 0x80, 0xB1,
			0xD3, 0xDC, 0x96, 0x26, 0x89, 0x4A, 0xB9, 0x84, 0xBD, 0xBD, 0x7D, 0x91,
			0x1A, 0x16, 0x51, 0x29, 0x19, 0x5A, 0x6E, 0x4B, 0x92, 0x85, 0x77, 0xD3,
			0x63, 0xD0, 0xC0, 0x89, 0x2D, 0x22, 0xE7, 0x46, 0x89, 0x0C, 0xCE, 0xC5,
			0xC1, 0x22, 0x8B, 0xFA, 0x5B, 0x3D, 0x57, 0x40, 0xE9, 0x20, 0x41, 0xF8,
			0x79, 0xBC, 0x2E, 0x89, 0x49, 0xF5, 0xE0, 0xBE, 0x14, 0xD3, 0xD0, 0x2E,
			0x15, 0xDD, 0x9B, 0x3E, 0xFC, 0xE1, 0xF7, 0xFE, 0xEC, 0x43, 0x53, 0x1C,
			0x77, 0xFF, 0x9B, 0x8F, 0xDD, 0x65, 0xC0, 0xBC, 0x5F, 0xB5, 0x98, 0xE5,
			0x62, 0x51, 0x75, 0x22, 0x35, 0x41, 0x79, 0xD4, 0x53, 0x55, 0xB6, 0x22,
			0x81, 0x78, 0x40, 0xBE, 0xD3, 0xFF, 0xF2, 0xC5, 0xCD, 0x8B, 0x78, 0xCA,
			0x43, 0x94, 0x0A, 0x8B, 0x73, 0x13, 0x82, 0xD2, 0x24, 0x33, 0xA3, 0xD0,
			0x1E, 0x39, 0x48, 0x42, 0x30, 0xAD, 0x26, 0x40, 0x65, 0x14, 0x11, 0xF2,
			0x90, 0x34, 0x66, 0xBC, 0x56, 0x9A, 0xFB, 0x18, 0x70, 0xB3, 0x33, 0x9C,
			0x4F, 0x80, 0x09, 0x37, 0xF5, 0xAB, 0xD7, 0x11, 0x83, 0xA8, 0xB5, 0x33,
			0x81, 0xD7, 0x9C, 0x5B, 0x12, 0x48, 0xA3, 0x34, 0xD8, 0x18, 0x7C, 0x91,
			0x61, 0xCC, 0x09, 0x70, 0x2E, 0x55, 0x72, 0x8B, 0x99, 0x6C, 0x7D, 0xF7,
			0x27, 0x3F, 0xF9, 0xC1, 0xAB, 0xCF, 0x0E, 0xFE, 0x0C, 0x01, 0x38, 0xDE,
			0xFB, 0xBE, 0x8F, 0xDF, 0x99, 0x6A, 0xE9, 0xFD, 0xBA, 0xA6, 0xD5, 0x2C,
			0x3E, 0xE8, 0x34, 0xEA, 0xE1, 0x1F, 0xBF, 0xB8, 0x08, 0x37, 0xC1, 0xC1,
			0xCF, 0xDC, 0x04, 0x9B, 0x91, 0xB8, 0x67, 0xC5, 0x75, 0x25, 0x29, 0x63,
			0x09, 0xE0, 0xC6, 0xC6, 0x04, 0xE3, 0x7D, 0x24, 0x96, 0xD2, 0x29, 0x26,
			0x24, 0x14, 0x18, 0xE2, 0x1C, 0xE4, 0x0E, 0x37, 0xCF, 0x4D, 0xD2, 0xB8,
			0xD2, 0x9D, 0xF2, 0x1A, 0x1E, 0x7A, 0xAC, 0x5A, 0xB2, 0x5D, 0x49, 0x93,
			0x29, 0x9C, 0x40, 0x5B, 0x45, 0xCB, 0x26, 0xC4, 0x96, 0x84, 0x0B, 0xC5,
			0x5C, 0xC1, 0xE8, 0x31, 0xCA, 0x24, 0xE7, 0x45, 0x82, 0x4C, 0xAD, 0xAD,
			0x65, 0xE9, 0x07, 0xEF, 0xBD, 0xF7, 0xB7, 0x1F, 0x18, 0x4D, 0x26, 0xE3,
			0xEF, 0x11, 0x80, 0xE3, 0x03, 0x1F, 0xF8, 0xE4, 0x72, 0x14, 0x87, 0x4F,
			0x6A, 0x1A, 0x96, 0x0D, 0x53, 0x55, 0x54, 0x78, 0x00, 0x12, 0x40, 0x1D,
			0x7E, 0x5C, 0xFC, 0x54, 0xCF, 0xF6, 0xFD, 0xED, 0xE1, 0x14, 0xB1, 0xF8,
			0x59, 0xF5, 0x1A, 0x53, 0x4A, 0x14, 0xD0, 0xF9, 0xDB, 0x41, 0x9F, 0xAC,
			0x5A, 0x19, 0xA9, 0x56, 0x3C, 0xA8, 0x92, 0x04, 0x65, 0x14, 0x45, 0xFD,
			0x08, 0xC0, 0x24, 0x8E, 0x27, 0x97, 0x59, 0x3C, 0x51, 0x12, 0xC6, 0x67,
			0x12, 0xB9, 0x1E, 0x33, 0xD1, 0x1C, 0xCC, 0x33, 0x32, 0xC1, 0x42, 0x17,
			0x4A, 0x7C, 0xCB, 0xF5, 0xB9, 0x20, 0xDD, 0x1D, 0x09, 0xC7, 0xB9, 0x44,
			0x6D, 0x4C, 0xE3, 0x74, 0xC9, 0x73, 0xDE, 0x7D, 0xEF, 0xBD, 0x1F, 0xFE,
			0x87, 0x1F, 0x9D, 0xFD, 0xBB, 0xE3, 0xEE, 0xBB, 0xEF, 0xB9, 0x4B, 0xB3,
			0xB2, 0xDF, 0x45, 0x96, 0x2F, 0x93, 0x0B, 0xEC, 0xDD, 0xA3, 0x51, 0xA1,
			0xE2, 0xD3, 0xE5, 0x09, 0x00, 0x51, 0xB2, 0xA7, 0x8C, 0x20, 0xA5, 0x61,
			0x94, 0xB9, 0xE1, 0xA1, 0xC6, 0x48, 0x8F, 0x06, 0x8A, 0x1C, 0x66, 0x98,
			0xCA, 0x0D, 0xF2, 0xBC, 0xE2, 0xAE, 0xF8, 0x6F, 0x24, 0x59, 0x63, 0x91,
			0x26, 0x67, 0x29, 0x3C, 0x63, 0xE9, 0x92, 0x48, 0x8F, 0xE0, 0x29, 0x4F,
			0x25, 0xED, 0xC6, 0xDF, 0xE4, 0x69, 0x90, 0x11, 0x87, 0xA5, 0x3B, 0x44,
			0x58, 0x41, 0x29, 0x52, 0x58, 0x46, 0xA9, 0xA2, 0xFC, 0xBD, 0x1A, 0x27,
			0xC9, 0x3D, 0x7F, 0xFC, 0x87, 0x1F, 0xFB, 0xFF, 0x7B, 0x78, 0xFA, 0xFF,
			0x1C, 0xEF, 0x79, 0xDF, 0x87, 0x6E, 0x43, 0xA6, 0xDF, 0x19, 0xF8, 0xFE,
			0x8D, 0x9D, 0x4E, 0xEB, 0x64, 0x9A, 0xC6, 0x35, 0xC9, 0xDA, 0x8A, 0x28,
			0x2B, 0xF1, 0xE6, 0xA0, 0xFE, 0x4B, 0xF6, 0x97, 0x1C, 0x92, 0x40, 0x48,
			0x49, 0x0D, 0x5B, 0xD7, 0x48, 0x40, 0x62, 0x76, 0x9E, 0x80, 0xC2, 0xC3,
			0x7C, 0x9C, 0x1C, 0x7C, 0x64, 0x07, 0xB8, 0x61, 0x65, 0xF0, 0xD8, 0xEF,
			0xA7, 0xB8, 0x49, 0xA2, 0xD0, 0x93, 0x4B, 0x83, 0xF6, 0xE8, 0x61, 0x6C,
			0x2E, 0xCB, 0x84, 0x2D, 0x25, 0x90, 0x44, 0xE6, 0xDA, 0x42, 0x5C, 0x31,
			0xC8, 0x7A, 0xDB, 0x71, 0xDC, 0xD5, 0x99, 0xB9, 0xC5, 0xA7, 0x4C, 0xC4,
			0xA7, 0xEE, 0xBB, 0xEF, 0x13, 0xFF, 0xE0, 0xE3, 0xF3, 0xFF, 0x1B, 0xB8,
			0x65, 0x76, 0xA7, 0x52, 0xF0, 0x1C, 0x39, 0x00, 0x00, 0x00, 0x00, 0x49,
			0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82
		};

	} // namespace images

	void menu::initialize_graphics( )
	{
		// visual minimalista (teste 2026-10-05): cards/popups do menu sem as
		// pilulas caindo. O HUD continua chamando amphs_box_bg direto.
		xui::set_popup_bg_hook( nullptr );

		if ( this->m_intro_base_graphics_ready )
		{
			return;
		}

		constexpr auto icon_target{ 16.0f };
		this->m_textures.logo.resource = xdraw::load_svg( svgs::logo, icon_target / 14.0f, &this->m_textures.logo.width, &this->m_textures.logo.height );

		constexpr float k_intro_logo_view_w{ 4421.68f };
		constexpr float k_intro_logo_px_w{ 240.0f };
		this->m_textures.intro_splash.resource = xdraw::load_svg(
			svgs::intro_splash_logo,
			k_intro_logo_px_w / k_intro_logo_view_w,
			&this->m_textures.intro_splash.width,
			&this->m_textures.intro_splash.height
		);
		this->m_textures.search.resource = xdraw::load_svg( svgs::search, icon_target / 16.0f, &this->m_textures.search.width, &this->m_textures.search.height );
		xui::search::set_probe( &menu::search_probe );
		this->m_textures.settings.resource = xdraw::load_svg( svgs::settings, icon_target / 14.0f, &this->m_textures.settings.width, &this->m_textures.settings.height );

		constexpr auto popup_icon_target{ 14.0f };
		this->m_textures.icon_palette.resource = xdraw::load_svg( svgs::icon_palette, popup_icon_target / 24.0f, &this->m_textures.icon_palette.width, &this->m_textures.icon_palette.height );
		this->m_textures.icon_moon.resource = xdraw::load_svg( svgs::icon_moon, popup_icon_target / 24.0f, &this->m_textures.icon_moon.width, &this->m_textures.icon_moon.height );
		this->m_textures.icon_gear.resource = xdraw::load_svg( svgs::icon_gear_light, popup_icon_target / 24.0f, &this->m_textures.icon_gear.width, &this->m_textures.icon_gear.height );

		// Weapon category icons for legit subtabs (amphs style)
		{
			constexpr float k_wpn_icon_h{ 14.0f };
			const char* svgs_wpn[ 6 ] = {
				weapon_icons::pistol, weapon_icons::smg, weapon_icons::rifle,
				weapon_icons::shotgun, weapon_icons::sniper, weapon_icons::lmg
			};
			// SVGs are ~32px tall; scale so drawn height ≈ 14px
			const float scale = k_wpn_icon_h / 32.0f;
			for ( int i = 0; i < 6; ++i )
			{
				this->m_textures.weapon_icons[ i ].resource = xdraw::load_svg(
					svgs_wpn[ i ],
					scale,
					&this->m_textures.weapon_icons[ i ].width,
					&this->m_textures.weapon_icons[ i ].height );
			}
		}

		constexpr float k_cfg_icon_scale{ 1.0f };
		this->m_textures.cfg_folder_on.resource = xdraw::load_svg( svgs::cfg_folder_black, k_cfg_icon_scale, &this->m_textures.cfg_folder_on.width, &this->m_textures.cfg_folder_on.height );
		this->m_textures.cfg_folder_off.resource = xdraw::load_svg( svgs::cfg_folder_dim, k_cfg_icon_scale, &this->m_textures.cfg_folder_off.width, &this->m_textures.cfg_folder_off.height );
		this->m_textures.cfg_cloud_on.resource = xdraw::load_svg( svgs::cfg_cloud_black, k_cfg_icon_scale, &this->m_textures.cfg_cloud_on.width, &this->m_textures.cfg_cloud_on.height );
		this->m_textures.cfg_cloud_off.resource = xdraw::load_svg( svgs::cfg_cloud_dim, k_cfg_icon_scale, &this->m_textures.cfg_cloud_off.width, &this->m_textures.cfg_cloud_off.height );
		this->m_textures.cfg_plus.resource = xdraw::load_svg( svgs::cfg_plus, 1.0f, &this->m_textures.cfg_plus.width, &this->m_textures.cfg_plus.height );

		constexpr auto tab_target{ 14.0f };
		constexpr std::array<const char*, static_cast< int >( tab::count )> tab_svgs{
			svgs::tab_legit,
			svgs::tab_player,
			svgs::tab_world,
			svgs::tab_skins,
			svgs::tab_misc,
			svgs::tab_config,
			svgs::tab_movement,
			svgs::tab_lua,
			svgs::tab_grenades
		};
		for ( auto i = 0; i < static_cast< int >( tab_svgs.size( ) ); ++i )
		{
			this->m_textures.tabs[ i ].resource = xdraw::load_svg( tab_svgs[ i ], tab_target / 24.0f, &this->m_textures.tabs[ i ].width, &this->m_textures.tabs[ i ].height );
		}

		this->m_intro_base_graphics_ready = true;
	}

	bool menu::draw_intro( )
	{
		if ( this->m_intro_finished )
		{
			return false;
		}

		const float dt = xdraw::delta_time( );
		this->m_intro_elapsed += dt;
		this->m_intro_bar_phase += dt;

		const auto [screen_w, screen_h] = xdraw::viewport_size( );
		const float sw = static_cast< float >( screen_w );
		const float sh = static_cast< float >( screen_h );

		auto& dl = xdraw::get( xdraw::layer::top );

		const auto smoothstep = [ ]( float edge0, float edge1, float x ) -> float
			{
				const auto t = std::clamp( ( x - edge0 ) / ( edge1 - edge0 ), 0.0f, 1.0f );
				return t * t * ( 3.0f - 2.0f * t );
			};

		const bool pack_ready = g_context.ui_assets_ready( );

		if ( pack_ready && this->m_intro_assets_ready_at < 0.0f )
		{
			this->m_intro_assets_ready_at = this->m_intro_elapsed;
		}

		if ( this->m_intro_assets_ready_at >= 0.0f )
		{
			this->m_intro_finished = true;
			return false;
		}

		dl.rect_filled( 0.0f, 0.0f, sw, sh, xdraw::color{ 6, 6, 8, 188 } );

		const auto reveal = smoothstep( 0.0f, 0.30f, this->m_intro_elapsed );

		float anchor_x{};
		float anchor_y{};
		float anchor_w{};
		float anchor_bottom{};

		if ( this->m_textures.intro_splash.resource )
		{
			auto tex_w = static_cast< float >( this->m_textures.intro_splash.width );
			auto tex_h = static_cast< float >( this->m_textures.intro_splash.height );
			if ( tex_w > 0.0f && tex_h > 0.0f )
			{
				const auto target_max = sw * 0.28f;
				auto draw_w = tex_w;
				auto draw_h = tex_h;

				if ( draw_w > target_max )
				{
					const auto s = target_max / draw_w;
					draw_w *= s;
					draw_h *= s;
				}

				if ( draw_h > sh * 0.42f )
				{
					const auto s = ( sh * 0.42f ) / draw_h;
					draw_w *= s;
					draw_h *= s;
				}

				const auto eased_scale = std::lerp( 0.92f, 1.0f, reveal );
				const float dw = draw_w * eased_scale;
				const float dh = draw_h * eased_scale;
				const auto lx = std::floor( ( sw - dw ) * 0.5f );
				const auto ly = std::floor( ( sh - dh ) * 0.5f );
				const auto img_a = static_cast< std::uint8_t >( 255.0f * reveal );

				dl.image( lx, ly, dw, dh, this->m_textures.intro_splash.resource.Get( ), xdraw::color{ 255, 255, 255, img_a } );

				anchor_x = lx;
				anchor_y = ly;
				anchor_w = dw;
				anchor_bottom = ly + dh;
			}
		}

		const auto emergence = smoothstep( 0.12f, 0.65f, this->m_intro_elapsed );

		const bool has_artwork = anchor_w > 4.0f && anchor_bottom > 1.0f;

		const float pad_x = 28.0f;
		const float track_w = std::clamp( has_artwork ? anchor_w + pad_x * 2.0f : sw * 0.38f, 200.0f, sw * 0.46f );

		const float track_center_x = has_artwork ? anchor_x + anchor_w * 0.5f : sw * 0.5f;
		const float track_left = track_center_x - track_w * 0.5f;

		const float bar_start_y = has_artwork ? anchor_bottom - 6.0f : sh * 0.58f;
		const float bar_rest_y = has_artwork ? anchor_bottom + 18.0f : sh * 0.58f + 28.0f;
		const float track_y = std::lerp( bar_start_y, bar_rest_y, emergence );

		// Indeterminate progress — short loop repeats for the whole intro; scene minimum duration handled above.
		constexpr float k_bar_cycle_sec{ 1.45f };
		const float t_norm = std::fmod( this->m_intro_bar_phase, k_bar_cycle_sec ) / k_bar_cycle_sec;

		const float track_h = 8.0f;
		const float k_bar_round = track_h * 0.5f;
		const auto bar_round = xdraw::corner_radius{ k_bar_round };

		const auto track_fill_a = static_cast< std::uint8_t >( static_cast< float >( tokens::col_accent.a ) * 0.2f * emergence );
		dl.rect_filled( track_left, track_y, track_w, track_h, tokens::col_accent.alpha( track_fill_a ), bar_round );

		const float clip_x = track_left;
		const float clip_y = track_y;
		const float clip_w = track_w;
		const float clip_h = track_h;

		dl.push_clip( clip_x, clip_y, clip_w, clip_h );

		float scale_x{};
		float tx_frac{};
		if ( t_norm <= 0.4f )
		{
			const float seg_u = smoothstep( 0.0f, 1.0f, t_norm / 0.4f );
			scale_x = std::lerp( 0.0f, 0.4f, seg_u );
			tx_frac = 0.0f;
		}
		else
		{
			const float seg_u = smoothstep( 0.0f, 1.0f, ( t_norm - 0.4f ) / ( 1.0f - 0.4f ) );
			scale_x = std::lerp( 0.4f, 0.5f, seg_u );
			tx_frac = seg_u;
		}

		const float bar_w = clip_w * scale_x;
		const float bar_x = clip_x + tx_frac * clip_w;

		if ( bar_w >= 1.0f )
		{
			const float bar_r = std::min( k_bar_round, bar_w * 0.5f );
			const auto value_a = static_cast< std::uint8_t >( static_cast< float >( tokens::col_accent.a ) * emergence );

			dl.rect_filled( bar_x, clip_y, bar_w, clip_h, tokens::col_accent.alpha( value_a ), xdraw::corner_radius{ bar_r } );
		}

		dl.pop_clip( );

		return true;
	}

	void menu::draw( )
	{
        if(!this->m_open || this->m_tab!=static_cast<int>(tab::list)) player_vote::cancel_preview();
        // retangulo de layout (invisivel): a largura e a da ilha de navegacao
        this->m_w = 780.0f;
		this->m_h = 610.0f;
        this->sync_mouse_capture();
        if(this->m_last_open!=this->m_open) {
            if(!this->m_open) this->cancel_mouse_interaction();
            this->m_last_open=this->m_open;
        }

		if ( !g_context.ui_assets_ready( ) )
		{
			this->draw_intro( );
			return;
		}

		if ( this->draw_intro( ) )
		{
			return;
		}

		xui::begin( );

		// binds::process (inside xui::begin) just updated the "all"-group values;
		// mirror bind-driven flips onto the per-weapon groups the features read,
		// menu open or not — propagate_from_all only runs while drawing "all".
		settings::g_combat.m_legitbot.sync_bound_from_all( );

		static bool concept_palette_initialized = false;
		if (!concept_palette_initialized && this->m_theme_preset == 0) {
			concept_palette_initialized = true;
			this->apply_theme_preset( 0 );
			// aparencia salva pelo popup da conta (paleta, cores, opacidade, raio)
			this->m_theme_preset = theme::load( );
		}
		this->sync_theme_style( );

		// "Animations" do popup da conta: velocidade de tudo que o menu anima
		// (abrir/fechar, cards, popups). Volta pra 1 em qualquer saida: quem
		// desenha depois do menu no mesmo frame anda no tempo normal.
		struct anim_speed_scope
		{
			explicit anim_speed_scope( float s ) { xdraw::set_time_scale( s ); }
			~anim_speed_scope( ) { xdraw::set_time_scale( 1.0f ); }
		} const anim_speed_guard{ theme::get( ).anim };

		{
			const auto dt = xdraw::delta_time( );
			const auto anim_speed = this->m_open ? 14.0f : 16.0f;
			const auto anim_target = this->m_open ? 1.0f : 0.0f;
			this->m_open_anim += ( anim_target - this->m_open_anim ) * std::min( anim_speed * dt, 1.0f );

			// Mola de abrir/fechar (liquid glass): o menu cresce de 96% a 100%
			// passando um fio do tamanho final (abrir) e encolhe sem quique
			// (fechar), junto do fade. So desenho: layout e hit-test nao mudam,
			// o clique vale no primeiro frame.
			static liquid::spring s_open_pop{};
			static bool s_open_prev{};
			s_open_pop.step( this->m_open ? 1.0 : 0.0, dt, this->m_open ? 22.0 : 30.0, this->m_open ? 0.62 : 1.0 );
			// cascata dos cards: recomeca quando o menu abre e na troca de pagina
			liquid::g_cascade.begin_frame( dt );
			if ( this->m_open && !s_open_prev )
			{
				liquid::g_cascade.restart( );
			}
			s_open_prev = this->m_open;

			// Derruba o painel 3d junto com o menu. Sem isto ele so morria no
			// timeout de 5 s do proprio preview, e a cena continuava rodando
			// escondida depois de o menu ja ter sumido da tela.
			{
				static auto was_open{ false };

				if ( was_open && !this->m_open )
				{
					features::preview::close( );
					features::esp::player::chams::set_preview_subtab( -1 );
				}

				was_open = this->m_open;
			}

			if (!this->m_open || this->m_tab != static_cast< int >( tab::skins )) menu::arm_skin_preview_capture(false);

			if ( this->m_open_anim < 0.01f && !this->m_open )
			{
				xui::end( );
				return;
			}

			const auto menu_reveal = xui::ease::out_cubic( this->m_open_anim );

			// Escala: tudo desenhado daqui ate o xui::end e escalado em torno de
			// (0,0) pelo xdraw; o menu inteiro trabalha em coordenadas logicas
			// (tela / escala), inclusive o mouse. Config carregada com escala
			// diferente mantem o centro do menu no mesmo ponto da tela.
			{
				auto& sc = settings::g_misc.menu_scale.value;
#ifdef AMPHS_PREVIEW
				// teste: AMPHS_UI_SCALE=<escala, ex 1.25> forca a escala no primeiro frame
				static bool s_env_scale_done{};
				if ( !s_env_scale_done )
				{
					s_env_scale_done = true;
					char buf[ 16 ]{};
					if ( GetEnvironmentVariableA( "AMPHS_UI_SCALE", buf, sizeof( buf ) ) > 0 )
						sc = static_cast< float >( std::atof( buf ) );
					// teste: AMPHS_PREVIEW_TAB=<aba>:<subaba>[:<secao>] abre direto numa pagina
					if ( GetEnvironmentVariableA( "AMPHS_PREVIEW_TAB", buf, sizeof( buf ) ) > 0 )
					{
						int tab{}, subtab{}, section{ -1 };
						if ( std::sscanf( buf, "%d:%d:%d", &tab, &subtab, &section ) >= 2 )
						{
							this->m_tab = tab;
							this->m_subtab = subtab;
							if ( section >= 0 ) s_nav_section = section;
						}
					}
				}
#endif
				if ( !std::isfinite( sc ) ) sc = 1.0f;
				sc = std::clamp( sc, k_ui_scale_min, k_ui_scale_max );
				// 96-104% vira 100% exato: escala quebrada deixa linha, icone e
				// texto meio borrados, e quase sempre e a borda arrastada sem querer
				if ( std::fabs( sc - 1.0f ) < 0.04f ) sc = 1.0f;
				if ( std::fabs( sc - this->m_ui_scale ) > 0.0005f )
				{
					if ( this->m_x >= 0.0f && this->m_y >= 0.0f )
					{
						const auto cx = ( this->m_x + this->m_w * 0.5f ) * this->m_ui_scale;
						const auto cy = ( this->m_y + this->m_h * 0.5f ) * this->m_ui_scale;
						this->m_x = std::floor( cx / sc - this->m_w * 0.5f );
						this->m_y = std::floor( cy / sc - this->m_h * 0.5f );
					}
					this->m_ui_scale = sc;
				}
			}

			// "Backdrop" do popup da conta: escurece o jogo atras do menu. Antes do
			// begin_scale (tela inteira em pixels reais) e na lista do menu, entao
			// fica por baixo dele e por cima do HUD; some junto com o fade.
			if ( const auto dim = theme::get( ).backdrop; dim > 0.001f )
			{
				const auto [vw, vh] = xdraw::viewport_size( );
				const auto a = std::clamp( dim * menu_reveal, 0.0f, 1.0f );
				xui::draw::current( ).rect_filled( 0.0f, 0.0f, static_cast< float >( vw ), static_cast< float >( vh ),
					xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( 255.0f * a ) } );
			}

			// borda/canto arrastavel (em pixels de tela, antes da conversao do mouse)
			this->handle_resize( menu_reveal );

			const auto ui_scale = this->m_ui_scale;
			const auto scale_mark = xdraw::begin_scale( );
			// texto do menu rasterizado no tamanho real da tela (nitido em qualquer escala)
			xdraw::set_text_scale( ui_scale );
			// a lente do vidro "assenta" junto com a mola: comeca forte e volta ao normal
			const auto open_pop = static_cast< float >( s_open_pop.x );
			xdraw::set_glass_fx( xdraw::glass_fx{ .lens = 1.0f + 1.1f * ( 1.0f - std::clamp( open_pop, 0.0f, 1.0f ) ) } );
			{
				auto& in = xui::ctx( ).input;
				in.mouse_x /= ui_scale;
				in.mouse_y /= ui_scale;
				in.prev_mouse_x /= ui_scale;
				in.prev_mouse_y /= ui_scale;
			}

			if ( this->m_x < 0.0f || this->m_y < 0.0f )
			{
				const auto [vw, vh] = xdraw::viewport_size( );
				this->m_x = std::floor( ( static_cast< float >( vw ) / ui_scale - this->m_w ) * 0.5f );
				this->m_y = std::floor( ( static_cast< float >( vh ) / ui_scale - this->m_h ) * 0.5f );
			}

			// nao deixa o menu fugir da tela (escala maior / resolucao menor)
			{
				const auto [vw, vh] = xdraw::viewport_size( );
				const auto lw = static_cast< float >( vw ) / ui_scale;
				const auto lh = static_cast< float >( vh ) / ui_scale;
				if ( lw > 0.0f && lh > 0.0f )
				{
					this->m_x = std::clamp( this->m_x, 40.0f - this->m_w, std::max( 0.0f, lw - 40.0f ) );
					this->m_y = std::clamp( this->m_y, 0.0f, std::max( 0.0f, lh - 40.0f ) );
				}
			}

			// Antes do begin_window de proposito: se o usuario esta girando o
			// modelo 3d, a janela nem chega a reivindicar o arraste.
			menu::arm_skin_preview_capture( this->m_open && this->m_tab == static_cast< int >( tab::skins ) );

			// Editor Lua flutuante por cima: o menu (desenhado antes) nao pode
			// receber o clique/scroll que cai dentro do editor. O rect e o do
			// frame anterior — o editor se desenha depois do menu.
			auto& lua_in = xui::ctx( ).input;
			struct saved_mouse_t { float x, y, scroll; bool clicked, down, rclicked, dbl, released; };
			std::optional<saved_mouse_t> lua_saved{};
			// calibracao do humanizer (modal, desenhada depois do menu): o menu
			// inteiro fica sem mouse enquanto ela esta aberta
			const auto calib_modal = humanizer_ui::calibration_active( );
			if ( calib_modal || this->lua_editor_hit( lua_in.mouse_x, lua_in.mouse_y ) )
			{
				lua_saved = saved_mouse_t{ lua_in.mouse_x, lua_in.mouse_y, lua_in.scroll_delta, lua_in.mouse_clicked,
					lua_in.mouse_down, lua_in.rmb_clicked, lua_in.mouse_double_clicked, lua_in.mouse_released };
				lua_in.mouse_x = lua_in.mouse_y = -100000.0f;
				lua_in.scroll_delta = 0.0f;
				lua_in.mouse_clicked = lua_in.rmb_clicked = lua_in.mouse_double_clicked = false;
				if ( calib_modal ) lua_in.mouse_down = false;
			}
			auto restore_lua_mouse = [ & ]
			{
				if ( !lua_saved ) return;
				lua_in.mouse_x = lua_saved->x;
				lua_in.mouse_y = lua_saved->y;
				lua_in.scroll_delta = lua_saved->scroll;
				lua_in.mouse_clicked = lua_saved->clicked;
				lua_in.mouse_down = lua_saved->down;
				lua_in.rmb_clicked = lua_saved->rclicked;
				lua_in.mouse_double_clicked = lua_saved->dbl;
				lua_in.mouse_released = lua_saved->released;
				lua_saved.reset( );
			};

			// Island: sem janela. O begin_window so guarda o retangulo de layout
			// (nao pinta nem recorta) e o menu e arrastado pela ilha do topo.
			xui::set_next_window_frameless( xui::rect{ this->m_x, this->m_y, this->m_w, k_island_h } );
			const auto window_open = xui::begin_window( "##menu", this->m_x, this->m_y, this->m_w, this->m_h, false, 200.0f, 200.0f, menu_reveal );
			if ( !window_open )
			{
				restore_lua_mouse( );
				return;
			}

			// Fonte padrao do menu: Plus Jakarta Sans (g_fonts.inter_medium agora e
			// Jakarta, ver fonts.cpp). O HUD segue na Inter primaria do xdraw, entao o
			// push e desfeito em qualquer saida deste bloco (escopo), nunca vaza.
			struct menu_font_scope
			{
				menu_font_scope( ) { xdraw::push_font( g_fonts.inter_medium[ fonts::size::normal ] ); }
				~menu_font_scope( ) { xdraw::pop_font( ); }
			} const menu_font{};

			const auto wx = this->m_x;
			const auto wy = this->m_y;
			const auto ww = this->m_w;
			const auto wh = this->m_h;

			const auto header_h = this->draw_top_bar( ww );

			// Telas que nao sao feitas de cards ganham um painel de vidro unico
			// (mesmo vidro dos cards) e desenham dentro dele como antes; nas
			// demais cada card flutua sozinho.
			const auto panel_page = this->m_tab == static_cast< int >( tab::skins );
			// (etapa 4: Recorder, Lua, Configs e List sairam da lista — cada uma desenha
			// os proprios cards de vidro com begin_child; Inventory fica no painel unico)

			auto content_x = wx;
			auto content_w = ww + k_column_gutter;
			auto body_y = wy + header_h;
			auto body_h = wh - header_h;
			auto& ui_style = xui::ctx( ).style;
			ui_style.card_glass = !panel_page;

			if ( panel_page )
			{
				glass_panel( xui::draw::current( ), xui::rect{ wx, body_y, ww, body_h }, xui::ctx( ).style.card_rounding );

				content_x = wx + k_panel_pad;
				content_w = ww - k_panel_pad * 2.0f;
				body_y += k_panel_pad;
				body_h -= k_panel_pad * 2.0f;
			}

			const auto col_w = ( content_w - tokens::gap ) * 0.5f;

			// troca de aba/sub-aba: o corpo entra com fade e sobe 10px (~280 ms)
			static int s_page_last_legit_view{ -1 };
			if ( this->m_page_last_tab != this->m_tab || this->m_page_last_subtab != this->m_subtab
				|| s_page_last_legit_view != this->m_legit_view )
			{
				if ( this->m_page_last_tab >= 0 )
				{
					this->m_page_anim = 0.0f;
					// os cards da pagina nova entram em cascata (begin_child do xui)
					liquid::g_cascade.restart( );
				}
				this->m_page_last_tab = this->m_tab;
				this->m_page_last_subtab = this->m_subtab;
				s_page_last_legit_view = this->m_legit_view;
			}
			// glass: entrada mais longa e suave (out_quint), sobe 10px
			this->m_page_anim = std::min( 1.0f, this->m_page_anim + dt / 0.28f );
			const auto page_t = 1.0f - std::pow( 1.0f - this->m_page_anim, 5.0f );

			this->m_body_x = content_x;
			this->m_body_y = body_y + std::floor( ( 1.0f - page_t ) * 10.0f );
			this->m_body_w = content_w;
			this->m_body_h = body_h;
			xui::layout::set_cursor( content_x - wx, body_y - wy );

			// Mouse em cima da busca (campo/lista) nao atravessa para os widgets
			// do corpo que estao embaixo da lista.
			auto& ui_input = xui::ctx( ).input;
			const auto block_body = this->m_search_mouse_blocked;
			const auto saved_mouse = std::array<float, 3>{ ui_input.mouse_x, ui_input.mouse_y, ui_input.scroll_delta };
			const auto saved_clicks = std::array<bool, 4>{ ui_input.mouse_clicked, ui_input.mouse_down, ui_input.rmb_clicked, ui_input.mouse_double_clicked };
			if ( block_body )
			{
				ui_input.mouse_x = ui_input.mouse_y = -100000.0f;
				ui_input.scroll_delta = 0.0f;
				ui_input.mouse_clicked = ui_input.mouse_down = ui_input.rmb_clicked = ui_input.mouse_double_clicked = false;
			}

			s_probe_tab = this->m_tab;
			s_probe_subtab = this->m_subtab;

			switch ( this->m_tab )
			{
			case static_cast< int >( tab::legitbot ): this->draw_legitbot( col_w ); break;
			case static_cast< int >( tab::visuals ):
				if ( this->m_subtab <= 2 )
				{
					this->draw_player( col_w );
				}
				else if ( this->m_subtab == 5 )
				{
					this->draw_materials( col_w );
				}
				else
				{
					this->draw_world( col_w );
				}
				break;
			case static_cast< int >( tab::skins ): this->draw_skins( col_w ); break;
			case static_cast< int >( tab::misc ): this->draw_misc( col_w ); break;
			case static_cast< int >( tab::config ): this->draw_config( col_w ); break;
			case static_cast< int >( tab::list ): this->draw_list( col_w ); break;
			case static_cast< int >( tab::movement ): this->draw_movement( col_w ); break;
			case static_cast< int >( tab::lua ): this->draw_lua( col_w ); break;
			case static_cast< int >( tab::grenades ): this->draw_grenades( col_w ); break;
			}

			s_probe_tab = -1;
			// so o corpo do menu tem card flutuante: editor Lua, paineis de
			// preview e popups (desenhados depois) seguem com o card plano
			ui_style.card_glass = false;

			// (o veu de fade da troca de pagina saiu com a janela: sem um fundo
			// unico ele virava um retangulo escuro piscando sobre o jogo; ficou
			// so a subida de 10px do corpo)

			if ( block_body )
			{
				ui_input.mouse_x = saved_mouse[ 0 ];
				ui_input.mouse_y = saved_mouse[ 1 ];
				ui_input.scroll_delta = saved_mouse[ 2 ];
				ui_input.mouse_clicked = saved_clicks[ 0 ];
				ui_input.mouse_down = saved_clicks[ 1 ];
				ui_input.rmb_clicked = saved_clicks[ 2 ];
				ui_input.mouse_double_clicked = saved_clicks[ 3 ];
			}

			// popup de shaders do seletor de material do chams (chams_material_picker.hpp):
			// fora dos popups de chams porque o xui nao empilha popups
			chams_picker::draw_shader_popup( );
			// idem pro seletor de ceu do shader sky (shader_sky_picker.hpp)
			sky_picker::draw_sky_popup( );

			// indexa as abas de funcoes uma vez por abertura da busca (fora da tela)
			if ( this->m_search_open && !this->m_search_crawled )
			{
				this->crawl_search_index( );
			}

			xui::end_window( );
			restore_lua_mouse( );

			// FORA da janela de proposito: o painel de preview do ESP fica ao lado
			// dela e seria recortado se desenhado dentro.
			this->submit_esp_preview( );
			this->submit_material_preview( );
			this->submit_item_preview( );
			this->draw_material_preview( menu_reveal );

			// editor Lua: janela propria, por cima do menu
			this->draw_lua_editor( menu_reveal );

			// calibracao do humanizer: por cima de tudo (popup do card AIMBOT abre)
			humanizer_ui::draw_calibration( this->m_open, menu_reveal, ui_scale );

			xui::end( );
			// abrir/fechar: sem janela pra crescer, o menu inteiro (ilha, cards,
			// popups) entra e sai em fade
			xdraw::fade_since( scale_mark, menu_reveal );
			// ... e a mola de escala, em torno do miolo do menu
			xdraw::scale_since( scale_mark, 0.96f + 0.04f * open_pop, this->m_x + this->m_w * 0.5f, this->m_y + this->m_h * 0.42f );
			xdraw::set_glass_fx( xdraw::glass_fx{} );
			xdraw::end_scale( scale_mark, ui_scale );
			xdraw::set_text_scale( 1.0f );
			this->draw_resize_hint( );

			// volta o mouse pra pixels de tela: o HUD (que roda antes do menu no
			// proximo frame) e o drain do proximo xui::begin trabalham em tela
			auto& in = xui::ctx( ).input;
			in.mouse_x *= ui_scale;
			in.mouse_y *= ui_scale;
			in.prev_mouse_x *= ui_scale;
			in.prev_mouse_y *= ui_scale;
			return;
		}
		xui::end( );
	}

	// Redimensionar arrastando a borda, como janela do Windows. O layout do
	// menu e fixo (m_w x m_h logicos), entao o tamanho vira escala: a proporcao
	// fica travada e o lado oposto ao arrastado fica parado. Tudo em pixels de
	// tela — roda antes de o mouse ser convertido pra coordenada logica.
	void menu::handle_resize( float reveal )
	{
		auto& c = xui::ctx( );
		auto& in = c.input;
		const auto s = this->m_ui_scale;
		const auto rx = this->m_x * s, ry = this->m_y * s;
		const auto rw = this->m_w * s, rh = this->m_h * s;
		const auto mx = in.mouse_x, my = in.mouse_y;
		const auto dt = xdraw::delta_time( );

		constexpr auto k_out{ 6.0f };    // faixa pra fora do canto
		constexpr auto k_corner{ 20.0f };

		const auto usable = this->m_open && reveal >= 0.98f;

		// Island: o retangulo de layout e invisivel, entao 4 bordas arrastaveis
		// sem moldura so confundiam (cursor de resize no meio do nada). Vale
		// apenas o canto inferior direito, onde o pegador e desenhado.
		const auto edges_at = [ & ]( ) -> int
		{
			if ( !usable ) return 0;
			const auto in_corner = mx >= rx + rw - k_corner && mx <= rx + rw + k_out
				&& my >= ry + rh - k_corner && my <= ry + rh + k_out;
			return in_corner ? ( 2 | 8 ) : 0;
		};

		const auto others_busy = c.active_window != 0 || c.active_slider != 0 || c.active_text_input != 0
			|| c.active_child_scroll != 0 || xui::overlays::has_any( ) || this->m_search_mouse_blocked;

		this->m_resize_hover = this->m_resize_edges ? this->m_resize_edges : ( others_busy ? 0 : edges_at( ) );

		if ( !this->m_resize_edges && this->m_resize_hover && in.mouse_clicked )
		{
			// duplo clique na borda volta pra 100%
			if ( in.mouse_double_clicked )
			{
				settings::g_misc.menu_scale.value = 1.0f;
				in.mouse_clicked = in.mouse_down = in.mouse_double_clicked = false;
				return;
			}

			this->m_resize_edges = this->m_resize_hover;
			this->m_resize_mx = mx;
			this->m_resize_my = my;
			this->m_resize_rx = rx;
			this->m_resize_ry = ry;
			this->m_resize_rw = rw;
			this->m_resize_rh = rh;
		}

		if ( this->m_resize_edges )
		{
			if ( !in.mouse_down || !usable )
			{
				this->m_resize_edges = 0;
			}
			else
			{
				const auto e = this->m_resize_edges;
				const auto dx = mx - this->m_resize_mx;
				const auto dy = my - this->m_resize_my;

				// escala candidata por eixo; no canto vale a que cresceu mais
				auto sx = -1.0f, sy = -1.0f;
				if ( e & 1 ) sx = ( this->m_resize_rw - dx ) / this->m_w;
				if ( e & 2 ) sx = ( this->m_resize_rw + dx ) / this->m_w;
				if ( e & 4 ) sy = ( this->m_resize_rh - dy ) / this->m_h;
				if ( e & 8 ) sy = ( this->m_resize_rh + dy ) / this->m_h;

				auto ns = std::clamp( std::max( sx, sy ), k_ui_scale_min, k_ui_scale_max );

				// nao passa do tamanho da tela
				const auto [vw, vh] = xdraw::viewport_size( );
				if ( vw > 0 && vh > 0 )
				{
					const auto fit = std::min( static_cast< float >( vw ) / this->m_w, static_cast< float >( vh ) / this->m_h );
					ns = std::max( k_ui_scale_min, std::min( ns, fit ) );
				}

				const auto nw = this->m_w * ns, nh = this->m_h * ns;
				// lado oposto fica parado; arrastando so uma borda, o outro eixo cresce centralizado
				auto nx = this->m_resize_rx, ny = this->m_resize_ry;
				if ( e & 1 ) nx = this->m_resize_rx + this->m_resize_rw - nw;
				else if ( !( e & 2 ) ) nx = this->m_resize_rx + ( this->m_resize_rw - nw ) * 0.5f;
				if ( e & 4 ) ny = this->m_resize_ry + this->m_resize_rh - nh;
				else if ( !( e & 8 ) ) ny = this->m_resize_ry + ( this->m_resize_rh - nh ) * 0.5f;

				this->m_ui_scale = ns;
				settings::g_misc.menu_scale.value = ns;
				this->m_x = nx / ns;
				this->m_y = ny / ns;
			}

			// o clique e da borda: nada embaixo (janela, widgets) pode pegar
			in.mouse_clicked = in.mouse_down = in.mouse_double_clicked = false;
		}

		const auto target = this->m_resize_edges ? 1.0f : ( this->m_resize_hover ? 0.6f : 0.0f );
		this->m_resize_anim += ( target - this->m_resize_anim ) * std::min( 18.0f * dt, 1.0f );

		// cursor de redimensionar do Windows (onde o cursor do SO aparece)
		if ( this->m_resize_hover )
		{
			const auto e = this->m_resize_hover;
			const auto diag_main = ( ( e & 1 ) && ( e & 4 ) ) || ( ( e & 2 ) && ( e & 8 ) );
			const auto diag_anti = ( ( e & 2 ) && ( e & 4 ) ) || ( ( e & 1 ) && ( e & 8 ) );
			const auto id = diag_main ? IDC_SIZENWSE : diag_anti ? IDC_SIZENESW : ( e & 3 ) ? IDC_SIZEWE : IDC_SIZENS;
			SetCursor( LoadCursor( nullptr, id ) );
		}
	}

	// Realce da borda sob o mouse + pegador no canto inferior direito.
	// Desenhado em pixels de tela, depois do end_scale.
	void menu::draw_resize_hint( ) const
	{
		const auto s = this->m_ui_scale;
		const auto rx = this->m_x * s, ry = this->m_y * s;
		const auto rw = this->m_w * s, rh = this->m_h * s;
		auto& dl = xdraw::get( xdraw::layer::top );
		const auto a = this->m_resize_anim;

		// pegador sempre visivel (discreto): 3 tracos diagonais no canto do
		// retangulo de layout; acende no accent com o mouse em cima. Some junto
		// com o menu (fade de abrir/fechar). Sem janela nao ha mais borda pra
		// realcar — o canto e o unico ponto de redimensionar.
		{
			const auto fade = std::clamp( this->m_open_anim, 0.0f, 1.0f );
			auto col = xui::lerp( tokens::col_text.alpha( 90 ), tokens::col_accent.alpha( 255 ), std::clamp( a * 1.4f, 0.0f, 1.0f ) );
			col.a = static_cast< std::uint8_t >( static_cast< float >( col.a ) * fade );
			const auto x1 = rx + rw - 4.0f, y1 = ry + rh - 4.0f;
			for ( int i = 0; i < 3; ++i )
			{
				const auto d = 4.0f + static_cast< float >( i ) * 4.0f;
				dl.line( x1 - d, y1, x1, y1 - d, xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( 110.0f * fade ) }, 2.6f );
				dl.line( x1 - d, y1, x1, y1 - d, col, 1.3f );
			}
		}

		if ( a < 0.02f || !this->m_resize_hover )
		{
			return;
		}

		// porcentagem enquanto arrasta
		if ( this->m_resize_edges )
		{
			char buf[ 16 ]{};
			std::snprintf( buf, sizeof( buf ), "%d%%", static_cast< int >( std::lround( s * 100.0f ) ) );
			const auto [tw, th] = xdraw::measure_text( buf );
			const auto bx = rx + rw - tw - 22.0f, by = ry + rh - th - 18.0f;
			dl.rect_filled( bx - 6.0f, by - 3.0f, tw + 12.0f, th + 6.0f, tokens::col_dark.alpha( 220 ), xdraw::corner_radius{ 4.0f } );
			dl.text( bx, by, buf, tokens::col_text );
		}
	}

	void menu::shutdown( ) const
	{
        g_widgets.shutdown_music();
        player_reputation::shutdown();
        features::misc::region_changer::shutdown();
		if ( this->m_mouse_captured && addresses::globals::input_system )
		{
			memory::call_vfunc<void>( addresses::globals::input_system, 76, this->m_saved_relative_mouse != 0 );
		}
	}

	void menu::apply_saved_cursor( )
	{
		if ( !this->m_has_saved_cursor )
		{
			return;
		}

		const auto vx = GetSystemMetrics( SM_XVIRTUALSCREEN );
		const auto vy = GetSystemMetrics( SM_YVIRTUALSCREEN );
		const auto vw = GetSystemMetrics( SM_CXVIRTUALSCREEN );
		const auto vh = GetSystemMetrics( SM_CYVIRTUALSCREEN );

		const auto x = std::clamp( this->m_saved_cursor_x, vx, vx + std::max( 1, vw ) - 1 );
		const auto y = std::clamp( this->m_saved_cursor_y, vy, vy + std::max( 1, vh ) - 1 );

		SetCursorPos( x, y );
		SetCursor( LoadCursor( nullptr, IDC_ARROW ) );
	}

	namespace {
		// aba aberta por ultimo no popup da conta: reabrir o popup volta nela
		int g_user_popup_page{};

		// amphs user popup (avatar/footer click) rebuilt on top of the base overlay system:
		// same container scale+alpha reveal as color_picker_overlay, same per-row stagger+slide
		// as the bind/context popups. Color rows spawn the native animated color picker.
		// 2026-11-11: duas abas — Theme (paleta, cores, claro/escuro) e Style (vidro,
		// escala, animacoes, escurecer o jogo, tecla do menu). Reset/Safe Mode/rodape
		// ficam embaixo das duas; a altura da pagina anima na troca de aba.
		class user_popup_overlay final : public xui::overlay
		{
		public:
			struct icon_refs
			{
				ID3D11ShaderResourceView* avatar{};
				ID3D11ShaderResourceView* palette{};
				int palette_w{}, palette_h{};
				ID3D11ShaderResourceView* gear{};
				int gear_w{}, gear_h{};
				ID3D11ShaderResourceView* moon{};
				int moon_w{}, moon_h{};
			};

			user_popup_overlay( std::uintptr_t id, const xui::rect& anchor ) : overlay{ id, anchor }
			{
				this->m_page = std::clamp( g_user_popup_page, 0, 1 );
			}

			void set_icons( const icon_refs& ic ) { this->m_icons = ic; }

			[[nodiscard]] std::uintptr_t picker_id( int i ) const { return this->m_id + 0x1000 + static_cast< std::uintptr_t >( i ); }

			[[nodiscard]] bool hit_test( float x, float y ) const override
			{
				return this->get_popup( ).contains( x, y ) || this->m_anchor.contains( x, y );
			}

			bool process_input( const xui::input_state& input ) override
			{
				if ( this->m_closing || this->m_open_anim < .95f )
				{
					return false;
				}

				// "Menu Key" esperando tecla: a primeira tecla valida vira a tecla
				// do menu. Esc cancela, Backspace volta pro Insert; modificador
				// sozinho e botao do mouse nao contam (o Insert segue valendo
				// sempre, cheat.cpp).
				if ( this->m_capturing )
				{
					for ( const auto key : input.key_presses( ) )
					{
						if ( key == VK_ESCAPE )
						{
							this->m_capturing = false;
							return true;
						}
						if ( key == VK_BACK )
						{
							settings::g_misc.menu_key.value = VK_INSERT;
							this->m_capturing = false;
							return true;
						}
						if ( !bindable_menu_key( key ) )
						{
							continue;
						}
						settings::g_misc.menu_key.value = key;
						this->m_capturing = false;
						return true;
					}
				}

				const auto popup = this->get_popup( );
				const auto inside = popup.contains( input.mouse_x, input.mouse_y );

				if ( input.mouse_clicked && !inside && !this->m_anchor.contains( input.mouse_x, input.mouse_y ) )
				{
					this->close_with_children( );
					return true;
				}

				if ( input.mouse_clicked && inside )
				{
					const auto r = this->layout_rows( popup );
					// clique em qualquer lugar desarma a espera de tecla; no proprio
					// "Menu Key" ele alterna
					const auto was_capturing = this->m_capturing;
					this->m_capturing = false;

					for ( int i = 0; i < 2; ++i )
					{
						if ( r.tab[ i ].contains( input.mouse_x, input.mouse_y ) )
						{
							this->set_page( i );
							return true;
						}
					}

					if ( this->m_page == 0 && this->page_click_theme( r, input ) )
					{
						return true;
					}

					if ( this->m_page == 1 )
					{
						for ( int i = 0; i < k_sliders; ++i )
						{
							if ( hit( r.slider_bar[ i ], 3.0f, input.mouse_x, input.mouse_y ) )
							{
								this->m_pending_scale = this->current_scale( );
								this->m_drag = i;
								this->drag_to( i, r.slider_bar[ i ], input.mouse_x );
								return true;
							}
						}

						if ( r.menu_key.contains( input.mouse_x, input.mouse_y ) )
						{
							this->m_capturing = !was_capturing;
							return true;
						}
					}

					if ( r.reset.contains( input.mouse_x, input.mouse_y ) )
					{
						theme::reset( );
						g_menu.apply_theme_preset( 0 );
						settings::g_misc.menu_scale.value = 1.0f;
						return true;
					}

					if ( r.safe_mode.contains( input.mouse_x, input.mouse_y ) )
					{
						settings::g_misc.safe_mode.value = !settings::g_misc.safe_mode.value;
						return true;
					}

					return true;
				}

				return inside;
			}

			void render( const xui::style& st, const xui::input_state& input ) override
			{
				const auto dt = xdraw::delta_time( );
				auto& dl = xdraw::get( xdraw::layer::top );

				this->m_open_anim = std::clamp(this->m_open_anim + (this->m_closing ? -dt / .14f : dt / .22f), 0.f, 1.f);

				if ( this->m_open_anim < 0.01f && this->m_closing )
				{
					this->m_closed = true;
					return;
				}

				// troca de aba: a pagina nova entra em cascata e a altura do
				// popup acompanha (o bloco de baixo desce/sobe junto)
				this->m_page_anim = std::min( 1.0f, this->m_page_anim + dt / 0.22f );
				{
					const auto target = this->page_height( this->m_page );
					if ( this->m_page_h <= 0.0f )
					{
						this->m_page_h = target;
					}
					else
					{
						this->m_page_h += ( target - this->m_page_h ) * std::min( 18.0f * dt, 1.0f );
						if ( std::fabs( target - this->m_page_h ) < 0.5f )
						{
							this->m_page_h = target;
						}
					}
				}

				const auto popup = this->get_popup( );

				// Pickers: 0 accent, 1 controles, 2 texto, 3 fundo. Texto e fundo
				// arrastam os tokens derivados (apagado; camada dos cards e popups).
				if ( xui::consume_color_picker_change( this->picker_id( 0 ) ) )
				{
					theme::mark_dirty( );
				}
				if ( xui::consume_color_picker_change( this->picker_id( 1 ) ) )
				{
					theme::mark_dirty( );
				}
				if ( xui::consume_color_picker_change( this->picker_id( 2 ) ) )
				{
					theme::derive_from_text( );
					theme::mark_dirty( );
				}
				if ( xui::consume_color_picker_change( this->picker_id( 3 ) ) )
				{
					theme::derive_from_background( );
					theme::mark_dirty( );
				}

				// arraste dos sliders: comeca no clique e segue o mouse enquanto o
				// botao estiver preso, mesmo fora da barra. A escala so vale ao
				// soltar: aplicada ao vivo ela muda o tamanho do proprio popup
				// debaixo do mouse e o valor pula.
				if ( this->m_drag >= 0 )
				{
					if ( input.mouse_down && !this->m_closing )
					{
						this->drag_to( this->m_drag, this->layout_rows( popup ).slider_bar[ this->m_drag ], input.mouse_x );
					}
					else
					{
						if ( this->m_drag == s_scale )
						{
							settings::g_misc.menu_scale.value = this->m_pending_scale;
						}
						this->m_drag = -1;
					}
				}

				const auto ease_t = xui::ease::out_cubic( this->m_open_anim );
				const auto alpha_mult = amphs_concept::capsule_shell(dl, popup.x, popup.y, popup.w, popup.h, this->m_open_anim, tokens::col_elevated, tokens::col_accent);
				const auto scale = 0.96f + ease_t * 0.04f;

				const auto sw = popup.w * scale;
				const auto sh = popup.h * scale;
				const auto sx = popup.x + ( popup.w - sw ) * 0.5f;
				const auto sy = popup.y + ( popup.h - sh ) * 0.5f;

				dl.push_clip( sx, sy, sw, sh );

				// visual minimalista (teste 2026-10-05): sem as anfetaminas caindo
				( void )this->m_pills;

				const auto r = this->layout_rows( popup );
				// Aviso do Safe Mode: marcado durante a linha, desenhado por
				// ultimo para ficar por cima do resto do popup.
				struct { bool show; float slide; float ia; } safe_warning{};
				const auto user = session::get( );
				const auto username = user.username.empty( ) ? std::string{ "user" } : user.username;

				// slot = estado da animacao da linha; order = atraso na abertura;
				// page_k >= 0 = linha da pagina (entra de novo na troca de aba)
				auto stagger = [ & ]( int slot, int order, int page_k = -1 ) -> std::pair<float, float>
					{
						const auto item_delay = static_cast< float >( std::min( order, 12 ) ) * 0.025f;
						auto item_progress = std::clamp( this->m_open_anim - item_delay, 0.0f, 1.0f ) / ( 1.0f - std::min( item_delay, 0.3f ) );
						if ( page_k >= 0 )
						{
							const auto page_delay = static_cast< float >( page_k ) * 0.02f;
							item_progress = std::min( item_progress, std::clamp( this->m_page_anim - page_delay, 0.0f, 1.0f ) / ( 1.0f - page_delay ) );
						}
						auto& ia = this->m_item_anims[ slot ];
						ia = std::min( ia + 20.0f * dt, item_progress );

						const auto item_ease = xui::ease::out_cubic( ia );
						return { item_ease * alpha_mult, ( 1.0f - item_ease ) * 6.0f };
					};

				// ---- header: avatar + username + badge ------------------------------------
				{
					const auto [ia, slide] = stagger( 0, 0 );
					const auto a8 = [ & ]( float base ) { return static_cast< std::uint8_t >( base * ia ); };

					const auto av = 38.0f;
					const auto av_x = r.header.x;
					const auto av_y = r.header.y + ( r.header.h - av ) * 0.5f + slide;

					if ( this->m_icons.avatar )
					{
						dl.image( std::floor( av_x ), std::floor( av_y ), av, av, this->m_icons.avatar, xdraw::corner_radius{ av * 0.5f }, xdraw::color{ 255, 255, 255, a8( 255.0f ) } );
					}
					else
					{
						dl.circle_filled( av_x + av * 0.5f, av_y + av * 0.5f, av * 0.5f, tokens::col_text.alpha( a8( 30.0f ) ) );

						const char initial[ 2 ]{ static_cast< char >( std::toupper( static_cast< unsigned char >( username[ 0 ] ) ) ), '\0' };
						const auto [tw, th] = xdraw::measure_text( initial );
						dl.text( std::floor( av_x + ( av - tw ) * 0.5f ), std::floor( av_y + ( av - th ) * 0.5f ), initial, tokens::col_text.alpha( a8( 235.0f ) ) );
					}

					const auto tx = av_x + av + 10.0f;
					dl.text( tx, r.header.y + 8.0f + slide, username, tokens::col_text.alpha( a8( 235.0f ) ) );

					const auto badge_text = user.is_admin ? "ADMIN" : ( user.plan.empty( ) ? "USER" : user.plan.c_str( ) );
					const auto badge_col = user.is_admin ? xdraw::color{ 235, 80, 90, 255 } : tokens::col_accent;
					const auto [bw, bh] = xdraw::measure_text( badge_text );
					const auto badge = xui::rect{ tx, r.header.y + 28.0f + slide, bw + 12.0f, bh + 4.0f };

					dl.rect_filled( badge.x, badge.y, badge.w, badge.h, badge_col.alpha( a8( 34.0f ) ), xdraw::corner_radius{ 5.0f } );
					dl.rect( badge.x, badge.y, badge.w, badge.h, badge_col.alpha( a8( 150.0f ) ), xdraw::corner_radius{ 5.0f } );
					dl.text( badge.x + 6.0f, badge.y + 2.0f, badge_text, badge_col.alpha( a8( 235.0f ) ) );
				}

				// ---- abas: Theme | Style (segmentado, pilula desliza) ----------------------
				{
					const auto [ia, slide] = stagger( 1, 1 );
					const auto a8 = [ & ]( float base ) { return static_cast< std::uint8_t >( base * ia ); };
					const auto& tr = r.tabs;

					dl.rect_filled( tr.x, tr.y + slide, tr.w, tr.h, tokens::col_text.alpha( a8( 18.0f ) ), xdraw::corner_radius{ 8.0f } );

					const auto pos = xui::anim::lerp( this->m_id + 500, static_cast< float >( this->m_page ), 16.0f );
					const auto half = tr.w * 0.5f;
					auto pill = st.seg_active;
					pill.a = static_cast< std::uint8_t >( static_cast< float >( pill.a ) * ia );
					dl.rect_filled( tr.x + 2.0f + pos * half, tr.y + 2.0f + slide, half - 4.0f, tr.h - 4.0f, pill, xdraw::corner_radius{ 6.0f } );

					static constexpr const char* k_tab_labels[ 2 ]{ "Theme", "Style" };
					for ( int i = 0; i < 2; ++i )
					{
						const auto& t = r.tab[ i ];
						const auto hovered = !this->m_closing && t.contains( input.mouse_x, input.mouse_y );
						const auto ha = xui::anim::lerp( this->m_id + 510 + i, hovered ? 1.0f : 0.0f, 14.0f );
						const auto on = std::clamp( 1.0f - std::fabs( pos - static_cast< float >( i ) ), 0.0f, 1.0f );
						auto txt = xui::lerp( xui::lerp( tokens::col_text_dim, tokens::col_text, ha * 0.6f ), tokens::col_text, on );
						txt.a = a8( 235.0f );
						const auto [tw, th] = xdraw::measure_text( k_tab_labels[ i ] );
						dl.text( std::floor( t.x + ( t.w - tw ) * 0.5f ), std::floor( t.y + ( t.h - th ) * 0.5f + slide ), k_tab_labels[ i ], txt );
					}
				}

				// ---- pagina (recortada na altura animada) ----------------------------------
				dl.push_clip( popup.x, r.page_top - 2.0f, popup.w, r.page_h + 4.0f );
				const auto page_fade = xui::ease::out_cubic( this->m_page_anim ) * alpha_mult;

				if ( this->m_page == 0 )
				{
					// ---- palette ---------------------------------------------------------------
					{
						const auto [ia, slide] = stagger( 2, 2, 0 );
						this->draw_row_icon( dl, r.palette, slide, ia, this->m_icons.palette, this->m_icons.palette_w, this->m_icons.palette_h );
						dl.text( r.palette.x + 24.0f, r.palette.y + ( r.palette.h - 15.0f ) * 0.5f + slide, "Palette", tokens::col_text.alpha( static_cast< std::uint8_t >( 225.0f * ia ) ) );

						const auto current = theme::get( ).preset;
						for ( int i = 0; i < theme::k_palettes; ++i )
						{
							const auto& d = r.palette_dot[ i ];
							const auto hovered = !this->m_closing && hit( d, 3.0f, input.mouse_x, input.mouse_y );
							const auto ha = xui::anim::lerp( this->m_id + 300 + i, hovered ? 1.0f : 0.0f, 14.0f );
							const auto sel = xui::anim::lerp( this->m_id + 320 + i, current == i ? 1.0f : 0.0f, 14.0f );
							const auto cx = d.center_x( );
							const auto cy = d.center_y( ) + slide;

							dl.circle_filled( cx, cy, 5.5f + ha, theme::palette_swatch( i ).alpha( static_cast< std::uint8_t >( 255.0f * ia ) ) );
							if ( sel > 0.01f )
							{
								dl.circle( cx, cy, 9.0f, tokens::col_text.alpha( static_cast< std::uint8_t >( 215.0f * sel * ia ) ), 1.5f );
							}
						}
					}

					// ---- color rows ------------------------------------------------------------
					static constexpr const char* k_row_labels[ k_colors ]{ "Accent Color", "Controls", "Text Color", "Background" };
					const xdraw::color k_row_values[ k_colors ]{ tokens::col_accent, theme::get( ).control, tokens::col_text, tokens::col_dark };

					for ( int i = 0; i < k_colors; ++i )
					{
						const auto [ia, slide] = stagger( 3 + i, 3 + i, 1 + i );
						this->draw_row_base( dl, input, r.color[ i ], ia, slide, 100 + i );

						this->draw_row_icon( dl, r.color[ i ], slide, ia, this->m_icons.palette, this->m_icons.palette_w, this->m_icons.palette_h );
						dl.text( r.color[ i ].x + 24.0f, r.color[ i ].y + ( r.color[ i ].h - 15.0f ) * 0.5f + slide, k_row_labels[ i ], tokens::col_text.alpha( static_cast< std::uint8_t >( 225.0f * ia ) ) );

						const auto& sr = r.swatch[ i ];
						const auto picker_open = xui::overlays::is_open( this->picker_id( i ) );
						const auto sw_hover = sr.contains( input.mouse_x, input.mouse_y ) || picker_open;
						const auto sw_anim = xui::anim::lerp( this->m_id + 400 + i, sw_hover ? 1.0f : 0.0f, 14.0f );

						auto solid = k_row_values[ i ];
						solid.a = 255;
						dl.rect_filled( sr.x, sr.y + slide, sr.w, sr.h, solid.alpha( static_cast< std::uint8_t >( 255.0f * ia ) ), xdraw::corner_radius{ 4.0f } );
						dl.rect( sr.x - 1.0f, sr.y + slide - 1.0f, sr.w + 2.0f, sr.h + 2.0f, tokens::col_text.alpha( static_cast< std::uint8_t >( ( 40.0f + 140.0f * sw_anim ) * ia ) ), xdraw::corner_radius{ 5.0f } );
					}

					this->separator( dl, r.theme_sep_y, popup, page_fade );

					// ---- appearance ------------------------------------------------------------
					{
						const auto [ia, slide] = stagger( 7, 7, 5 );
						this->draw_row_icon( dl, r.appearance, slide, ia, this->m_icons.moon, this->m_icons.moon_w, this->m_icons.moon_h );
						dl.text( r.appearance.x + 24.0f, r.appearance.y + ( r.appearance.h - 15.0f ) * 0.5f + slide, "Appearance", tokens::col_text.alpha( static_cast< std::uint8_t >( 225.0f * ia ) ) );
					}

					{
						const auto [ia, slide] = stagger( 8, 8, 6 );
						const auto light_active = ( g_menu.theme_preset( ) == theme::k_light );
						this->theme_button( dl, input, r.btn_dark, "Dark Theme", !light_active, ia, slide, 200 );
						this->theme_button( dl, input, r.btn_light, "Light Theme", light_active, ia, slide, 201 );
					}
				}
				else
				{
					// ---- sliders: vidro (opacidade, raio, blur, borda, sombra) e menu
					// (escala, animacoes, escurecer o jogo) ----------------------------------
					static constexpr const char* k_slider_labels[ k_sliders ]{ "Opacity", "Rounding", "Blur", "Border", "Shadow", "Scale", "Animations", "Backdrop" };

					for ( int i = 0; i < k_sliders; ++i )
					{
						const auto [ia, slide] = stagger( 9 + i, 2 + i, i );
						const auto a8 = [ & ]( float base ) { return static_cast< std::uint8_t >( base * ia ); };
						const auto& row = r.slider[ i ];
						const auto& bar = r.slider_bar[ i ];

						this->draw_row_base( dl, input, row, ia, slide, 120 + i );
						dl.circle_filled( row.x + 8.0f, row.center_y( ) + slide, 3.0f, tokens::col_text_dim.alpha( a8( 200.0f ) ) );
						dl.text( row.x + 24.0f, row.y + ( row.h - 15.0f ) * 0.5f + slide, k_slider_labels[ i ], tokens::col_text.alpha( a8( 225.0f ) ) );

						const auto t = this->slider_t( i );

						const auto bar_rounding = xdraw::corner_radius{ 6.0f };
						dl.rect_filled( bar.x, bar.y + slide, bar.w, bar.h, tokens::col_text.alpha( a8( 26.0f ) ), bar_rounding );

						const auto fill_w = std::max( 4.0f, std::floor( std::clamp( t, 0.0f, 1.0f ) * bar.w ) );
						dl.push_clip( bar.x, bar.y + slide, fill_w, bar.h );
						dl.rect_filled( bar.x, bar.y + slide, bar.w, bar.h, theme::get( ).control.alpha( a8( 255.0f ) ), bar_rounding );
						dl.pop_clip( );

						char value[ 24 ]{};
						this->slider_value( i, value, sizeof( value ) );

						const auto [tw, th] = xdraw::measure_text( value );
						dl.text( std::floor( bar.right( ) - tw - 7.0f ), std::floor( bar.y + ( bar.h - th ) * 0.5f + slide ), value, tokens::col_text.alpha( a8( 235.0f ) ) );

						if ( i == k_glass_sliders - 1 )
						{
							this->separator( dl, r.style_sep_y, popup, page_fade );
						}
					}

					// ---- menu key: chip com a tecla; clique arma a captura -----------------
					{
						const auto [ia, slide] = stagger( 9 + k_sliders, 2 + k_sliders, k_sliders );
						const auto a8 = [ & ]( float base ) { return static_cast< std::uint8_t >( base * ia ); };
						const auto& row = r.menu_key;

						this->draw_row_base( dl, input, row, ia, slide, 130 );
						dl.circle_filled( row.x + 8.0f, row.center_y( ) + slide, 3.0f, tokens::col_text_dim.alpha( a8( 200.0f ) ) );
						dl.text( row.x + 24.0f, row.y + ( row.h - 15.0f ) * 0.5f + slide, "Menu Key", tokens::col_text.alpha( a8( 225.0f ) ) );

						char key_label[ 32 ]{};
						if ( this->m_capturing )
						{
							std::snprintf( key_label, sizeof( key_label ), "Press a key" );
						}
						else
						{
							std::snprintf( key_label, sizeof( key_label ), "%s", xui::vk_name( settings::g_misc.menu_key.value ) );
							key_label[ 0 ] = static_cast< char >( std::toupper( static_cast< unsigned char >( key_label[ 0 ] ) ) );
						}

						const auto cap = xui::anim::lerp( this->m_id + 131, this->m_capturing ? 1.0f : 0.0f, 14.0f );
						const auto [tw, th] = xdraw::measure_text( key_label );
						const auto chip_w = std::max( 46.0f, std::floor( tw ) + 18.0f );
						const auto chip = xui::rect{ row.right( ) - chip_w, row.y + ( row.h - 20.0f ) * 0.5f, chip_w, 20.0f };

						auto bg = xui::lerp( tokens::col_text.alpha( 26 ), tokens::col_accent.alpha( 64 ), cap );
						bg.a = static_cast< std::uint8_t >( static_cast< float >( bg.a ) * ia );
						dl.rect_filled( chip.x, chip.y + slide, chip.w, chip.h, bg, xdraw::corner_radius{ 6.0f } );
						if ( cap > 0.01f )
						{
							dl.rect( chip.x, chip.y + slide, chip.w, chip.h, tokens::col_accent.alpha( a8( 170.0f * cap ) ), xdraw::corner_radius{ 6.0f } );
						}

						auto txt = xui::lerp( tokens::col_text, tokens::col_accent, cap );
						txt.a = a8( 235.0f );
						dl.text( std::floor( chip.x + ( chip.w - tw ) * 0.5f ), std::floor( chip.y + ( chip.h - th ) * 0.5f + slide ), key_label, txt );
					}
				}

				dl.pop_clip( );

				// volta paleta, cores, vidro, escala e animacoes ao padrao
				{
					const auto [ia, slide] = stagger( 20, 10 );
					const auto hovered = !this->m_closing && r.reset.contains( input.mouse_x, input.mouse_y );
					const auto ha = xui::anim::lerp( this->m_id + 230, hovered ? 1.0f : 0.0f, 14.0f );

					dl.rect_filled( r.reset.x, r.reset.y + slide, r.reset.w, r.reset.h, tokens::col_text.alpha( static_cast< std::uint8_t >( ( 12.0f + 18.0f * ha ) * ia ) ), xdraw::corner_radius{ 8.0f } );

					static constexpr const char* k_reset_label{ "Reset to default" };
					auto txt = xui::lerp( tokens::col_text_dim, tokens::col_text, ha );
					txt.a = static_cast< std::uint8_t >( 235.0f * ia );
					const auto [tw, th] = xdraw::measure_text( k_reset_label );
					dl.text( std::floor( r.reset.x + ( r.reset.w - tw ) * 0.5f ), std::floor( r.reset.y + ( r.reset.h - th ) * 0.5f + slide ), k_reset_label, txt );
				}

				this->separator( dl, r.reset.bottom( ) + 5.0f, popup, alpha_mult );

				// ---- safe mode -------------------------------------------------------------
				// Ligado, clampa o legit (legitbot::effective_group). Fica separado das
				// opcoes de aparencia: e a unica linha daqui que muda o jogo.
				{
					const auto [ia, slide] = stagger( 21, 11 );
					this->draw_row_base( dl, input, r.safe_mode, ia, slide, 110 );
					this->draw_row_icon( dl, r.safe_mode, slide, ia, this->m_icons.gear, this->m_icons.gear_w, this->m_icons.gear_h );
					dl.text( r.safe_mode.x + 24.0f, r.safe_mode.y + ( r.safe_mode.h - 15.0f ) * 0.5f + slide, "Safe Mode", tokens::col_text.alpha( static_cast< std::uint8_t >( 225.0f * ia ) ) );

					const auto enabled = settings::g_misc.safe_mode.value;
					const auto t = xui::anim::lerp( this->m_id + 222, enabled ? 1.0f : 0.0f, 16.0f );
					const auto& tr = r.safe_mode_toggle;
					// Trilho desligado = tinta do texto em alfa baixo (vidro claro no
					// escuro, cinza no claro); ligado = a cor dos controles. Bolinha
					// sempre branca: com a cor do texto ela sumia no trilho ligado do
					// tema claro (preto no preto).
					auto track = xui::lerp( tokens::col_text.alpha( 46 ), theme::get( ).control.alpha( 255 ), t );
					track.a = static_cast< std::uint8_t >( static_cast< float >( track.a ) * ia );

					const auto knob_x = tr.x + tr.h * 0.5f + ( tr.w - tr.h ) * t;
					dl.rect_filled( tr.x, tr.y + slide, tr.w, tr.h, track, xdraw::corner_radius{ tr.h * 0.5f } );
					dl.circle_filled( knob_x, tr.center_y( ) + slide + 0.7f, tr.h * 0.5f - 2.6f, xdraw::color{ 0, 0, 0, static_cast< std::uint8_t >( 50.0f * ia ) } );
					dl.circle_filled( knob_x, tr.center_y( ) + slide, tr.h * 0.5f - 3.0f, xdraw::color{ 255, 255, 255, static_cast< std::uint8_t >( 255.0f * ia ) } );

					// Aviso de ban so quando o clique VAI DESLIGAR o safe mode.
					// Ligado de volta nao tem risco, entao nao alarma a toa.
					// Marcado aqui e desenhado no fim do render, por cima das linhas.
					if ( enabled && r.safe_mode.contains( input.mouse_x, input.mouse_y ) )
					{
						safe_warning = { true, slide, ia };
					}
				}

				this->separator( dl, r.safe_mode.bottom( ) + 5.0f, popup, alpha_mult );

				// ---- footer ----------------------------------------------------------------
				{
					const auto [ia, slide] = stagger( 22, 12 );
					const auto a8 = [ & ]( float base ) { return static_cast< std::uint8_t >( base * ia ); };

					const auto brand = "amphs.club · " + username;
					dl.text( r.footer.x, r.footer.y + 4.0f + slide, brand, tokens::col_text_dim.alpha( a8( 210.0f ) ) );

					const auto till = user.is_admin ? std::string{ "Admin" } : ( !user.plan_expiry.empty( ) ? user.plan_expiry : ( user.plan.empty( ) ? std::string{ "—" } : user.plan ) );
					const auto till_text = "Till: " + till;
					dl.text( r.footer.x, r.footer.y + 22.0f + slide, till_text, tokens::col_text.alpha( a8( 235.0f ) ) );
				}

				if ( safe_warning.show )
				{
					this->draw_safe_mode_warning( dl, r.safe_mode, popup, safe_warning.slide, safe_warning.ia );
				}

				dl.pop_clip( );
			}

			// O corpo do popup, sem o anchor. `overlay::hit_test` nao serve para
			// isto porque ele inclui o anchor (= o proprio avatar), e quem
			// pergunta precisa justamente distinguir os dois.
			[[nodiscard]] bool contains_point( float x, float y ) const
			{
				return this->get_popup( ).contains( x, y );
			}

		private:
			static constexpr float k_w{ 252.0f };
			static constexpr float k_pad{ 12.0f };
			static constexpr float k_row_h{ 30.0f };
			static constexpr float k_header_h{ 54.0f };
			static constexpr float k_tab_h{ 26.0f };
			static constexpr float k_sep_h{ 11.0f };
			static constexpr float k_btn_h{ 28.0f };
			static constexpr float k_footer_h{ 42.0f };
			static constexpr int k_colors{ 4 };  // accent, controles, texto, fundo
			// mesmos limites do menu::k_ui_scale_* (privados la)
			static constexpr float k_scale_min{ 0.6f };
			static constexpr float k_scale_max{ 2.0f };

			// sliders da aba Style, na ordem da tela; os k_glass_sliders primeiros
			// mexem no vidro, o resto no menu (separador entre os dois grupos)
			enum slider_id : int { s_opacity, s_rounding, s_blur, s_border, s_shadow, s_scale, s_anim, s_backdrop, k_sliders };
			static constexpr int k_glass_sliders{ s_scale };

			struct rows_t
			{
				xui::rect header{};
				xui::rect tabs{};
				xui::rect tab[ 2 ]{};
				float page_top{};
				float page_h{};
				// Theme
				xui::rect palette{};
				xui::rect palette_dot[ theme::k_palettes ]{};
				xui::rect color[ k_colors ]{};
				xui::rect swatch[ k_colors ]{};
				float theme_sep_y{};
				xui::rect appearance{};
				xui::rect btn_dark{};
				xui::rect btn_light{};
				float theme_h{};
				// Style
				xui::rect slider[ k_sliders ]{};
				xui::rect slider_bar[ k_sliders ]{};
				float style_sep_y{};
				xui::rect menu_key{};
				float style_h{};
				// comum
				xui::rect reset{};
				xui::rect safe_mode{};
				xui::rect safe_mode_toggle{};
				xui::rect footer{};
				float total_h{};
			};

			[[nodiscard]] rows_t layout_rows( const xui::rect& p ) const
			{
				rows_t r{};
				const auto x = p.x + k_pad;
				const auto w = k_w - k_pad * 2.0f;
				auto y = p.y + k_pad;

				r.header = { x, y, w, k_header_h };
				y += k_header_h + 6.0f;

				r.tabs = { x, y, w, k_tab_h };
				r.tab[ 0 ] = { x, y, w * 0.5f, k_tab_h };
				r.tab[ 1 ] = { x + w * 0.5f, y, w * 0.5f, k_tab_h };
				y += k_tab_h + 8.0f;
				r.page_top = y;

				// ---- Theme
				{
					auto ty = y;

					// paletas prontas: bolinhas alinhadas pela direita da linha
					constexpr auto dot = 16.0f;
					constexpr auto gap = 7.0f;
					r.palette = { x, ty, w, k_row_h };
					auto dx = x + w - ( dot * theme::k_palettes + gap * ( theme::k_palettes - 1 ) ) - 2.0f;
					for ( auto i = 0; i < theme::k_palettes; ++i )
					{
						r.palette_dot[ i ] = { dx, ty + ( k_row_h - dot ) * 0.5f, dot, dot };
						dx += dot + gap;
					}
					ty += k_row_h;

					for ( auto i = 0; i < k_colors; ++i )
					{
						r.color[ i ] = { x, ty, w, k_row_h };
						r.swatch[ i ] = { x + w - 26.0f, ty + ( k_row_h - 16.0f ) * 0.5f, 26.0f, 16.0f };
						ty += k_row_h;
					}

					r.theme_sep_y = ty + 5.0f;
					ty += k_sep_h;

					r.appearance = { x, ty, w, 20.0f };
					ty += 24.0f;

					const auto half = ( w - 6.0f ) * 0.5f;
					r.btn_dark = { x, ty, half, k_btn_h };
					r.btn_light = { x + half + 6.0f, ty, half, k_btn_h };
					ty += k_btn_h;

					r.theme_h = ty - y;
				}

				// ---- Style
				{
					auto sy = y;
					for ( auto i = 0; i < k_sliders; ++i )
					{
						if ( i == k_glass_sliders )
						{
							r.style_sep_y = sy + 5.0f;
							sy += k_sep_h;
						}
						r.slider[ i ] = { x, sy, w, k_row_h };
						r.slider_bar[ i ] = { x + w - 100.0f, sy + ( k_row_h - 18.0f ) * 0.5f, 100.0f, 18.0f };
						sy += k_row_h;
					}

					r.menu_key = { x, sy, w, k_row_h };
					sy += k_row_h;

					r.style_h = sy - y;
				}

				// altura da pagina animada (render); antes do 1o frame, a da aba aberta
				r.page_h = this->m_page_h > 0.0f ? this->m_page_h : ( this->m_page == 0 ? r.theme_h : r.style_h );
				y += r.page_h + 6.0f;

				r.reset = { x, y, w, 24.0f };
				y += 24.0f + k_sep_h;

				r.safe_mode = { x, y, w, k_row_h };
				r.safe_mode_toggle = { x + w - 34.0f, y + ( k_row_h - 18.0f ) * 0.5f, 34.0f, 18.0f };
				y += k_row_h + k_sep_h;

				r.footer = { x, y, w, k_footer_h };
				y += k_footer_h;

				r.total_h = ( y + k_pad ) - p.y;
				return r;
			}

			[[nodiscard]] float page_height( int page ) const
			{
				const auto r = this->layout_rows( xui::rect{ 0.0f, 0.0f, k_w, 0.0f } );
				return page == 0 ? r.theme_h : r.style_h;
			}

			[[nodiscard]] xui::rect get_popup( ) const
			{
				const auto h = this->layout_rows( xui::rect{ 0.0f, 0.0f, k_w, 0.0f } ).total_h;

				// Island: o avatar fica na ponta direita da ilha; o popup abre logo
				// abaixo dela (o avatar acaba 8px antes da borda da ilha), alinhado
				// pela direita, sem sair da tela
				const auto [vw, vh] = xdraw::viewport_size( );
				const auto screen_w = static_cast< float >( vw );
				const auto screen_h = static_cast< float >( vh );

				auto x = this->m_anchor.right( ) - k_w;
				auto y = this->m_anchor.bottom( ) + 16.0f;

				x = std::clamp( x, 8.0f, std::max( 8.0f, screen_w - k_w - 8.0f ) );

				if ( y + h > screen_h - 8.0f )
				{
					y = std::max( 8.0f, screen_h - h - 8.0f );
				}

				return { x, y, k_w, h };
			}

			void close_pickers( )
			{
				for ( auto i = 0; i < k_colors; ++i )
				{
					xui::overlays::close( this->picker_id( i ) );
				}
			}

			void close_with_children( )
			{
				this->m_closing = true;
				this->m_capturing = false;
				this->close_pickers( );
			}

			void set_page( int page )
			{
				if ( page == this->m_page )
				{
					return;
				}

				this->m_page = page;
				g_user_popup_page = page;
				this->m_page_anim = 0.0f;
				this->m_drag = -1;
				this->m_capturing = false;
				this->close_pickers( );
			}

			// clique na aba Theme (paleta, cores, claro/escuro); true = consumido
			bool page_click_theme( const rows_t& r, const xui::input_state& input )
			{
				xdraw::color* const targets[ k_colors ]{ &tokens::col_accent, &theme::get( ).control, &tokens::col_text, &tokens::col_dark };

				for ( int i = 0; i < k_colors; ++i )
				{
					if ( r.swatch[ i ].contains( input.mouse_x, input.mouse_y ) )
					{
						const auto pid = this->picker_id( i );

						if ( xui::overlays::is_open( pid ) )
						{
							xui::overlays::close( pid );
						}
						else
						{
							// close siblings so only one picker floats at a time
							for ( int j = 0; j < k_colors; ++j )
							{
								if ( j != i )
								{
									xui::overlays::close( this->picker_id( j ) );
								}
							}

							// native picker opens at anchor.bottom+2 with no clamp; hand it a
							// synthetic anchor so it lands beside the popup, on-screen
							const auto popup = this->get_popup( );
							const auto [vw, vh] = xdraw::viewport_size( );
							auto top = r.swatch[ i ].center_y( ) - 104.0f;
							top = std::clamp( top, 8.0f, static_cast< float >( vh ) - 216.0f );
							const auto anchor = xui::rect{ popup.right( ) + 8.0f, top - 2.0f, 0.0f, 0.0f };

							xui::open_color_picker_overlay( pid, anchor, targets[ i ], true );
						}

						return true;
					}
				}

				// paleta pronta: troca accent, controles, texto e vidro de uma vez
				for ( int i = 0; i < theme::k_palettes; ++i )
				{
					if ( hit( r.palette_dot[ i ], 3.0f, input.mouse_x, input.mouse_y ) )
					{
						g_menu.apply_theme_preset( i );
						theme::mark_dirty( );
						return true;
					}
				}

				if ( r.btn_dark.contains( input.mouse_x, input.mouse_y ) )
				{
					g_menu.apply_theme_preset( theme::get( ).dark_palette );
					theme::mark_dirty( );
					return true;
				}

				if ( r.btn_light.contains( input.mouse_x, input.mouse_y ) )
				{
					g_menu.apply_theme_preset( theme::k_light );
					theme::mark_dirty( );
					return true;
				}

				return false;
			}

			// Tecla que pode abrir o menu: nada de botao do mouse nem modificador
			// sozinho (Shift/Ctrl/Alt/Win/Caps abririam o menu no meio do jogo).
			[[nodiscard]] static bool bindable_menu_key( int key )
			{
				if ( key < 0x08 || key > 0xFE )
				{
					return false;
				}

				switch ( key )
				{
				case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
				case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
				case VK_MENU: case VK_LMENU: case VK_RMENU:
				case VK_LWIN: case VK_RWIN: case VK_CAPITAL:
				case VK_XBUTTON1: case VK_XBUTTON2:
					return false;
				default:
					return true;
				}
			}

			[[nodiscard]] float current_scale( ) const
			{
				return this->m_drag == s_scale ? this->m_pending_scale : settings::g_misc.menu_scale.value;
			}

			// posicao 0..1 da barra de cada slider
			[[nodiscard]] float slider_t( int i ) const
			{
				const auto& th = theme::get( );
				switch ( i )
				{
				case s_opacity: return ( theme::opacity( ) - theme::k_opacity_min ) / ( 1.0f - theme::k_opacity_min );
				case s_rounding: return ( th.rounding - theme::k_rounding_min ) / ( theme::k_rounding_max - theme::k_rounding_min );
				case s_blur: return static_cast< float >( th.blur ) / static_cast< float >( theme::k_blur_max );
				case s_border: return th.border / theme::k_border_max;
				case s_shadow: return th.shadow / theme::k_shadow_max;
				case s_scale: return ( this->current_scale( ) - k_scale_min ) / ( k_scale_max - k_scale_min );
				case s_anim: return ( th.anim - theme::k_anim_min ) / ( theme::k_anim_max - theme::k_anim_min );
				case s_backdrop: return th.backdrop / theme::k_backdrop_max;
				default: return 0.0f;
				}
			}

			void slider_value( int i, char* out, std::size_t size ) const
			{
				const auto& th = theme::get( );
				const auto pct = []( float v ) { return static_cast< int >( std::lround( v * 100.0f ) ); };

				switch ( i )
				{
				case s_opacity:
					std::snprintf( out, size, "%d%%", pct( theme::opacity( ) ) );
					break;
				case s_rounding:
					std::snprintf( out, size, "%d px", static_cast< int >( th.rounding ) );
					break;
				case s_blur:
				{
					static constexpr const char* k_names[ theme::k_blur_max + 1 ]{ "Off", "Low", "Medium", "High", "Max" };
					std::snprintf( out, size, "%s", k_names[ std::clamp( th.blur, 0, theme::k_blur_max ) ] );
					break;
				}
				case s_border:
				case s_shadow:
				case s_backdrop:
				{
					const auto v = i == s_border ? th.border : ( i == s_shadow ? th.shadow : th.backdrop );
					if ( v < 0.001f )
					{
						std::snprintf( out, size, "Off" );
					}
					else
					{
						std::snprintf( out, size, "%d%%", pct( v ) );
					}
					break;
				}
				case s_scale:
					std::snprintf( out, size, "%d%%", pct( this->current_scale( ) ) );
					break;
				case s_anim:
					std::snprintf( out, size, "%d%%", pct( th.anim ) );
					break;
				default:
					out[ 0 ] = '\0';
					break;
				}
			}

			void draw_row_base( xdraw::draw_list& dl, const xui::input_state& input, const xui::rect& row, float ia, float slide, int anim_slot )
			{
				const auto hovered = !this->m_closing && row.contains( input.mouse_x, input.mouse_y );
				const auto ha = xui::anim::lerp( this->m_id + static_cast< std::uintptr_t >( anim_slot ), hovered ? 1.0f : 0.0f, 16.0f );

				if ( ha > 0.01f )
				{
					dl.rect_filled( row.x - 4.0f, row.y + slide, row.w + 8.0f, row.h, tokens::col_text.alpha( static_cast< std::uint8_t >( 16.0f * ha * ia ) ), xdraw::corner_radius{ 7.0f } );
				}
			}

			void draw_row_icon( xdraw::draw_list& dl, const xui::rect& row, float slide, float ia, ID3D11ShaderResourceView* icon, int iw, int ih ) const
			{
				if ( !icon )
				{
					return;
				}

				const auto x = std::floor( row.x + ( 16.0f - static_cast< float >( iw ) ) * 0.5f );
				const auto y = std::floor( row.y + ( row.h - static_cast< float >( ih ) ) * 0.5f + slide );
				dl.image( x, y, static_cast< float >( iw ), static_cast< float >( ih ), icon, tokens::col_text_dim.alpha( static_cast< std::uint8_t >( 235.0f * ia ) ) );
			}

			void theme_button( xdraw::draw_list& dl, const xui::input_state& input, const xui::rect& btn, const char* label, bool active, float ia, float slide, int anim_slot )
			{
				const auto hovered = !this->m_closing && btn.contains( input.mouse_x, input.mouse_y );
				const auto ha = xui::anim::lerp( this->m_id + static_cast< std::uintptr_t >( anim_slot ), hovered ? 1.0f : 0.0f, 14.0f );
				const auto aa = xui::anim::lerp( this->m_id + static_cast< std::uintptr_t >( anim_slot ) + 50, active ? 1.0f : 0.0f, 12.0f );

				// inativo = vidro claro discreto. Nao usar col_card com alfa alto aqui:
				// ele e BRANCO translucido e o botao virava uma caixa branca com o
				// rotulo ilegivel (a armadilha do col_card, vista no print de 11-10)
				auto bg = xui::lerp( tokens::col_text.alpha( static_cast< std::uint8_t >( 24.0f + 16.0f * ha ) ), tokens::col_accent.alpha( 255 ), aa );
				bg.a = static_cast< std::uint8_t >( static_cast< float >( bg.a ) * ia );
				dl.rect_filled( btn.x, btn.y + slide, btn.w, btn.h, bg, xdraw::corner_radius{ 8.0f } );

				auto txt = xui::lerp( xui::lerp( tokens::col_text_dim, tokens::col_text, ha ), tokens::col_dark, aa );
				txt.a = static_cast< std::uint8_t >( 235.0f * ia );

				const auto [tw, th] = xdraw::measure_text( label );
				dl.text( std::floor( btn.x + ( btn.w - tw ) * 0.5f ), std::floor( btn.y + ( btn.h - th ) * 0.5f + slide ), label, txt );
			}

			// Aviso de risco de ban ao passar o mouse no Safe Mode LIGADO (o
			// clique seguinte desliga). Desenhado dentro do popup de proposito:
			// o render inteiro roda sob um push_clip com os limites do popup,
			// entao qualquer coisa para fora seria cortada. Sobrepor as linhas
			// de baixo e o comportamento normal de tooltip.
			void draw_safe_mode_warning( xdraw::draw_list& dl, const xui::rect& row, const xui::rect& popup, float slide, float ia ) const
			{
				// Linhas curtas de proposito: a caixa tem a largura da linha do
				// popup (228px, ~219 uteis depois do padding) e nao ha quebra
				// automatica — "Turning off Safe Mode unlocks Semi." vazava pela
				// borda direita. Manter cada linha em ~30 caracteres.
				static constexpr const char* k_lines[ ]
				{
					"Unlocks raw Legit values.",
					"VACNet flags them quickly.",
					"Use at your own risk."
				};

				constexpr auto k_line_h{ 15.0f };
				constexpr auto k_pad_x{ 9.0f };
				constexpr auto k_pad_y{ 8.0f };
				constexpr auto k_title_h{ 18.0f };

				const auto h = k_pad_y * 2.0f + k_title_h + k_line_h * 3.0f;
				// Sem espaco embaixo (o Safe Mode e a ultima linha antes do rodape) a
				// caixa sobe e cobre as linhas de cima: fora do popup seria cortada.
				auto box_y = row.bottom( ) + 2.0f + slide;
				if ( box_y + h > popup.bottom( ) - 4.0f )
				{
					box_y = row.y - h - 2.0f + slide;
				}
				const auto box = xui::rect{ row.x, box_y, row.w, h };

				const auto a = [ & ]( float base ) { return static_cast< std::uint8_t >( base * ia ); };
				const xdraw::color red{ 235, 80, 90, 255 };

				// Fundo bem opaco: ele cobre as linhas do popup por baixo.
				dl.rect_filled( box.x, box.y, box.w, box.h, xdraw::color{ 16, 8, 10, a( 250.0f ) }, xdraw::corner_radius{ 5.0f } );
				dl.rect( box.x, box.y, box.w, box.h, red.alpha( a( 190.0f ) ), xdraw::corner_radius{ 5.0f } );
				dl.rect_filled( box.x, box.y, 2.0f, box.h, red.alpha( a( 230.0f ) ) );

				dl.text( box.x + k_pad_x, box.y + k_pad_y, "BAN RISK", red.alpha( a( 245.0f ) ) );

				auto ty = box.y + k_pad_y + k_title_h;
				for ( const auto* line : k_lines )
				{
					dl.text( box.x + k_pad_x, ty, line, red.alpha( a( 200.0f ) ) );
					ty += k_line_h;
				}
			}

			// Ponto dentro do retangulo com folga: alvo de clique maior que o
			// desenho (bolinha da paleta, barra do slider). xui::rect::expand esta
			// declarado no xui.hpp mas nao tem corpo — usar aqui nao linka.
			[[nodiscard]] static bool hit( const xui::rect& r, float pad, float x, float y )
			{
				return x >= r.x - pad && x <= r.right( ) + pad && y >= r.y - pad && y <= r.bottom( ) + pad;
			}

			// Slider sendo arrastado: posicao do mouse -> valor.
			void drag_to( int slider, const xui::rect& bar, float mouse_x )
			{
				const auto t = std::clamp( ( mouse_x - bar.x ) / bar.w, 0.0f, 1.0f );
				switch ( slider )
				{
				case s_opacity: theme::set_opacity( theme::k_opacity_min + t * ( 1.0f - theme::k_opacity_min ) ); break;
				case s_rounding: theme::set_rounding( theme::k_rounding_min + t * ( theme::k_rounding_max - theme::k_rounding_min ) ); break;
				case s_blur: theme::set_blur( static_cast< int >( std::lround( t * static_cast< float >( theme::k_blur_max ) ) ) ); break;
				case s_border: theme::set_border( t * theme::k_border_max ); break;
				case s_shadow: theme::set_shadow( t * theme::k_shadow_max ); break;
				case s_scale: this->m_pending_scale = std::round( ( k_scale_min + t * ( k_scale_max - k_scale_min ) ) * 20.0f ) / 20.0f; break;
				case s_anim: theme::set_anim( theme::k_anim_min + t * ( theme::k_anim_max - theme::k_anim_min ) ); break;
				case s_backdrop: theme::set_backdrop( t * theme::k_backdrop_max ); break;
				default: break;
				}
			}

			void separator( xdraw::draw_list& dl, float y, const xui::rect& popup, float alpha_mult ) const
			{
				dl.rect_filled( popup.x + k_pad, y, popup.w - k_pad * 2.0f, 1.0f, tokens::col_text_dim.alpha( static_cast< std::uint8_t >( 46.0f * alpha_mult ) ) );
			}

			icon_refs m_icons{};
			float m_open_anim{};
			// 0 cabecalho, 1 abas, 2..8 Theme, 9..17 Style, 20 reset, 21 safe, 22 rodape
			std::array<float, 24> m_item_anims{};
			int m_drag{ -1 };          // slider sendo arrastado (slider_id)
			int m_page{};              // 0 Theme, 1 Style
			float m_page_anim{ 1.0f }; // 0 -> 1 depois da troca de aba
			float m_page_h{};          // altura animada da pagina
			float m_pending_scale{ 1.0f };
			bool m_capturing{};        // "Menu Key" esperando tecla

			// campo próprio (menor e mais discreto) — não divide estado com o do menu
			detail::pill_field m_pills{ .count = 14, .bubble_count = 10, .size_mult = 0.62f, .watermarks = false };
		};

	} // namespace

	void menu::try_load_user_avatar( )
	{
		if ( this->m_textures.user.resource )
		{
			return;
		}

		// Prefer avatar from server login (vixy.pro via injector session)
		if ( session::avatar_pending( ) )
		{
			std::vector<std::uint8_t> bytes{};
			if ( session::take_avatar_bytes( bytes ) && !bytes.empty( ) )
			{
				int w{}, h{};
				const auto span = std::span<const std::byte>(
					reinterpret_cast< const std::byte* >( bytes.data( ) ),
					bytes.size( ) );
				auto srv = xdraw::load_texture( span, &w, &h );
				if ( srv )
				{
					this->m_textures.user.resource = std::move( srv );
					this->m_textures.user.width = w;
					this->m_textures.user.height = h;
					return;
				}
			}
		}

		this->m_user_avatar_retry_delay -= xdraw::delta_time( );
		if ( this->m_user_avatar_retry_delay > 0.0f )
		{
			return;
		}
		this->m_user_avatar_retry_delay = 1.0f;

		// Keep retrying session (race) while waiting for injector
		if ( !session::is_ready( ) )
		{
			session::try_read( );
		}

		// Fallback: Steam avatar se login server ainda não trouxe foto
		const auto steam_id = steam::user::get_steam_id( );
		if ( !steam_id )
		{
			return;
		}

		const auto image = steam::friends::get_medium_friend_avatar( steam_id );
		if ( image <= 0 )
		{
			return;
		}

		std::uint32_t width{}, height{};
		if ( !steam::utils::get_image_size( image, &width, &height ) || !width || !height )
		{
			return;
		}

		std::vector<std::uint8_t> rgba( width * height * 4 );
		if ( !steam::utils::get_image_rgba( image, rgba.data( ), static_cast< int >( rgba.size( ) ) ) )
		{
			return;
		}

		this->m_textures.user.resource = xdraw::create_srv_from_rgba( rgba.data( ), static_cast< int >( width ), static_cast< int >( height ) );
		this->m_textures.user.width = static_cast< int >( width );
		this->m_textures.user.height = static_cast< int >( height );
	}

	void menu::apply_theme_preset( int preset )
	{
		// Paletas (0..4 escuras, 5 clara) e tudo que deriva delas moram em
		// menu.theme.cpp; aqui so fica o indice que o popup da conta consulta.
		this->m_theme_preset = std::clamp( preset, 0, theme::k_light );
		theme::apply_palette( this->m_theme_preset );
	}

	void menu::sync_theme_style( ) const
	{
		auto& style = xui::ctx( ).style;
		// Estilo neverlose (2026-10-08): janela solida, cards um tom acima com
		// filete fino e cabecalho em caixa alta fora, switch no lugar do
		// checkbox, slider fino com caixinha de valor, controles na linha do
		// rotulo. Tudo um pouco menor que o original (pedido do usuario).
		// Glass (2026-10-29): cantos maiores e continuos, switch no formato do
		// iOS (pilula 28x16, bolinha branca com sombra), trilho do slider mais
		// grosso, controles como capsulas de vidro claro sobre o card.
		style.rounding = 12.0f;
		style.button_rounding = 8.0f;
		style.popup_rounding = 12.0f;
		style.combo_rounding = 7.0f;
		style.combo_popup_rounding = 10.0f;
		style.text_input_rounding = 8.0f;
		style.checkbox_rounding = 5.0f;
		style.color_swatch_rounding = 6.0f; // 12x12 = bolinha (color well do iOS)
		style.keybind_rounding = 5.0f;
		style.window_pad_x = 13.0f;
		style.window_pad_y = 12.0f;
		style.checkbox_size = 16.0f;
		style.switch_w = 28.0f;
		style.switch_h = 16.0f;
		style.slider_h = 4.0f;
		style.combo_h = 20.0f;
		style.combo_item_h = 22.0f;
		style.swatch_w = 12.0f;
		style.swatch_h = 12.0f;
		style.text_input_h = 22.0f;
		style.heading_h = 13.0f;
		style.heading_font = g_fonts.menu_heading;
		style.title_font = g_fonts.inter_bold[ fonts::size::normal ];
		// style.strong_font (peso forte dos controles) fica nulo: o xui ja trunca na
		// fonte em que desenha (truncate_in, 2026-11-10), mas ligar com
		// g_fonts.inter_bold[ fonts::size::petite ] NAO foi conferido por print - e a
		// fonte corrente do menu e a de 15.5, entao chip/segmento ativo/rotulo da
		// barra sairiam em 12.5, menores que o resto. Conferir antes de ligar.

		const auto control = tokens::col_text.alpha( 16 );
		style.control_bg = control;
		style.card_border = tokens::col_text.alpha( 11 );
		style.window_bg = tokens::col_dark;
		style.window_border = tokens::col_text.alpha( 0 );
		style.border_thickness = 0.0f;
		style.child_bg = tokens::col_card;
		style.checkbox_bg = tokens::col_text.alpha( 22 );
		style.checkbox_border = tokens::col_text.alpha( 0 );
		style.checkbox_mark = tokens::col_accent;
		style.checkbox_mark_icon = tokens::col_dark.alpha( 255 );
		// Island: vidro do card flutuante = a mesma tinta/filete da ilha. Controle
		// ligado (switch, chip, trilho do slider) enche de #6E66E8 no tema padrao;
		// nos outros presets segue o accent do tema. O accent lavanda continua
		// sendo a cor da marca (logo, realces, texto de destaque).
		style.card_rounding = k_panel_rounding;
		style.card_glass_bg = tokens::col_dark;
		style.card_glass_border = tokens::col_text.alpha( 36 );
		style.control_on = this->m_theme_preset == 0 ? xdraw::color{ 110, 102, 232, 255 } : tokens::col_accent.alpha( 255 );
		style.slider_track = control;
		style.slider_fill = style.control_on;
		style.button_bg = control;
		style.button_border = tokens::col_text.alpha( 0 );
		style.button_hovered = tokens::col_text.alpha( 22 );
		style.button_active = tokens::col_accent.alpha( 110 );
		style.keybind_bg = control;
		style.keybind_waiting = tokens::col_accent;
		style.combo_bg = control;
		style.combo_border = tokens::col_text.alpha( 0 );
		style.combo_arrow = tokens::col_text_dim;
		style.combo_hovered = tokens::col_text.alpha( 21 );
		style.combo_popup_bg = tokens::col_elevated;
		style.combo_popup_border = tokens::col_text.alpha( 0 );
		style.combo_popup_item_hovered = tokens::col_text.alpha( 10 );
		style.combo_popup_item_selected = tokens::col_text.alpha( 8 );
		style.popup_bg = tokens::col_elevated;
		style.picker_bg = control;
		style.picker_popup_bg = tokens::col_elevated;
		style.text_input_bg = control;
		style.text_input_border = tokens::col_text.alpha( 0 );
		style.separator = tokens::col_text.alpha( 12 );
		style.text = tokens::col_text;
		style.text_dim = tokens::col_text_dim;
		style.accent = tokens::col_accent;

		// Tudo que depende do tema escolhido no popup da conta (cor dos
		// controles, raio dos cards, tintas do switch/segmentado/chip — que no
		// xui.hpp nascem brancas e somem no tema claro). Por ultimo: sobrepoe
		// os valores fixos de cima.
		theme::apply_style( style );
	}

	// Island (2026-11-10): no lugar da sidebar, uma pilula de vidro flutuante no
	// topo do retangulo de layout — logo, as 9 abas como icones monocromaticos
	// (a ativa vira pilula clara com o nome; as outras mostram o nome no hover),
	// lupa da busca, seletor de config e avatar da conta. Logo abaixo, a
	// sub-barra de pilulas com as sub-abas da aba ativa (no legit: Aim/Trigger
	// e o grupo de arma em texto). O menu e arrastado por esta ilha (ver
	// set_next_window_frameless em menu::draw). Devolve a altura do cabecalho:
	// do topo do retangulo ate o comeco do corpo.
	float menu::draw_top_bar( float w )
	{
		auto& dl = xui::draw::current( );
		const auto& input = xui::ctx( ).input;

		const auto wx = this->m_x;
		const auto wy = this->m_y;
		const auto dt = xdraw::delta_time( );

		const auto normal_interactive = !xui::ctx( ).overlay_blocking( ) && !this->search_swallows_mouse( );

		auto* f_bold = g_fonts.nav_bold ? g_fonts.nav_bold : g_fonts.inter_bold[ fonts::size::petite ];
		auto* f_regular = g_fonts.nav_regular ? g_fonts.nav_regular : g_fonts.inter_medium[ fonts::size::petite ];

		// vidro das pilulas (ilha / sub-barra): o mesmo dos cards flutuantes; so
		// a ilha ganha a sombra larga. O brilho especular do vidro acompanha o
		// mouse quando ele esta em cima ou perto da pilula (parametro do shader
		// do vidro liquido, xdraw::glass_fx).
		const auto glass_pill = [ & ]( const xui::rect& r, bool shadow )
		{
			const auto base = xdraw::current_glass_fx( );
			auto fx = base;
			const auto ox = std::max( { r.x - input.mouse_x, input.mouse_x - r.right( ), 0.0f } );
			const auto oy = std::max( { r.y - input.mouse_y, input.mouse_y - r.bottom( ), 0.0f } );
			const auto near_t = std::clamp( 1.0f - std::sqrt( ox * ox + oy * oy ) / 60.0f, 0.0f, 1.0f );
			fx.glow = near_t * near_t * ( 3.0f - 2.0f * near_t );
			fx.glow_x = input.mouse_x;
			fx.glow_y = input.mouse_y;
			xdraw::set_glass_fx( fx );
			glass_panel( dl, r, r.h * 0.5f, shadow );
			xdraw::set_glass_fx( base );
		};

		// ------------------------------------------------ ilha
		const auto island = xui::rect{ wx, wy, w, k_island_h };
		glass_pill( island, true );

		constexpr auto k_btn{ 38.0f };
		const auto icy = island.y + island.h * 0.5f;
		const auto btn_y = std::floor( icy - k_btn * 0.5f );
		// "tinta" da pilula ativa: fundo claro (cor do texto) com icone e nome na
		// cor do vidro — inverte sozinho no tema claro
		const auto ink = tokens::col_dark.alpha( 255 );

		auto x = island.x + 8.0f;

		// logo: circulo no accent com a pilula da marca
		{
			dl.rect_filled( x, btn_y, k_btn, k_btn, tokens::col_accent.alpha( 255 ), xdraw::corner_radius{ k_btn * 0.5f } );
			constexpr float k_mark{ 26.0f };
			const auto mark_x = std::floor( x + ( k_btn - k_mark ) * 0.5f );
			const auto mark_y = std::floor( btn_y + ( k_btn - k_mark ) * 0.5f );
			if ( g_fonts.brand_pill_tint && g_fonts.brand_pill_base )
			{
				dl.image( mark_x, mark_y, k_mark, k_mark, g_fonts.brand_pill_tint.Get( ), xdraw::color{ 20, 18, 31, 255 } );
				dl.image( mark_x, mark_y, k_mark, k_mark, g_fonts.brand_pill_base.Get( ) );
			}
			x += k_btn + 10.0f;
		}

		// abas: icones monocromaticos (os coloridos foram reprovados em 10-29)
		static constexpr tab k_order[ ]
		{
			tab::legitbot, tab::visuals, tab::skins, tab::list, tab::grenades, tab::movement, tab::misc, tab::lua, tab::config
		};
		static constexpr const char* k_tab_names[ static_cast< int >( tab::count ) ]
		{
			"Aim", "Visuals", "Inventory", "Misc", "Configs", "List", "Movement", "Lua", "Grenades"
		};
		static constexpr int k_tab_icon[ static_cast< int >( tab::count ) ]{ 0, 1, 3, 4, 5, 2, 6, 7, 8 };

		const char* tip_name{};
		xui::rect tip_btn{};
		auto tip_alpha{ 0.0f };

		// 1a passada: layout + clique. O clique vale no primeiro frame; as molas
		// abaixo (pilula deslizante, aperto) so mexem no que e desenhado.
		struct tab_slot
		{
			int t{};
			xui::rect btn{};
			float on{}, hov{}, name_w{}, name_h{}, iw{}, ih{};
			bool hovered{};
			bool clicked{};
		};
		std::array<tab_slot, std::size( k_order )> slots{};
		auto slot_count{ 0 };

		for ( const auto tb : k_order )
		{
			const auto t = static_cast< int >( tb );
			const auto active = this->m_tab == t;
			const auto key = xui::fnv1a( "island_tab" ) + static_cast< std::uintptr_t >( t ) * 8;
			const auto on = xui::anim::lerp( key, active ? 1.0f : 0.0f, 16.0f, active ? 1.0f : 0.0f );

			const auto& icon = this->m_textures.tabs[ k_tab_icon[ t ] ];
			const auto iw = icon.resource ? static_cast< float >( icon.width ) : 14.0f;
			const auto ih = icon.resource ? static_cast< float >( icon.height ) : 14.0f;

			// inativa = so o icone numa area de 38px; ativa = pilula com icone + nome
			const auto [ name_w, name_h ] = xdraw::measure_text( k_tab_names[ t ], f_bold );
			const auto full_w = 12.0f + iw + 8.0f + name_w + 16.0f;
			const auto bw = std::floor( k_btn + ( full_w - k_btn ) * on );
			const auto btn = xui::rect{ std::floor( x ), btn_y, bw, k_btn };

			const auto hovered = normal_interactive && input.in_rect( btn );
			const auto clicked = hovered && input.mouse_clicked;
			if ( clicked && !active )
			{
				this->m_tab = t;
				this->m_subtab = 0;
			}
			const auto hov = xui::anim::lerp( key + 1, hovered ? 1.0f : 0.0f, 16.0f );

			auto& slot = slots[ static_cast< std::size_t >( slot_count++ ) ];
			slot.t = t;
			slot.btn = btn;
			slot.on = on;
			slot.hov = hov;
			slot.name_w = name_w;
			slot.name_h = name_h;
			slot.iw = iw;
			slot.ih = ih;
			slot.hovered = hovered;
			slot.clicked = clicked;

			x += bw + 4.0f;
		}
		const auto tabs_right = x;

		// resposta ao clique: a aba apertada encolhe ~3% e volta (mola)
		static liquid::press_spring s_tab_press[ static_cast< int >( tab::count ) ]{};
		for ( auto i = 0; i < slot_count; ++i )
		{
			const auto& sl = slots[ static_cast< std::size_t >( i ) ];
			s_tab_press[ sl.t ].step( sl.hovered && input.mouse_down, sl.clicked, dt );
		}

		// Pilula de selecao: UMA pilula clara que desliza ate a aba ativa. As duas
		// bordas sao molas e a da frente anda mais rapido, entao ela estica na
		// direcao do movimento e assenta (posicao relativa a ilha, pra nao ficar
		// pra tras quando o menu e arrastado).
		static liquid::stretch_pill s_tab_pill{};
		auto pill = xui::rect{};
		for ( auto i = 0; i < slot_count; ++i )
		{
			const auto& sl = slots[ static_cast< std::size_t >( i ) ];
			if ( sl.t != this->m_tab )
			{
				continue;
			}

			const auto tl = static_cast< double >( sl.btn.x - island.x );
			s_tab_pill.step( tl, tl + static_cast< double >( sl.btn.w ), dt );

			const auto l = static_cast< float >( s_tab_pill.left.x );
			const auto r = std::max( static_cast< float >( s_tab_pill.right.x ), l + k_btn * 0.6f );
			// esticada, a pilula afina um pouco (volume constante)
			const auto squash = std::clamp( static_cast< float >( s_tab_pill.stretch( sl.btn.w ) ) * 0.22f, 0.0f, 0.14f );
			const auto press = s_tab_press[ sl.t ].scale( );
			const auto pw = ( r - l ) * press;
			const auto ph = k_btn * ( 1.0f - squash ) * press;
			pill = xui::rect{ island.x + l + ( ( r - l ) - pw ) * 0.5f, icy - ph * 0.5f, pw, ph };
			dl.rect_filled( pill.x, pill.y, pill.w, pill.h, tokens::col_text.alpha( 244 ), xdraw::corner_radius{ ph * 0.5f } );
			break;
		}

		// 2a passada: desenho
		for ( auto i = 0; i < slot_count; ++i )
		{
			const auto& sl = slots[ static_cast< std::size_t >( i ) ];
			const auto& btn = sl.btn;
			const auto& icon = this->m_textures.tabs[ k_tab_icon[ sl.t ] ];
			const auto on = sl.on;
			const auto hov = sl.hov;

			// quanto da aba a pilula clara cobre agora: o icone e o nome escurecem
			// conforme ela chega e clareiam conforme ela sai
			const auto covered = [ & ]( float x0, float x1 )
			{
				return pill.w > 0.0f
					? std::clamp( ( std::min( pill.right( ), x1 ) - std::max( pill.x, x0 ) ) / std::max( x1 - x0, 1.0f ), 0.0f, 1.0f )
					: 0.0f;
			};
			const auto cover = covered( btn.x, btn.right( ) );

			const auto& press = s_tab_press[ sl.t ];
			const auto pop = dl.begin_pop( );

			if ( hov > 0.01f && cover < 0.99f )
			{
				dl.rect_filled( btn.x, btn.y, btn.w, btn.h,
					tokens::col_text.alpha( static_cast< std::uint8_t >( 24.0f * hov * ( 1.0f - cover ) ) ), xdraw::corner_radius{ k_btn * 0.5f } );
			}

			const auto ix = btn.x + ( k_btn - sl.iw ) * 0.5f * ( 1.0f - on ) + 12.0f * on;
			if ( icon.resource )
			{
				const auto col = xui::lerp( xui::lerp( tokens::col_text_dim, tokens::col_text, hov ), ink, covered( ix, ix + sl.iw ) );
				dl.image( std::floor( ix ), std::floor( icy - sl.ih * 0.5f ), sl.iw, sl.ih, icon.resource.Get( ), col );
			}
			if ( on > 0.05f && cover > 0.02f )
			{
				// o nome so aparece onde a pilula ja chegou
				const auto cl = std::max( btn.x, pill.x );
				const auto cr = std::min( btn.x + std::max( 0.0f, btn.w - 8.0f ), pill.right( ) );
				if ( cr > cl )
				{
					dl.push_clip( cl, btn.y, cr - cl, btn.h );
					dl.text( std::floor( ix + sl.iw + 8.0f ), std::floor( icy - sl.name_h * 0.5f ), k_tab_names[ sl.t ],
						ink.alpha( static_cast< std::uint8_t >( 255.0f * std::clamp( on * 1.6f - 0.6f, 0.0f, 1.0f ) ) ), f_bold );
					dl.pop_clip( );
				}
			}

			if ( !press.idle( ) )
			{
				dl.end_pop( pop, press.scale( ), btn.x + btn.w * 0.5f, icy );
			}

			if ( this->m_tab != sl.t && hov > tip_alpha )
			{
				tip_alpha = hov;
				tip_name = k_tab_names[ sl.t ];
				tip_btn = btn;
			}
		}

		// nome da aba sob o icone (so nas inativas: a ativa ja mostra o nome)
		if ( tip_name && tip_alpha > 0.05f )
		{
			auto& top = xdraw::get( xdraw::layer::top );
			const auto [ tw, th ] = xdraw::measure_text( tip_name, f_bold );
			const auto tip_w = std::floor( tw + 20.0f );
			const auto tip = xui::rect{ std::floor( tip_btn.x + ( tip_btn.w - tip_w ) * 0.5f ), island.bottom( ) + 6.0f, tip_w, 24.0f };
			const auto a = [ tip_alpha ]( float v ) { return static_cast< std::uint8_t >( std::clamp( v * tip_alpha, 0.0f, 255.0f ) ); };
			top.rect_filled( tip.x, tip.y + 2.0f, tip.w, tip.h, xdraw::color{ 0, 0, 0, a( 70.0f ) }, xdraw::corner_radius{ 12.0f } );
			top.rect_filled( tip.x, tip.y, tip.w, tip.h, tokens::col_elevated.alpha( a( 250.0f ) ), xdraw::corner_radius{ 12.0f } );
			top.rect( tip.x, tip.y, tip.w, tip.h, tokens::col_text.alpha( a( 30.0f ) ), xdraw::corner_radius{ 12.0f }, 1.0f );
			top.text( std::floor( tip.x + ( tip.w - tw ) * 0.5f ), std::floor( tip.y + ( tip.h - th ) * 0.5f ), tip_name, tokens::col_text.alpha( a( 250.0f ) ), f_bold );
		}

		// ------------------------------------------------ conta (avatar a direita)
		this->try_load_user_avatar( );

		const auto avatar_rect = xui::rect{ island.right( ) - 8.0f - k_btn, btn_y, k_btn, k_btn };

		const auto popup_id = xui::fnv1a( "user_popup" );
		const auto popup_open = xui::overlays::is_open( popup_id );
		const auto avatar_can_interact = ( !xui::ctx( ).overlay_blocking( ) || popup_open ) && !this->search_swallows_mouse( );

		// O popup abre logo abaixo do avatar. Testa so o CORPO do popup: clicar
		// no proprio avatar continua fechando, e um clique numa linha do popup
		// nunca conta tambem como clique no avatar.
		auto* const popup_ov = dynamic_cast< user_popup_overlay* >( xui::overlays::find( popup_id ) );
		const auto cursor_over_popup = popup_ov && popup_ov->contains_point( input.mouse_x, input.mouse_y );

		const auto avatar_hovered = avatar_can_interact
			&& input.in_rect( avatar_rect )
			&& !cursor_over_popup;

		if ( avatar_hovered && input.mouse_clicked )
		{
			if ( popup_open )
			{
				xui::overlays::close( popup_id );
			}
			else
			{
				xui::overlays::add( std::make_unique<user_popup_overlay>( popup_id, avatar_rect ) );
			}
		}

		if ( auto ov = dynamic_cast< user_popup_overlay* >( xui::overlays::find( popup_id ) ) )
		{
			ov->update_anchor( avatar_rect );

			user_popup_overlay::icon_refs ic{};
			ic.avatar = this->m_textures.user.resource.Get( );
			ic.palette = this->m_textures.icon_palette.resource.Get( );
			ic.palette_w = this->m_textures.icon_palette.width;
			ic.palette_h = this->m_textures.icon_palette.height;
			ic.gear = this->m_textures.icon_gear.resource.Get( );
			ic.gear_w = this->m_textures.icon_gear.width;
			ic.gear_h = this->m_textures.icon_gear.height;
			ic.moon = this->m_textures.icon_moon.resource.Get( );
			ic.moon_w = this->m_textures.icon_moon.width;
			ic.moon_h = this->m_textures.icon_moon.height;
			ov->set_icons( ic );
		}

		{
			const auto acct_hot = xui::anim::lerp( xui::fnv1a( "island_acct_hover" ), ( avatar_hovered || popup_open ) ? 1.0f : 0.0f, 14.0f );
			constexpr float k_photo{ 30.0f };
			const auto photo = xui::rect{ std::floor( avatar_rect.x + ( k_btn - k_photo ) * 0.5f ), std::floor( avatar_rect.y + ( k_btn - k_photo ) * 0.5f ), k_photo, k_photo };

			// anel: fino e apagado parado, acende com o mouse / popup aberto
			dl.rect( avatar_rect.x + 1.0f, avatar_rect.y + 1.0f, k_btn - 2.0f, k_btn - 2.0f,
				xui::lerp( tokens::col_text.alpha( 40 ), tokens::col_accent.alpha( 255 ), acct_hot ), xdraw::corner_radius{ k_btn * 0.5f }, 1.5f );

			if ( this->m_textures.user.resource )
			{
				dl.image( photo.x, photo.y, photo.w, photo.h, this->m_textures.user.resource.Get( ), xdraw::corner_radius{ k_photo * 0.5f } );
			}
			else
			{
				// sem foto: bolinha de vidro com a inicial do usuario
				dl.rect_filled( photo.x, photo.y, photo.w, photo.h, tokens::col_text.alpha( 40 ), xdraw::corner_radius{ k_photo * 0.5f } );
				const auto account = session::get( );
				char initial[ 2 ]{ 'A', 0 };
				if ( !account.username.empty( ) )
				{
					initial[ 0 ] = static_cast< char >( std::toupper( static_cast< unsigned char >( account.username.front( ) ) ) );
				}
				const auto [ lw, lh ] = xdraw::measure_text( initial, f_bold );
				dl.text( std::floor( photo.x + ( photo.w - lw ) * 0.5f ), std::floor( photo.y + ( photo.h - lh ) * 0.5f ), initial, tokens::col_text, f_bold );
			}
		}

		// ------------------------------------------------ sub-barra
		// Pilulas de vidro com as sub-abas da aba ativa. Legit: [Aim | Trigger]
		// e, ao lado, o grupo de arma em texto. Visuals: enemies/teammates/local
		// sao uma pagina so ("Players", com o seletor dentro da pagina) — clicar
		// em Players volta pro ultimo time aberto.
		static constexpr const char* k_legit_views[ ]{ "Aim", "Trigger" };
		static constexpr const char* k_weapon_groups[ ]{ "All", "Pistol", "SMG", "Rifle", "Shotgun", "Sniper", "LMG" };
		static constexpr const char* k_visual_subs[ ]{ "Players", "World ESP", "World Visuals", "Materials" };
		static int s_players_subtab{ 0 };
		const auto visuals = static_cast< int >( tab::visuals );
		const auto legit = static_cast< int >( tab::legitbot );
		if ( this->m_tab == visuals && this->m_subtab <= 2 )
		{
			s_players_subtab = this->m_subtab;
		}

		struct seg_group
		{
			std::array<std::string, k_max_subtabs> labels{};
			std::array<float, k_max_subtabs> widths{};
			int count{};
			int active{};
			float seg_pad{ 16.0f };
			float total{};
		};
		std::array<seg_group, 2> groups{};
		int group_count{};

		if ( this->m_tab == legit )
		{
			auto& views = groups[ group_count++ ];
			views.count = 2;
			views.active = std::clamp( this->m_legit_view, 0, 1 );
			for ( int i = 0; i < views.count; ++i ) views.labels[ i ] = k_legit_views[ i ];

			auto& weapons = groups[ group_count++ ];
			weapons.count = static_cast< int >( std::size( k_weapon_groups ) );
			weapons.active = std::clamp( this->m_subtab, 0, weapons.count - 1 );
			weapons.seg_pad = 13.0f;
			for ( int i = 0; i < weapons.count; ++i ) weapons.labels[ i ] = k_weapon_groups[ i ];
		}
		else if ( this->m_tab == visuals )
		{
			auto& g = groups[ group_count++ ];
			g.count = static_cast< int >( std::size( k_visual_subs ) );
			g.active = this->m_subtab <= 2 ? 0 : std::clamp( this->m_subtab - 2, 0, g.count - 1 );
			for ( int i = 0; i < g.count; ++i ) g.labels[ i ] = k_visual_subs[ i ];
		}
		else
		{
			const auto& def = k_subtab_defs[ std::clamp( this->m_tab, 0, static_cast< int >( tab::count ) - 1 ) ];
			if ( def.count > 0 )
			{
				auto& g = groups[ group_count++ ];
				g.count = std::min( def.count, k_max_subtabs );
				g.active = std::clamp( this->m_subtab, 0, g.count - 1 );
				// Title Case, siglas (ESP, FOV, HUD) em caixa alta
				for ( int i = 0; i < g.count; ++i ) g.labels[ i ] = std::string( xui::display_label( def.names[ i ] ? def.names[ i ] : "" ) );
			}
		}

		const auto has_subbar = group_count > 0;
		if ( has_subbar )
		{
			constexpr auto k_seg_h{ 30.0f };
			constexpr auto k_inset{ 3.0f };
			constexpr auto k_seg_gap{ 2.0f };
			constexpr auto k_group_gap{ 10.0f };
			const auto bar_y = std::floor( island.bottom( ) + k_island_gap );

			auto total_w{ 0.0f };
			for ( int g = 0; g < group_count; ++g )
			{
				auto& grp = groups[ g ];
				grp.total = k_inset * 2.0f;
				for ( int i = 0; i < grp.count; ++i )
				{
					// largura pelo negrito (o ativo): trocar de sub-aba nao mexe no layout
					grp.widths[ i ] = std::floor( xdraw::measure_text( grp.labels[ i ], f_bold ).first + grp.seg_pad * 2.0f );
					grp.total += grp.widths[ i ] + ( i ? k_seg_gap : 0.0f );
				}
				total_w += grp.total + ( g ? k_group_gap : 0.0f );
			}

			// polegar deslizante por grupo (posicao relativa ao grupo, pra nao
			// ficar pra tras enquanto o menu e arrastado); troca de aba = sem
			// deslize. As bordas sao molas: o polegar estica na direcao do
			// movimento e assenta; o clique da um aperto de ~3%.
			static liquid::stretch_pill s_thumb[ 2 ]{};
			static liquid::press_spring s_thumb_press[ 2 ]{};
			static int s_thumb_tab{ -1 };
			const auto snap = s_thumb_tab != this->m_tab;
			s_thumb_tab = this->m_tab;

			auto gx = std::floor( wx + ( w - total_w ) * 0.5f );
			for ( int g = 0; g < group_count; ++g )
			{
				const auto& grp = groups[ g ];
				const auto bar = xui::rect{ gx, bar_y, grp.total, k_subbar_h };
				glass_pill( bar, false );

				std::array<float, k_max_subtabs> xs{};
				auto sx = bar.x + k_inset;
				auto target_x{ 0.0f }, target_w{ 0.0f };
				for ( int i = 0; i < grp.count; ++i )
				{
					xs[ i ] = sx;
					if ( i == grp.active )
					{
						target_x = sx - bar.x;
						target_w = grp.widths[ i ];
					}
					sx += grp.widths[ i ] + k_seg_gap;
				}

				if ( snap )
				{
					s_thumb[ g ].snap( target_x, target_x + target_w );
				}
				s_thumb[ g ].step( target_x, target_x + target_w, dt );

				// clique primeiro (vale neste frame); o polegar e desenhado depois,
				// por baixo dos rotulos
				std::array<bool, k_max_subtabs> seg_hover{};
				auto seg_clicked{ false };
				auto seg_held{ false };
				for ( int i = 0; i < grp.count; ++i )
				{
					const auto seg = xui::rect{ xs[ i ], bar.y + k_inset, grp.widths[ i ], k_seg_h };
					const auto hovered = normal_interactive && input.in_rect( seg );
					seg_hover[ i ] = hovered;
					seg_held = seg_held || ( hovered && input.mouse_down && i == grp.active );
					if ( hovered && input.mouse_clicked )
					{
						seg_clicked = true;
						if ( this->m_tab == legit )
						{
							if ( g == 0 ) this->m_legit_view = i;
							else this->m_subtab = i;
						}
						else if ( this->m_tab == visuals )
						{
							this->m_subtab = i == 0 ? s_players_subtab : i + 2;
						}
						else
						{
							this->m_subtab = i;
						}
					}
				}

				s_thumb_press[ g ].step( seg_held, seg_clicked, dt );
				const auto thumb_press = s_thumb_press[ g ].scale( );
				{
					const auto l = static_cast< float >( s_thumb[ g ].left.x );
					const auto r = std::max( static_cast< float >( s_thumb[ g ].right.x ), l + k_seg_h * 0.6f );
					// esticado, o polegar afina um pouco (volume constante)
					const auto squash = std::clamp( static_cast< float >( s_thumb[ g ].stretch( target_w ) ) * 0.22f, 0.0f, 0.14f );
					const auto tw = ( r - l ) * thumb_press;
					const auto th = k_seg_h * ( 1.0f - squash ) * thumb_press;
					dl.rect_filled( bar.x + l + ( ( r - l ) - tw ) * 0.5f, bar.y + k_inset + ( k_seg_h - th ) * 0.5f, tw, th,
						tokens::col_text.alpha( 46 ), xdraw::corner_radius{ th * 0.5f } );
				}

				for ( int i = 0; i < grp.count; ++i )
				{
					const auto seg = xui::rect{ xs[ i ], bar.y + k_inset, grp.widths[ i ], k_seg_h };
					const auto hovered = seg_hover[ i ];

					const auto is_on = i == grp.active;
					const auto key = xui::fnv1a( "island_seg" ) + static_cast< std::uintptr_t >( this->m_tab * 64 + g * 16 + i ) * 4;
					const auto on = xui::anim::lerp( key, is_on ? 1.0f : 0.0f, 14.0f, is_on ? 1.0f : 0.0f );
					const auto hv = xui::anim::lerp( key + 1, hovered ? 1.0f : 0.0f, 16.0f );
					const auto col = xui::lerp( tokens::col_text_dim, tokens::col_text, std::max( on, hv * 0.7f ) );
					auto* font = is_on ? f_bold : f_regular;
					const auto [ tw, th ] = xdraw::measure_text( grp.labels[ i ], font );
					const auto pop = dl.begin_pop( );
					dl.text( std::floor( seg.x + ( seg.w - tw ) * 0.5f ), std::floor( seg.y + ( seg.h - th ) * 0.5f ), grp.labels[ i ], col, font );
					if ( is_on && !s_thumb_press[ g ].idle( ) )
					{
						dl.end_pop( pop, thumb_press, seg.x + seg.w * 0.5f, seg.y + seg.h * 0.5f );
					}
				}

				gx += grp.total + k_group_gap;
			}
		}

		// direita da ilha: [lupa] [salvar | config v] [avatar]. Mesma funcao de
		// antes (pedido do usuario), so reposicionados; aberta, a busca passa por
		// cima das abas ate o logo.
		const auto switcher_x = this->draw_config_switcher( avatar_rect.x - 6.0f, btn_y );
		this->draw_search_bar( switcher_x - 4.0f, tabs_right + 2.0f, std::floor( icy - 17.0f ), island.x + 8.0f + k_btn + 6.0f );
		this->m_search_mouse_blocked = this->search_swallows_mouse( );

		return k_island_h + ( has_subbar ? k_island_gap + k_subbar_h : 0.0f ) + k_body_gap;
	}

} // namespace rendering
