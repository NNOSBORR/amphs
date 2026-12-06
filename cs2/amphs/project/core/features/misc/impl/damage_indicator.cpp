#include <pch/pch.hpp>
#include "../damage_indicator.hpp"
#include <core/settings.hpp>
#include <core/rendering/rendering.hpp>
#include <external/xdraw/xui/xui.hpp>
#include <core/rendering/hud_fonts.hpp>

// Visual: mesma voz do indicador de DT (amphs-hud-voice) — vidro raio 8 com
// blur, minusculas, palavra-chave acesa. Uma retícula pequena na cor de
// destaque + "dmg" apagado + o numero aceso:
//   aparecer   desliza/fade e o numero conta de 0 ate o valor
//   trocar     (arma/valor) o numero rola ate o novo e a retícula da um "pop"
//   aim+trig   valores diferentes viram "aim N  trig N"
namespace features::misc::damage_indicator {

	namespace {

		constexpr float k_pi{ 3.14159265358979f };

		// Estado visual (so a thread de render mexe).
		float g_show{};
		float g_aim_vis{};
		float g_trig_vis{};
		float g_aim_num{};
		float g_trig_num{};
		float g_split{};	// 0 = "dmg N", 1 = "aim N  trig N"
		float g_pop{};
		int g_last_aim{ -1 };
		int g_last_trig{ -1 };

		[[nodiscard]] float approach( float cur, float target, float speed, float dt )
		{
			return cur + ( target - cur ) * ( 1.0f - std::exp( -speed * dt ) );
		}

		[[nodiscard]] std::uint8_t a8( float v )
		{
			return static_cast< std::uint8_t >( std::clamp( v, 0.0f, 255.0f ) );
		}

		[[nodiscard]] xdraw::color fade( xdraw::color c, float k )
		{
			c.a = a8( static_cast< float >( c.a ) * k );
			return c;
		}

		// Retícula: anel + 4 riscos curtos para fora, gira um pouco no pop.
		void reticle( xdraw::draw_list& dl, float cx, float cy, float r, float thick, float spin, xdraw::color col )
		{
			dl.circle( cx, cy, r, col, thick, 24 );
			for ( int i = 0; i < 4; ++i )
			{
				const auto a = spin + static_cast< float >( i ) * k_pi * 0.5f;
				const auto c = std::cos( a );
				const auto s = std::sin( a );
				dl.line( cx + c * ( r - thick * 1.6f ), cy + s * ( r - thick * 1.6f ),
					cx + c * ( r + thick * 1.4f ), cy + s * ( r + thick * 1.4f ), col, thick );
			}
			dl.circle_filled( cx, cy, std::max( 1.0f, thick * 0.75f ), col, 12 );
		}

	} // namespace

	void draw( xdraw::draw_list& dl, const state& st )
	{
		const auto& style = xui::ctx( ).style;
		const auto dt = std::clamp( xdraw::delta_time( ), 0.0f, 0.1f );

		const auto aim_on = st.aim || ( st.demo && !st.trig );
		const auto trig_on = st.trig;
		const auto visible = st.aim || st.trig || st.demo;

		const auto was_hidden = g_show <= 0.01f;
		g_show = approach( g_show, visible ? 1.0f : 0.0f, 14.0f, dt );
		if ( g_show <= 0.01f )
		{
			// Some de vez: na proxima aparicao o numero conta de novo do zero.
			g_aim_num = g_trig_num = 0.0f;
			g_aim_vis = g_trig_vis = g_split = g_pop = 0.0f;
			g_last_aim = g_last_trig = -1;
			return;
		}

		g_aim_vis = approach( g_aim_vis, aim_on ? 1.0f : 0.0f, 16.0f, dt );
		g_trig_vis = approach( g_trig_vis, trig_on ? 1.0f : 0.0f, 16.0f, dt );

		const auto aim_v = std::clamp( st.aim_value, 0, 999 );
		const auto trig_v = std::clamp( st.trig_value, 0, 999 );
		const auto split = aim_on && trig_on && aim_v != trig_v;
		g_split = approach( g_split, split ? 1.0f : 0.0f, 16.0f, dt );

		// Pop quando aparece ou o valor muda (troca de arma/grupo, slider).
		const auto shown_v = aim_on ? aim_v : trig_v;
		if ( was_hidden || ( aim_on && aim_v != g_last_aim ) || ( trig_on && trig_v != g_last_trig ) )
			g_pop = 1.0f;
		g_last_aim = aim_on ? aim_v : -1;
		g_last_trig = trig_on ? trig_v : -1;
		g_pop *= std::exp( -dt * 5.0f );

		// Numero rola ate o alvo (rapido no comeco, assenta no fim).
		g_aim_num = approach( g_aim_num, static_cast< float >( aim_on ? aim_v : trig_v ), 12.0f, dt );
		g_trig_num = approach( g_trig_num, static_cast< float >( trig_v ), 12.0f, dt );

		// ---- medidas ----------------------------------------------------------
		auto* const font = rendering::g_hud_fonts.bold[ rendering::fonts::size::petite ];

		char aim_txt[ 8 ]{};
		char trig_txt[ 8 ]{};
		std::snprintf( aim_txt, sizeof( aim_txt ), "%d", static_cast< int >( std::lround( g_aim_num ) ) );
		std::snprintf( trig_txt, sizeof( trig_txt ), "%d", static_cast< int >( std::lround( g_trig_num ) ) );

		// Largura reservada pelo valor FINAL: o numero rolando nao faz a capsula
		// tremer.
		char aim_final[ 8 ]{};
		char trig_final[ 8 ]{};
		std::snprintf( aim_final, sizeof( aim_final ), "%d", shown_v );
		std::snprintf( trig_final, sizeof( trig_final ), "%d", trig_v );

		const auto [dmg_w, th] = xdraw::measure_text( "dmg", font );
		const auto aim_lbl_w = xdraw::measure_text( "aim", font ).first;
		const auto trig_lbl_w = xdraw::measure_text( "trig", font ).first;
		const auto aim_num_w = std::max( xdraw::measure_text( aim_final, font ).first, xdraw::measure_text( aim_txt, font ).first );
		const auto trig_num_w = std::max( xdraw::measure_text( trig_final, font ).first, xdraw::measure_text( trig_txt, font ).first );

		const auto pad_x = 8.0f;
		const auto ret_r = 4.0f;
		const auto ret_gap = 6.0f;
		const auto lbl_gap = 4.0f;
		const auto word_gap = 8.0f;
		const auto h = std::round( std::max( th + 8.0f, 20.0f ) );

		// "dmg" encolhe para "aim" quando a segunda metade entra.
		const auto first_lbl_w = dmg_w + ( aim_lbl_w - dmg_w ) * g_split;
		const auto second_w = ( word_gap + trig_lbl_w + lbl_gap + trig_num_w ) * g_split;
		const auto w = std::round( pad_x * 2.0f + ret_r * 2.0f + ret_gap + first_lbl_w + lbl_gap + aim_num_w + second_w );

		const auto [vw, vh] = xdraw::viewport_size( );
		auto x{ 0.0f };
		auto y{ 0.0f };
		auto& pos = settings::g_combat.m_legitbot.m_damage_indicator;
		const auto grabbable = rendering::hud_drag( xui::fnv1a( "hud_damage_indicator" ), w, h,
			std::floor( ( static_cast< float >( vw ) - w ) * 0.5f ), std::floor( static_cast< float >( vh ) * 0.5f + 22.0f ),
			pos.pos_x.value, pos.pos_y.value, x, y );
		x = std::floor( x );
		// entra subindo 4 px junto com o fade
		y = std::floor( y + ( 1.0f - g_show ) * 4.0f );

		// Placeholder do menu um pouco mais apagado que o real.
		const auto master = g_show * ( st.demo && !st.aim && !st.trig ? 0.8f : 1.0f );
		const auto radius = xdraw::corner_radius{ std::min( 8.0f, h * 0.5f ) };

		// ---- vidro ------------------------------------------------------------
		auto glass = style.window_bg;
		glass.a = a8( static_cast< float >( glass.a ) * 0.7f * master );
		dl.rect_filled_blurred( x, y, w, h, radius, xdraw::color{ 255, 255, 255, a8( 255.0f * master ) } );
		dl.rect_filled( x, y, w, h, glass, radius );
		dl.rect( x, y, w, h, xdraw::color{ 255, 255, 255, a8( 22.0f * master ) }, radius );
		if ( grabbable )
			dl.rect( x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, fade( style.accent, master ), xdraw::corner_radius{ radius.tl + 2.0f } );

		const auto accent = style.accent;
		const auto text_y = std::floor( y + ( h - th ) * 0.5f + 0.5f );
		auto cursor = x + pad_x;

		dl.push_clip( x, y, w, h );

		// ---- retícula -----------------------------------------------------------
		{
			const auto cx = cursor + ret_r;
			const auto cy = y + h * 0.5f;
			if ( g_pop > 0.02f )
				dl.circle_filled( cx, cy, ret_r * ( 1.0f + 1.1f * g_pop ), fade( accent, 0.22f * g_pop * master ), 24 );
			reticle( dl, cx, cy, ret_r * ( 1.0f + 0.25f * g_pop ), 1.25f, g_pop * k_pi * 0.25f, fade( accent, master ) );
			cursor += ret_r * 2.0f + ret_gap;
		}

		// ---- "dmg"/"aim" N ------------------------------------------------------
		{
			const auto lbl_a = master * std::max( g_aim_vis, 1.0f - g_split );
			if ( g_split < 0.99f )
				dl.text( std::floor( cursor ), text_y, "dmg", fade( style.text_dim, lbl_a * ( 1.0f - g_split ) ), font );
			if ( g_split > 0.01f )
				dl.text( std::floor( cursor ), text_y, "aim", fade( style.text_dim, master * g_split ), font );
			cursor += first_lbl_w + lbl_gap;

			dl.text( std::floor( cursor ), text_y, aim_txt, fade( accent, master ), font );
			cursor += aim_num_w;
		}

		// ---- "trig" N (so com os dois ativos e valores diferentes) -------------
		if ( g_split > 0.01f )
		{
			const auto a = master * g_split;
			cursor += word_gap * g_split;
			dl.text( std::floor( cursor ), text_y, "trig", fade( style.text_dim, a ), font );
			cursor += trig_lbl_w + lbl_gap;
			dl.text( std::floor( cursor ), text_y, trig_txt, fade( accent, a ), font );
		}

		dl.pop_clip( );
	}

} // namespace features::misc::damage_indicator
