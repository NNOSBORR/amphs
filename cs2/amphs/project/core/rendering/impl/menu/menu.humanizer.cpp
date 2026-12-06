#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/combat/humanize/humanizer.hpp>

#include "../../rendering.hpp"
#include "island_ui.hpp"

// Humanizer (2026-11-10): popup do card AIMBOT com 4 abas (Curve / Trajectory /
// Noise / Calibration) e a janela modal de calibracao (24 flicks). O modelo e
// a analise moram em core/features/combat/humanize/humanizer.*; aqui so UI.

namespace rendering::humanizer_ui {

	namespace hz = features::combat::humanize::humanizer;
	using wgroup = settings::combat::legitbot::weapon_group;
	using clock = std::chrono::steady_clock;

	namespace {

		constexpr const char* k_group_display[ ]{ "General", "Pistol", "SMG", "Rifle", "Shotgun", "Sniper", "LMG" };
		constexpr int k_moves = 24;
		constexpr float k_pi = 3.14159265f;

		const char* group_name( int idx )
		{
			return k_group_display[ std::clamp( idx, 0, 6 ) ];
		}

		std::uint8_t a8( float v, float alpha = 1.0f )
		{
			return island::a8( v, alpha );
		}

		float now_s( )
		{
			static const auto t0 = clock::now( );
			return std::chrono::duration<float>( clock::now( ) - t0 ).count( );
		}

		xdraw::color curve_color( )
		{
			return xui::lerp( xui::ctx( ).style.control_on, xdraw::color{ 255, 255, 255, 255 }, 0.18f );
		}

		float hash01( std::uint32_t n )
		{
			n = ( n << 13 ) ^ n;
			n = n * ( n * n * 15731u + 789221u ) + 1376312589u;
			return static_cast< float >( n & 0x7fffffffu ) / 2147483647.0f;
		}

		float vnoise( float t, std::uint32_t seed )
		{
			const auto fi = std::floor( t );
			const auto f = t - fi;
			const auto i = static_cast< std::uint32_t >( static_cast< std::int64_t >( fi ) & 0xffffffff );
			const auto a = hash01( i * 7919u + seed );
			const auto b = hash01( ( i + 1u ) * 7919u + seed );
			const auto s = f * f * ( 3.0f - 2.0f * f );
			return a + ( b - a ) * s;
		}

		float min_jerk( float t )
		{
			t = std::clamp( t, 0.0f, 1.0f );
			return t * t * t * ( 10.0f - 15.0f * t + 6.0f * t * t );
		}

		struct plot
		{
			xui::rect r{};
			xui::rect ir{};
			[[nodiscard]] float px( float u ) const { return this->ir.x + u * this->ir.w; }
			[[nodiscard]] float py( float v ) const { return this->ir.y + this->ir.h - v * this->ir.h; }
		};

		void dashed_line( xdraw::draw_list& dl, float x0, float y0, float x1, float y1, xdraw::color col, float dash = 5.0f, float gap = 4.0f )
		{
			const auto dx = x1 - x0, dy = y1 - y0;
			const auto len = std::sqrt( dx * dx + dy * dy );
			if ( len < 1.0f ) return;
			const auto ux = dx / len, uy = dy / len;
			for ( auto d = 0.0f; d < len; d += dash + gap )
			{
				const auto e = std::min( d + dash, len );
				dl.line( x0 + ux * d, y0 + uy * d, x0 + ux * e, y0 + uy * e, col, 1.0f );
			}
		}

		plot graph_frame( xdraw::draw_list& dl, const xui::rect& r, std::string_view label, std::string_view note = {} )
		{
			dl.rect_filled( r.x, r.y, r.w, r.h, xdraw::color{ 0, 0, 0, 70 }, xdraw::corner_radius{ 12.0f } );
			dl.rect( r.x, r.y, r.w, r.h, tokens::col_text.alpha( 16 ), xdraw::corner_radius{ 12.0f }, 1.0f );
			for ( int i = 1; i < 6; ++i )
			{
				const auto x = std::floor( r.x + r.w * static_cast< float >( i ) / 6.0f ) + 0.5f;
				dl.line( x, r.y + 1.0f, x, r.y + r.h - 1.0f, tokens::col_text.alpha( 9 ), 1.0f );
			}
			for ( int j = 1; j < 4; ++j )
			{
				const auto y = std::floor( r.y + r.h * static_cast< float >( j ) / 4.0f ) + 0.5f;
				dl.line( r.x + 1.0f, y, r.x + r.w - 1.0f, y, tokens::col_text.alpha( 9 ), 1.0f );
			}

			auto* f = island::font_regular( );
			const auto [ lw, lh ] = xdraw::measure_text( label, f );
			dl.text( std::floor( r.x + 12.0f ), std::floor( r.y + 9.0f ), label, tokens::col_text_dim.alpha( 200 ), f );
			if ( !note.empty( ) )
			{
				dl.text( std::floor( r.x + 12.0f + lw + 6.0f ), std::floor( r.y + 9.0f ), note, tokens::col_text_dim.alpha( 120 ), f );
			}

			plot p{};
			p.r = r;
			// topo da area abaixo do rotulo (o controle de cima nao cobre o texto)
			p.ir = xui::rect{ r.x + 16.0f, r.y + 28.0f, r.w - 32.0f, r.h - 40.0f };
			return p;
		}

		void endpoint( xdraw::draw_list& dl, float x, float y, xdraw::color col )
		{
			dl.circle_filled( x, y, 4.0f, xdraw::color{ 18, 18, 26, 255 } );
			dl.circle( x, y, 4.0f, col, 1.6f );
		}

		void curve_polyline( xdraw::draw_list& dl, const plot& p, const hz::bezier& b, xdraw::color col, float thickness )
		{
			std::array<float, 2 * 49> pts{};
			for ( int i = 0; i <= 48; ++i )
			{
				float x{}, y{};
				hz::bezier_point( b, static_cast< float >( i ) / 48.0f, x, y );
				pts[ static_cast< std::size_t >( i * 2 ) ] = p.px( x );
				pts[ static_cast< std::size_t >( i * 2 + 1 ) ] = p.py( y );
			}
			dl.polyline( pts, col, false, thickness );
		}

		// ---- Curve ----

		void curve_graph( wgroup& wg, float w, float h )
		{
			auto& c = xui::ctx( );
			auto& dl = xui::draw::current( );
			const auto r = xui::layout::item( w, h );
			const auto p = graph_frame( dl, r, "Approach to the target" );
			const auto b = hz::group_curve( wg );
			const auto acc = curve_color( );

			const auto p0x = p.px( 0.0f ), p0y = p.py( 0.0f );
			const auto p3x = p.px( 1.0f ), p3y = p.py( 1.0f );
			auto h1x = p.px( b.x1 ), h1y = p.py( b.y1 );
			auto h2x = p.px( b.x2 ), h2y = p.py( b.y2 );

			// arrasto dos dois controles; mexer num preset vira "custom" com a
			// curva do preset como ponto de partida
			static int s_drag{};
			const auto& in = c.input;
			const auto can = !c.overlay_blocking( ) && island::mouse_in_clip( );
			// (nada de "near": macro vazia do windows.h)
			const auto close_to = [ & ]( float x, float y ) { const auto dx = in.mouse_x - x, dy = in.mouse_y - y; return dx * dx + dy * dy < 100.0f; };
			const auto hot1 = can && close_to( h1x, h1y );
			const auto hot2 = can && !hot1 && close_to( h2x, h2y );
			if ( s_drag == 0 && in.mouse_clicked && ( hot1 || hot2 ) )
			{
				s_drag = hot1 ? 1 : 2;
				if ( wg.hz_preset.value != 0 )
				{
					wg.hz_curve_x1.value = b.x1;
					wg.hz_curve_y1.value = b.y1;
					wg.hz_curve_x2.value = b.x2;
					wg.hz_curve_y2.value = b.y2;
					wg.hz_preset.value = 0;
				}
			}
			if ( s_drag != 0 && !in.mouse_down )
			{
				s_drag = 0;
			}
			if ( s_drag != 0 )
			{
				const auto u = std::clamp( ( in.mouse_x - p.ir.x ) / p.ir.w, 0.0f, 1.0f );
				const auto v = std::clamp( ( p.ir.y + p.ir.h - in.mouse_y ) / p.ir.h, 0.0f, 1.0f );
				( s_drag == 1 ? wg.hz_curve_x1 : wg.hz_curve_x2 ).value = std::round( u * 100.0f ) / 100.0f;
				( s_drag == 1 ? wg.hz_curve_y1 : wg.hz_curve_y2 ).value = std::round( v * 100.0f ) / 100.0f;
			}
			const auto bn = hz::group_curve( wg );
			h1x = p.px( bn.x1 ); h1y = p.py( bn.y1 );
			h2x = p.px( bn.x2 ); h2y = p.py( bn.y2 );

			dl.line( p0x, p0y, h1x, h1y, tokens::col_text.alpha( 46 ), 1.0f );
			dl.line( p3x, p3y, h2x, h2y, tokens::col_text.alpha( 46 ), 1.0f );
			curve_polyline( dl, p, bn, acc, 2.2f );

			// bolinha percorrendo a curva no tempo real do movimento (ritmo)
			const auto t = std::fmod( now_s( ), 2.1f ) / 1.5f;
			if ( t <= 1.0f )
			{
				const auto fade = std::min( 1.0f, std::min( t * 8.0f, ( 1.0f - t ) * 8.0f + 0.35f ) );
				dl.circle_filled( p.px( t ), p.py( hz::bezier_eval( bn, t ) ), 3.0f, tokens::col_text.alpha( a8( 220.0f, fade ) ) );
			}

			endpoint( dl, p0x, p0y, acc );
			endpoint( dl, p3x, p3y, acc );
			const auto handle = [ & ]( float x, float y, bool hot, bool drag )
				{
					const auto big = hot || drag;
					dl.circle_filled( x, y, big ? 5.5f : 4.5f, big ? acc : xdraw::color{ 18, 18, 26, 255 } );
					dl.circle( x, y, big ? 5.5f : 4.5f, acc, 1.6f );
				};
			handle( h1x, h1y, hot1, s_drag == 1 );
			handle( h2x, h2y, hot2, s_drag == 2 );
		}

		void curve_controls( wgroup& wg )
		{
			xui::combo( "preset##hz", wg.hz_preset.value, hz::k_preset_names, hz::k_preset_count );
			xui::slider_int( "duration##hz", wg.hz_duration.value, 50, 250, "%d%%" );
			xui::slider_float( "curve threshold##hz", wg.hz_curve_threshold.value, 0.2f, 20.0f, "%.1f\xC2\xB0" );
			xui::slider_float( "switch threshold##hz", wg.hz_switch_threshold.value, 0.0f, 30.0f,
				wg.hz_switch_threshold.value <= 0.0f ? "off" : "%.1f\xC2\xB0" );
		}

		// ---- Trajectory ----

		void trajectory_graph( const hz::params& pr, float w, float h )
		{
			auto& dl = xui::draw::current( );
			const auto r = xui::layout::item( w, h );
			const auto p = graph_frame( dl, r, "Path to the target" );
			const auto acc = curve_color( );

			const auto sx = p.ir.x + 4.0f;
			const auto sy = std::floor( p.ir.y + p.ir.h * 0.62f );
			const auto tx = p.ir.x + p.ir.w - 30.0f;
			const auto d = tx - sx;

			dashed_line( dl, sx, sy, tx, sy, tokens::col_text.alpha( 26 ) );

			const auto path = [ & ]( float arc, float land, float side, xdraw::color col, float th )
				{
					std::array<float, 2 * 33> pts{};
					for ( int i = 0; i <= 32; ++i )
					{
						const auto q = static_cast< float >( i ) / 32.0f;
						pts[ static_cast< std::size_t >( i * 2 ) ] = sx + d * ( 1.0f + land ) * q;
						pts[ static_cast< std::size_t >( i * 2 + 1 ) ] = sy - side * arc * d * 4.0f * q * ( 1.0f - q );
					}
					dl.polyline( pts, col, false, th );
					return sx + d * ( 1.0f + land );
				};

			// variacoes (o que muda de um flick pro outro)
			static constexpr float k_g[ ]{ -1.0f, 1.0f, -0.45f, 0.6f };
			for ( int k = 0; k < 4; ++k )
			{
				const auto side = pr.arc_side == 1 ? 1.0f : pr.arc_side == 2 ? -1.0f : ( k % 2 ? -1.0f : 1.0f );
				path( std::max( 0.0f, pr.arc + pr.arc_sd * k_g[ k ] ), pr.land + pr.land_sd * k_g[ 3 - k ], side, acc.alpha( 40 ), 1.0f );
			}

			const auto side = pr.arc_side == 2 ? -1.0f : 1.0f;
			const auto ex = path( pr.arc, pr.land, side, acc, 2.2f );

			// correcao: volta curta do ponto de chegada ate o alvo
			if ( std::fabs( ex - tx ) > 1.5f )
			{
				std::array<float, 2 * 9> pts{};
				for ( int i = 0; i <= 8; ++i )
				{
					const auto q = static_cast< float >( i ) / 8.0f;
					pts[ static_cast< std::size_t >( i * 2 ) ] = ex + ( tx - ex ) * min_jerk( q );
					pts[ static_cast< std::size_t >( i * 2 + 1 ) ] = sy - 5.0f * 4.0f * q * ( 1.0f - q );
				}
				dl.polyline( pts, acc.alpha( 150 ), false, 1.5f );
			}

			// espalhamento da chegada
			const auto spread = std::max( 3.0f, pr.land_sd * d );
			dl.circle( tx + pr.land * d, sy, spread, tokens::col_text.alpha( 34 ), 1.0f );

			dl.circle_filled( sx, sy, 3.5f, tokens::col_text.alpha( 210 ) );
			dl.circle( tx, sy, 7.0f, tokens::col_text.alpha( 170 ), 1.4f );
			dl.circle_filled( tx, sy, 2.2f, acc );

			char note[ 48 ]{};
			std::snprintf( note, sizeof( note ), "lands %+.0f%%", pr.land * 100.0f );
			auto* f = island::font_regular( );
			const auto [ nw, nh ] = xdraw::measure_text( note, f );
			dl.text( std::floor( r.x + r.w - 12.0f - nw ), std::floor( r.y + r.h - nh - 8.0f ), note, tokens::col_text_dim.alpha( 130 ), f );
		}

		void trajectory_controls( wgroup& wg )
		{
			xui::slider_int( "arc##hz", wg.hz_arc.value, 0, 40, "%d%%" );
			xui::combo( "arc side##hz", wg.hz_arc_side.value, hz::k_side_names, 3 );
			xui::slider_int( "lands at##hz", wg.hz_land.value, -15, 15, "%+d%%" );
			xui::slider_int( "spread##hz", wg.hz_land_spread.value, 0, 15, "\xC2\xB1%d%%" );
			xui::slider_int( "correction##hz", wg.hz_correction.value, 40, 300, "%d ms" );
		}

		// ---- Noise ----

		void noise_graph( const hz::params& pr, float w, float h )
		{
			auto& dl = xui::draw::current( );
			const auto r = xui::layout::item( w, h );
			const auto p = graph_frame( dl, r, "Hand on the target" );
			const auto acc = curve_color( );

			const auto mid = std::floor( p.ir.y + p.ir.h * 0.55f ) + 0.5f;
			dl.line( p.ir.x, mid, p.ir.x + p.ir.w, mid, tokens::col_text.alpha( 22 ), 1.0f );

			const auto amp = std::max( pr.shake_deg, 0.0f );
			const auto jerk = pr.jerks_per_s > 0.0f ? pr.jerk_deg : 0.0f;
			const auto range = std::max( amp * 1.6f + jerk * 1.2f, 0.02f );
			const auto scale = p.ir.h * 0.42f / range;
			const auto tau = std::max( pr.track_tau_s, 0.02f );

			// janela de 2 s rolando: tremor (ruido de valor) + trancos por fenda
			const auto t1 = now_s( );
			const auto t0 = t1 - 2.0f;
			const auto sample = [ & ]( float t, float axis )
				{
					const auto env = 0.5f + vnoise( t * 1.3f, 11u + static_cast< std::uint32_t >( axis * 7.0f ) );
					auto v = amp * env * std::sin( 2.0f * k_pi * pr.shake_hz * t + axis * 1.7f + 0.8f * vnoise( t * 0.5f, 5u ) ) * ( axis > 0.5f ? 0.6f : 1.0f );
					const auto slot = static_cast< std::int64_t >( std::floor( t * 4.0f ) );
					for ( auto j = slot - 4; j <= slot; ++j )
					{
						const auto uj = static_cast< std::uint32_t >( j & 0xffffffff );
						if ( hash01( uj * 31u + 3u ) >= pr.jerks_per_s / 4.0f ) continue;
						const auto tj = ( static_cast< float >( j ) + hash01( uj * 17u + 9u ) ) / 4.0f;
						if ( t < tj ) continue;
						const auto ang = hash01( uj * 13u + 1u ) * 2.0f * k_pi;
						const auto mag = jerk * ( 0.5f + hash01( uj * 5u + 7u ) ) * ( axis > 0.5f ? std::sin( ang ) * 0.6f : std::cos( ang ) );
						const auto dt = t - tj;
						v += dt < 0.06f ? mag * min_jerk( dt / 0.06f ) : mag * std::exp( -( dt - 0.06f ) / tau );
					}
					return v;
				};

			for ( int axis = 1; axis >= 0; --axis )
			{
				std::array<float, 2 * 97> pts{};
				for ( int i = 0; i <= 96; ++i )
				{
					const auto q = static_cast< float >( i ) / 96.0f;
					const auto v = sample( t0 + 2.0f * q, static_cast< float >( axis ) );
					pts[ static_cast< std::size_t >( i * 2 ) ] = p.px( q );
					pts[ static_cast< std::size_t >( i * 2 + 1 ) ] = std::clamp( mid - v * scale, p.r.y + 4.0f, p.r.y + p.r.h - 4.0f );
				}
				dl.polyline( pts, axis == 0 ? acc : tokens::col_text.alpha( 70 ), false, axis == 0 ? 1.8f : 1.2f );
			}

			char note[ 32 ]{};
			std::snprintf( note, sizeof( note ), "\xC2\xB1%.2f\xC2\xB0", range );
			auto* f = island::font_regular( );
			const auto [ nw, nh ] = xdraw::measure_text( note, f );
			dl.text( std::floor( r.x + r.w - 12.0f - nw ), std::floor( r.y + 9.0f ), note, tokens::col_text_dim.alpha( 130 ), f );
		}

		void noise_controls( wgroup& wg )
		{
			xui::slider_int( "shake##hz", wg.hz_shake.value, 0, 100, "%d%%" );
			xui::slider_int( "shake speed##hz", wg.hz_shake_hz.value, 3, 14, "%d hz" );
			xui::slider_float( "jerks##hz", wg.hz_jerks.value, 0.0f, 3.0f, wg.hz_jerks.value <= 0.0f ? "off" : "%.1f/s" );
			xui::slider_int( "speed variation##hz", wg.hz_speed_var.value, 0, 40, "\xC2\xB1%d%%" );
		}

		// ---- Calibration (aba) ----

		void calibration_graph( const wgroup& wg, float w, float h )
		{
			auto& dl = xui::draw::current( );
			const auto r = xui::layout::item( w, h );
			const auto moves = wg.hz_cal_moves.value;
			char note[ 48 ]{};
			if ( moves > 0 ) std::snprintf( note, sizeof( note ), "\xC2\xB7  %d moves", moves );
			else std::snprintf( note, sizeof( note ), "\xC2\xB7  not calibrated yet" );
			const auto p = graph_frame( dl, r, "Your own move", note );
			const auto acc = curve_color( );

			if ( moves <= 0 )
			{
				const auto y = std::floor( p.ir.y + p.ir.h * 0.5f ) + 0.5f;
				dl.line( p.px( 0.0f ), y, p.px( 1.0f ), y, acc.alpha( 150 ), 1.4f );
				endpoint( dl, p.px( 0.0f ), y, acc );
				endpoint( dl, p.px( 1.0f ), y, acc );
				return;
			}

			curve_polyline( dl, p, hz::group_curve( wg ), tokens::col_text.alpha( 46 ), 1.2f );
			curve_polyline( dl, p, hz::calibrated_curve( wg ), acc, 2.2f );
			endpoint( dl, p.px( 0.0f ), p.py( 0.0f ), acc );
			endpoint( dl, p.px( 1.0f ), p.py( 1.0f ), acc );
		}

		void stat_row( float w, std::string_view label, std::string_view value, bool first )
		{
			auto& dl = xui::draw::current( );
			const auto row = xui::layout::item( w, 20.0f );
			if ( !first )
			{
				dl.line( row.x, row.y - 4.5f, row.x + row.w, row.y - 4.5f, tokens::col_text.alpha( 12 ), 1.0f );
			}
			const auto [ lw, lh ] = xdraw::measure_text( label );
			dl.text( row.x + 2.0f, std::floor( row.y + ( row.h - lh ) * 0.5f ), label, tokens::col_text.alpha( 235 ) );
			const auto [ vw, vh ] = xdraw::measure_text( value );
			dl.text( std::floor( row.x + row.w - vw - 4.0f ), std::floor( row.y + ( row.h - vh ) * 0.5f ), value, tokens::col_text_dim.alpha( 170 ) );
		}

	} // namespace

	// ---- janela de calibracao ----

	namespace {

		enum class stage : int { intro, wait, live, done, failed };

		struct calib_t
		{
			bool active{};
			int group{};
			stage st{ stage::intro };
			std::vector<hz::move_rec> moves{};
			hz::move_rec cur{};
			float ax{}, ay{};               // anel / ponto de partida (local do grid)
			float tx{}, ty{};               // alvo (local do grid)
			clock::time_point next_at{};
			clock::time_point appear_at{};
			std::array<float, k_moves> frac{};
			std::uint32_t rng{ 0x51ED270Bu };
			hz::calibration result{};
			float anim{};
			float pop{};
			float miss{};
			float miss_x{}, miss_y{};
			float grid_w{}, grid_h{};
		};

		calib_t g_cal{};

		float crand( )
		{
			auto& s = g_cal.rng;
			s ^= s << 13;
			s ^= s >> 17;
			s ^= s << 5;
			return static_cast< float >( s >> 8 ) * ( 1.0f / 16777216.0f );
		}

		void restart( )
		{
			g_cal.st = stage::intro;
			g_cal.moves.clear( );
			g_cal.moves.reserve( k_moves );
			g_cal.cur = {};
			g_cal.rng ^= static_cast< std::uint32_t >( clock::now( ).time_since_epoch( ).count( ) ) | 1u;
			for ( int i = 0; i < k_moves; ++i )
				g_cal.frac[ static_cast< std::size_t >( i ) ] = ( static_cast< float >( i ) + 0.5f ) / static_cast< float >( k_moves );
			for ( int i = k_moves - 1; i > 0; --i )
			{
				const auto j = std::min( i, static_cast< int >( crand( ) * static_cast< float >( i + 1 ) ) );
				std::swap( g_cal.frac[ static_cast< std::size_t >( i ) ], g_cal.frac[ static_cast< std::size_t >( j ) ] );
			}
		}

		void pick_target( )
		{
			const auto gw = g_cal.grid_w, gh = g_cal.grid_h;
			constexpr auto m = 26.0f;
			const auto idx = std::min( static_cast< int >( g_cal.moves.size( ) ), k_moves - 1 );
			const auto dmin = 70.0f;
			const auto dmax = std::max( dmin + 20.0f, std::min( gw * 0.62f, 430.0f ) );
			const auto d = dmin + ( dmax - dmin ) * g_cal.frac[ static_cast< std::size_t >( idx ) ];

			const auto inside = [ & ]( float x, float y ) { return x >= m && x <= gw - m && y >= m && y <= gh - m; };
			for ( int i = 0; i < 64; ++i )
			{
				const auto a = crand( ) * 2.0f * k_pi;
				const auto x = g_cal.ax + std::cos( a ) * d;
				const auto y = g_cal.ay + std::sin( a ) * d;
				if ( inside( x, y ) )
				{
					g_cal.tx = x;
					g_cal.ty = y;
					return;
				}
			}
			// nao coube em direcao nenhuma: vai pro lado do centro e prende na borda
			const auto a = std::atan2( gh * 0.5f - g_cal.ay, gw * 0.5f - g_cal.ax ) + ( crand( ) - 0.5f ) * 1.2f;
			g_cal.tx = std::clamp( g_cal.ax + std::cos( a ) * d, m, gw - m );
			g_cal.ty = std::clamp( g_cal.ay + std::sin( a ) * d, m, gh - m );
		}

		void schedule_next( )
		{
			g_cal.st = stage::wait;
			const auto ms = 220.0f + crand( ) * 300.0f;
			g_cal.next_at = clock::now( ) + std::chrono::microseconds( static_cast< long long >( ms * 1000.0f ) );
			pick_target( );
		}

		void close_calibration( )
		{
			g_cal.active = false;
			g_cal.moves.clear( );
			g_cal.moves.shrink_to_fit( );
			g_cal.cur = {};
		}

		void sparkle_icon( xdraw::draw_list& dl, float cx, float cy, float r, xdraw::color col )
		{
			const auto k = r * 0.28f;
			dl.triangle_filled( cx, cy - r, cx + k, cy, cx - k, cy, col );
			dl.triangle_filled( cx, cy + r, cx - k, cy, cx + k, cy, col );
			dl.triangle_filled( cx - r, cy, cx, cy - k, cx, cy + k, col );
			dl.triangle_filled( cx + r, cy, cx, cy + k, cx, cy - k, col );
		}

		void keyboard_icon( xdraw::draw_list& dl, float x, float y, xdraw::color col )
		{
			dl.rect( x, y, 13.0f, 9.0f, col, xdraw::corner_radius{ 2.0f }, 1.1f );
			for ( int i = 0; i < 3; ++i )
				dl.rect_filled( x + 2.5f + static_cast< float >( i ) * 3.0f, y + 2.5f, 1.6f, 1.6f, col );
			dl.rect_filled( x + 3.5f, y + 5.6f, 6.0f, 1.3f, col );
		}

		void refresh_icon( xdraw::draw_list& dl, float cx, float cy, float r, xdraw::color col )
		{
			std::array<float, 2 * 15> pts{};
			for ( int i = 0; i <= 14; ++i )
			{
				const auto a = -k_pi * 0.35f + static_cast< float >( i ) / 14.0f * k_pi * 1.55f;
				pts[ static_cast< std::size_t >( i * 2 ) ] = cx + std::cos( a ) * r;
				pts[ static_cast< std::size_t >( i * 2 + 1 ) ] = cy + std::sin( a ) * r;
			}
			dl.polyline( pts, col, false, 1.4f );
			const auto a0 = -k_pi * 0.35f;
			const auto ex = cx + std::cos( a0 ) * r, ey = cy + std::sin( a0 ) * r;
			dl.triangle_filled( ex - 3.2f, ey - 1.0f, ex + 1.6f, ey - 3.6f, ex + 1.2f, ey + 1.8f, col );
		}

		bool accent_pill( std::uintptr_t id, const xui::rect& r, std::string_view label, float alpha, bool icon )
		{
			auto& in = xui::ctx( ).input;
			auto& dl = xdraw::get( xdraw::layer::top );
			const auto hovered = in.in_rect( r );
			const auto hv = xui::anim::lerp( id, hovered ? 1.0f : 0.0f, 16.0f );
			const auto on = xui::ctx( ).style.control_on;
			const auto bg = xui::lerp( on, xdraw::color{ 255, 255, 255, 255 }, 0.12f * hv );
			dl.rect_filled( r.x, r.y, r.w, r.h, bg.alpha( a8( 235.0f, alpha ) ), xdraw::corner_radius{ 8.0f } );
			auto* f = island::font_bold( );
			const auto [ tw, th ] = xdraw::measure_text( label, f );
			const auto total = tw + ( icon ? 18.0f : 0.0f );
			auto x = std::floor( r.x + ( r.w - total ) * 0.5f );
			if ( icon )
			{
				refresh_icon( dl, x + 6.0f, r.y + r.h * 0.5f, 5.0f, xdraw::color{ 255, 255, 255, a8( 240.0f, alpha ) } );
				x += 18.0f;
			}
			dl.text( x, std::floor( r.y + ( r.h - th ) * 0.5f ), label, xdraw::color{ 255, 255, 255, a8( 250.0f, alpha ) }, f );
			return hovered && in.mouse_clicked;
		}

		void draw_results( xdraw::draw_list& dl, const xui::rect& g, float alpha )
		{
			const auto& c = g_cal.result;
			const auto acc = curve_color( );
			auto* fb = island::font_bold( );
			auto* fr = island::font_regular( );

			const xui::rect card{ std::floor( g.x + ( g.w - 420.0f ) * 0.5f ), std::floor( g.y + ( g.h - 300.0f ) * 0.5f ), 420.0f, 300.0f };
			dl.rect_filled( card.x, card.y, card.w, card.h, xdraw::color{ 0, 0, 0, a8( 90.0f, alpha ) }, xdraw::corner_radius{ 16.0f } );
			dl.rect( card.x, card.y, card.w, card.h, tokens::col_text.alpha( a8( 22.0f, alpha ) ), xdraw::corner_radius{ 16.0f }, 1.0f );

			char title[ 64 ]{};
			std::snprintf( title, sizeof( title ), "%d clean moves", c.moves );
			const auto [ tw, th ] = xdraw::measure_text( title, fb );
			dl.text( std::floor( card.x + ( card.w - tw ) * 0.5f ), card.y + 18.0f, title, tokens::col_text.alpha( a8( 250.0f, alpha ) ), fb );

			// curva media ajustada
			plot p{};
			p.r = xui::rect{ card.x + 20.0f, card.y + 46.0f, card.w - 40.0f, 110.0f };
			p.ir = xui::rect{ p.r.x + 14.0f, p.r.y + 12.0f, p.r.w - 28.0f, p.r.h - 24.0f };
			dl.rect_filled( p.r.x, p.r.y, p.r.w, p.r.h, xdraw::color{ 0, 0, 0, a8( 60.0f, alpha ) }, xdraw::corner_radius{ 10.0f } );
			curve_polyline( dl, p, c.curve, acc.alpha( a8( 255.0f, alpha ) ), 2.2f );
			endpoint( dl, p.px( 0.0f ), p.py( 0.0f ), acc );
			endpoint( dl, p.px( 1.0f ), p.py( 1.0f ), acc );

			char v[ 5 ][ 32 ]{};
			const auto dpp = hz::deg_per_px_hint( );
			std::snprintf( v[ 0 ], 32, "%.0f ms", hz::calibrated_ms( c.a_ms, c.b_ms, 10.0f, dpp ) );
			std::snprintf( v[ 1 ], 32, "%+.1f%%", c.land * 100.0f );
			std::snprintf( v[ 2 ], 32, "%.1f%%", c.arc * 100.0f );
			std::snprintf( v[ 3 ], 32, "%.3f\xC2\xB0", c.shake_px * dpp );
			std::snprintf( v[ 4 ], 32, "%.1f", c.jerks );
			static constexpr const char* k_lbl[ 5 ]{ "10 degrees", "Lands at", "Trajectory", "Shake", "Jerks" };
			const auto cw = ( card.w - 40.0f ) / 5.0f;
			for ( int i = 0; i < 5; ++i )
			{
				const auto cx = card.x + 20.0f + cw * ( static_cast< float >( i ) + 0.5f );
				const auto [ vw, vh ] = xdraw::measure_text( v[ i ], fb );
				dl.text( std::floor( cx - vw * 0.5f ), card.y + 172.0f, v[ i ], tokens::col_text.alpha( a8( 245.0f, alpha ) ), fb );
				const auto [ lw, lh ] = xdraw::measure_text( k_lbl[ i ], fr );
				dl.text( std::floor( cx - lw * 0.5f ), card.y + 194.0f, k_lbl[ i ], tokens::col_text_dim.alpha( a8( 150.0f, alpha ) ), fr );
			}

			const xui::rect b_use{ card.x + card.w * 0.5f + 6.0f, card.y + card.h - 52.0f, 150.0f, 30.0f };
			const xui::rect b_again{ card.x + card.w * 0.5f - 156.0f, card.y + card.h - 52.0f, 150.0f, 30.0f };
			const auto again = island::chip( xui::make_id( "##hz_cal_again" ), b_again, "Start over", island::chip_kind::plain, alpha );
			const auto use = accent_pill( xui::make_id( "##hz_cal_use" ), b_use, "Use calibration", alpha, false );

			if ( use )
			{
				auto& groups = settings::g_combat.m_legitbot.groups;
				auto& wg = groups[ static_cast< std::size_t >( std::clamp( g_cal.group, 0, static_cast< int >( groups.size( ) ) - 1 ) ) ];
				hz::store( wg, c );
				wg.hz_use_cal.value = true;
				close_calibration( );
			}
			else if ( again )
			{
				restart( );
			}
		}

	} // namespace

	bool calibration_active( )
	{
		return g_cal.active;
	}

	void open_calibration( int group_idx )
	{
		xui::overlays::close_all( );
		g_cal.active = true;
		g_cal.group = group_idx;
		g_cal.anim = 0.0f;
		restart( );
	}

	void draw_calibration( bool menu_open, float reveal, float ui_scale )
	{
		if ( !g_cal.active )
		{
			return;
		}
		if ( !menu_open )
		{
			close_calibration( );
			return;
		}

		// 1o frame: o clique que abriu (botao Start do popup) nao vale aqui dentro
		const auto first_frame = g_cal.anim <= 0.0f;
		const auto dt = xdraw::delta_time( );
		g_cal.anim = std::min( 1.0f, g_cal.anim + dt / 0.18f );
		const auto alpha = xui::ease::out_cubic( g_cal.anim ) * std::clamp( reveal, 0.0f, 1.0f );
		auto& in = xui::ctx( ).input;
		auto& dl = xdraw::get( xdraw::layer::top );

		// chips do island desenham no draw::current do xui: forca a camada de cima
		struct layer_scope
		{
			layer_scope( ) { xui::draw::push_layer( xdraw::layer::top ); }
			~layer_scope( ) { xui::draw::pop_layer( ); }
		} const layer{};
		struct click_mask
		{
			xui::input_state& in;
			bool saved_click{}, saved_down{}, active{};
			click_mask( xui::input_state& i, bool on ) : in{ i }, saved_click{ i.mouse_clicked }, saved_down{ i.mouse_down }, active{ on }
			{
				if ( on ) { in.mouse_clicked = false; in.mouse_down = false; }
			}
			~click_mask( )
			{
				if ( active ) { in.mouse_clicked = saved_click; in.mouse_down = saved_down; }
			}
		} const mask{ in, first_frame };

		const auto [ vw, vh ] = xdraw::viewport_size( );
		const auto lw = static_cast< float >( vw ) / ui_scale;
		const auto lh = static_cast< float >( vh ) / ui_scale;
		constexpr float W = 700.0f, H = 548.0f;
		const xui::rect win{ std::floor( ( lw - W ) * 0.5f ), std::floor( std::max( 8.0f, ( lh - H ) * 0.5f ) + ( 1.0f - alpha ) * 12.0f ), W, H };
		const xui::rect grid{ win.x + 20.0f, win.y + 84.0f, win.w - 40.0f, win.h - 84.0f - 64.0f };
		g_cal.grid_w = grid.w;
		g_cal.grid_h = grid.h;

		// veu sobre o menu + janela de vidro
		dl.rect_filled( 0.0f, 0.0f, lw, lh, xdraw::color{ 0, 0, 0, a8( 150.0f, alpha ) } );
		glass_panel( dl, win, 22.0f, true );

		auto* fb = island::font_bold( );
		auto* fr = island::font_regular( );
		const auto acc = curve_color( );

		// cabecalho: grupo + progresso, titulo e linha de progresso
		{
			char sub[ 64 ]{};
			std::snprintf( sub, sizeof( sub ), "%s  \xC2\xB7  %d / %d moves", group_name( g_cal.group ), static_cast< int >( g_cal.moves.size( ) ), k_moves );
			const auto [ sw, sh ] = xdraw::measure_text( sub, fr );
			dl.text( std::floor( win.x + ( win.w - sw ) * 0.5f ), win.y + 18.0f, sub, tokens::col_text_dim.alpha( a8( 140.0f, alpha ) ), fr );
			constexpr const char* title = "Humanizer calibration";
			auto* ft = g_fonts.inter_bold[ fonts::size::normal ] ? g_fonts.inter_bold[ fonts::size::normal ] : fb;
			const auto [ tw, th ] = xdraw::measure_text( title, ft );
			dl.text( std::floor( win.x + ( win.w - tw ) * 0.5f ), win.y + 36.0f, title, tokens::col_text.alpha( a8( 250.0f, alpha ) ), ft );
			const auto lx = std::floor( win.x + ( win.w - 300.0f ) * 0.5f );
			const auto ly = win.y + 64.0f;
			dl.rect_filled( lx, ly, 300.0f, 2.0f, tokens::col_text.alpha( a8( 22.0f, alpha ) ), xdraw::corner_radius{ 1.0f } );
			const auto prog = xui::anim::lerp( xui::make_id( "##hz_cal_prog" ), static_cast< float >( g_cal.moves.size( ) ) / static_cast< float >( k_moves ), 12.0f );
			if ( prog > 0.002f )
				dl.rect_filled( lx, ly, 300.0f * prog, 2.0f, acc.alpha( a8( 255.0f, alpha ) ), xdraw::corner_radius{ 1.0f } );
		}

		// fechar
		const xui::rect r_close{ win.x + win.w - 40.0f, win.y + 14.0f, 26.0f, 26.0f };
		{
			const auto hv = xui::anim::lerp( xui::make_id( "##hz_cal_close" ), in.in_rect( r_close ) ? 1.0f : 0.0f, 16.0f );
			if ( hv > 0.01f )
				dl.circle_filled( r_close.x + 13.0f, r_close.y + 13.0f, 13.0f, tokens::col_text.alpha( a8( 26.0f * hv, alpha ) ) );
			const auto col = tokens::col_text.alpha( a8( 150.0f + 100.0f * hv, alpha ) );
			dl.line( r_close.x + 8.5f, r_close.y + 8.5f, r_close.x + 17.5f, r_close.y + 17.5f, col, 1.5f );
			dl.line( r_close.x + 17.5f, r_close.y + 8.5f, r_close.x + 8.5f, r_close.y + 17.5f, col, 1.5f );
		}

		// grade
		dl.rect_filled( grid.x, grid.y, grid.w, grid.h, xdraw::color{ 0, 0, 0, a8( 70.0f, alpha ) }, xdraw::corner_radius{ 14.0f } );
		dl.rect( grid.x, grid.y, grid.w, grid.h, tokens::col_text.alpha( a8( 14.0f, alpha ) ), xdraw::corner_radius{ 14.0f }, 1.0f );
		for ( int i = 1; i < 10; ++i )
		{
			const auto x = std::floor( grid.x + grid.w * static_cast< float >( i ) / 10.0f ) + 0.5f;
			dl.line( x, grid.y + 1.0f, x, grid.y + grid.h - 1.0f, tokens::col_text.alpha( a8( i == 5 ? 16.0f : 9.0f, alpha ) ), 1.0f );
		}
		for ( int j = 1; j < 6; ++j )
		{
			const auto y = std::floor( grid.y + grid.h * static_cast< float >( j ) / 6.0f ) + 0.5f;
			dl.line( grid.x + 1.0f, y, grid.x + grid.w - 1.0f, y, tokens::col_text.alpha( a8( j == 3 ? 16.0f : 9.0f, alpha ) ), 1.0f );
		}

		// rodape
		const auto foot_y = win.y + win.h - 46.0f;
		{
			const auto ty = foot_y + 7.0f;
			sparkle_icon( dl, win.x + 30.0f, ty + 7.0f, 5.5f, acc.alpha( a8( 230.0f, alpha ) ) );
			constexpr const char* hint = "Click each point as it appears, the way you flick";
			const auto [ hw, hh ] = xdraw::measure_text( hint, fr );
			dl.text( win.x + 42.0f, std::floor( ty + ( 14.0f - hh ) * 0.5f ), hint, tokens::col_text_dim.alpha( a8( 170.0f, alpha ) ), fr );
			const auto kx = win.x + 42.0f + hw + 22.0f;
			keyboard_icon( dl, kx, ty + 2.5f, tokens::col_text_dim.alpha( a8( 170.0f, alpha ) ) );
			dl.text( kx + 19.0f, std::floor( ty + ( 14.0f - hh ) * 0.5f ), "Esc stops", tokens::col_text_dim.alpha( a8( 170.0f, alpha ) ), fr );
		}
		const xui::rect r_again{ win.x + win.w - 20.0f - 126.0f, foot_y, 126.0f, 28.0f };
		const auto again = accent_pill( xui::make_id( "##hz_cal_restart" ), r_again, "Start over", alpha, true );

		// teclado / botoes fixos
		auto escape = false;
		for ( const auto vk : in.key_presses( ) )
		{
			if ( vk == VK_ESCAPE ) escape = true;
		}
		if ( escape || ( in.mouse_clicked && in.in_rect( r_close ) ) )
		{
			close_calibration( );
			return;
		}
		if ( again )
		{
			restart( );
		}

		const auto mx = in.mouse_x - grid.x;
		const auto my = in.mouse_y - grid.y;
		const auto in_grid = in.in_rect( grid );
		const auto now = clock::now( );

		dl.push_clip( grid.x, grid.y, grid.w, grid.h );

		switch ( g_cal.st )
		{
		case stage::intro:
		{
			g_cal.ax = std::floor( grid.w * 0.5f );
			g_cal.ay = std::floor( grid.h * 0.5f );
			const auto pulse = 0.5f + 0.5f * std::sin( now_s( ) * 4.0f );
			dl.circle( grid.x + g_cal.ax, grid.y + g_cal.ay, 11.0f + pulse * 2.0f, acc.alpha( a8( 90.0f * ( 1.0f - pulse ) + 40.0f, alpha ) ), 1.2f );
			dl.circle( grid.x + g_cal.ax, grid.y + g_cal.ay, 9.0f, tokens::col_text.alpha( a8( 170.0f, alpha ) ), 1.5f );
			constexpr const char* msg = "Rest the cursor on the ring and click it to start";
			const auto [ w, h ] = xdraw::measure_text( msg, fr );
			dl.text( std::floor( grid.x + ( grid.w - w ) * 0.5f ), grid.y + g_cal.ay + 24.0f, msg, tokens::col_text_dim.alpha( a8( 170.0f, alpha ) ), fr );
			const auto dx = mx - g_cal.ax, dy = my - g_cal.ay;
			if ( in.mouse_clicked && in_grid && dx * dx + dy * dy <= 18.0f * 18.0f )
			{
				schedule_next( );
			}
			break;
		}
		case stage::wait:
		case stage::live:
		{
			// anel do ponto de partida
			dl.circle( grid.x + g_cal.ax, grid.y + g_cal.ay, 9.0f, tokens::col_text.alpha( a8( 110.0f, alpha ) ), 1.4f );

			if ( g_cal.st == stage::wait && now >= g_cal.next_at )
			{
				g_cal.st = stage::live;
				g_cal.appear_at = now;
				g_cal.pop = 0.0f;
				g_cal.cur = {};
				g_cal.cur.sx = in.mouse_x * ui_scale;
				g_cal.cur.sy = in.mouse_y * ui_scale;
				g_cal.cur.tx = ( grid.x + g_cal.tx ) * ui_scale;
				g_cal.cur.ty = ( grid.y + g_cal.ty ) * ui_scale;
				g_cal.cur.samples.reserve( 512 );
			}

			if ( g_cal.st == stage::live )
			{
				const auto t = std::chrono::duration<float>( now - g_cal.appear_at ).count( );
				if ( g_cal.cur.samples.size( ) < 4096 )
					g_cal.cur.samples.push_back( hz::sample{ t, in.mouse_x * ui_scale, in.mouse_y * ui_scale } );

				g_cal.pop = std::min( 1.0f, g_cal.pop + dt / 0.12f );
				const auto s = 0.4f + 0.6f * xui::ease::out_cubic( g_cal.pop );
				const auto cx = grid.x + g_cal.tx, cy = grid.y + g_cal.ty;
				dl.circle_filled( cx, cy, 15.0f * s, acc.alpha( a8( 46.0f, alpha ) ) );
				dl.circle_filled( cx, cy, 8.0f * s, acc.alpha( a8( 255.0f, alpha ) ) );
				dl.circle_filled( cx, cy, 2.2f * s, xdraw::color{ 255, 255, 255, a8( 230.0f, alpha ) } );

				if ( in.mouse_clicked && in_grid )
				{
					const auto dx = mx - g_cal.tx, dy = my - g_cal.ty;
					if ( dx * dx + dy * dy <= 22.0f * 22.0f )
					{
						g_cal.cur.click_t = t;
						g_cal.moves.push_back( std::move( g_cal.cur ) );
						g_cal.cur = {};
						g_cal.ax = g_cal.tx;
						g_cal.ay = g_cal.ty;
						if ( static_cast< int >( g_cal.moves.size( ) ) >= k_moves )
						{
							g_cal.st = hz::analyze( g_cal.moves, g_cal.result ) ? stage::done : stage::failed;
						}
						else
						{
							schedule_next( );
						}
					}
					else
					{
						g_cal.miss = 1.0f;
						g_cal.miss_x = mx;
						g_cal.miss_y = my;
					}
				}
			}

			if ( g_cal.miss > 0.0f )
			{
				g_cal.miss = std::max( 0.0f, g_cal.miss - dt / 0.35f );
				dl.circle( grid.x + g_cal.miss_x, grid.y + g_cal.miss_y, 6.0f + ( 1.0f - g_cal.miss ) * 10.0f,
					xdraw::color{ 233, 120, 140, a8( 200.0f * g_cal.miss, alpha ) }, 1.4f );
			}
			break;
		}
		case stage::done:
			draw_results( dl, grid, alpha );
			break;
		case stage::failed:
		{
			constexpr const char* l1 = "Not enough clean flicks";
			constexpr const char* l2 = "Move straight to each point and click it once you land";
			const auto [ w1, h1 ] = xdraw::measure_text( l1, fb );
			const auto [ w2, h2 ] = xdraw::measure_text( l2, fr );
			dl.text( std::floor( grid.x + ( grid.w - w1 ) * 0.5f ), std::floor( grid.y + grid.h * 0.5f - 22.0f ), l1, tokens::col_text.alpha( a8( 245.0f, alpha ) ), fb );
			dl.text( std::floor( grid.x + ( grid.w - w2 ) * 0.5f ), std::floor( grid.y + grid.h * 0.5f + 2.0f ), l2, tokens::col_text_dim.alpha( a8( 160.0f, alpha ) ), fr );
			break;
		}
		}

		dl.pop_clip( );
	}

	// ---- popup ----

	void draw_popup( wgroup& wg, int group_idx )
	{
		auto* win = xui::layout::current_window( );
		if ( !win )
		{
			return;
		}

		const auto crawl = xui::search::crawling( );
		if ( crawl )
		{
			// busca: indexa os controles das quatro abas
			curve_controls( wg );
			trajectory_controls( wg );
			noise_controls( wg );
			xui::checkbox( "use calibration##hz", wg.hz_use_cal );
			return;
		}

		// titulo "Humanizer" (do xui) + grupo apagado ao lado, como "Humanizer General"
		if ( auto* ov = dynamic_cast< xui::popup_overlay* >( xui::overlays::find( win->group_id ) ) )
		{
			const auto& s = xui::ctx( ).style;
			const auto pop = ov->get_popup( );
			const auto alpha = xui::ease::out_cubic( ov->open_anim( ) );
			const auto [ tw, th ] = xdraw::measure_text( "Humanizer", s.title_font );
			auto* f = island::font_regular( );
			const auto name = group_name( group_idx );
			const auto [ gw, gh ] = xdraw::measure_text( name, f );
			auto& top = xdraw::get( xdraw::layer::top );
			top.push_clip_absolute( pop.x, pop.y, pop.w, pop.h );
			top.text( std::floor( pop.x + s.window_pad_x + 2.0f + tw + 7.0f ), std::floor( pop.y + 10.0f + ( 16.0f - gh ) * 0.5f ),
				name, tokens::col_text_dim.alpha( a8( 150.0f, alpha ) ), f );
			top.pop_clip( );
		}

		static int s_tab{};
		static constexpr const char* k_tabs[ ]{ "curve", "trajectory", "noise", "calibration" };
		xui::segmented( "##hz_tabs", s_tab, k_tabs, 4, 26.0f );

		const auto w = xui::layout::avail( ).first;
		const auto pr = hz::resolve( wg, wg.smooth.value, hz::deg_per_px_hint( ), 1.0f );
		const auto cal_on = wg.hz_use_cal.value && wg.hz_cal_moves.value > 0;

		switch ( s_tab )
		{
		case 0:
			curve_graph( wg, w, 136.0f );
			if ( cal_on ) xui::text( "calibration overrides the curve", tokens::col_text_dim.alpha( 140 ) );
			curve_controls( wg );
			break;
		case 1:
			trajectory_graph( pr, w, 118.0f );
			if ( cal_on ) xui::text( "calibration overrides arc and landing", tokens::col_text_dim.alpha( 140 ) );
			trajectory_controls( wg );
			break;
		case 2:
			noise_graph( pr, w, 108.0f );
			if ( cal_on ) xui::text( "calibration overrides shake and jerks", tokens::col_text_dim.alpha( 140 ) );
			noise_controls( wg );
			break;
		default:
		{
			calibration_graph( wg, w, 92.0f );

			// "Calibrate  point to point  [Start]"
			{
				auto& dl = xui::draw::current( );
				const auto row = xui::layout::item( w, 22.0f );
				const auto [ lw, lh ] = xdraw::measure_text( "Calibrate" );
				dl.text( row.x + 2.0f, std::floor( row.y + ( row.h - lh ) * 0.5f ), "Calibrate", tokens::col_text.alpha( 240 ) );
				auto* f = island::font_regular( );
				const auto [ sw, sh ] = xdraw::measure_text( "point to point", f );
				dl.text( row.x + 2.0f + lw + 8.0f, std::floor( row.y + ( row.h - sh ) * 0.5f ), "point to point", tokens::col_text_dim.alpha( 130 ), f );
				const xui::rect b{ row.x + row.w - 60.0f, row.y, 58.0f, 22.0f };
				if ( island::chip( xui::make_id( "##hz_cal_start" ), b, wg.hz_cal_moves.value > 0 ? "Redo" : "Start" ) )
				{
					open_calibration( group_idx );
				}
			}

			xui::checkbox( "use calibration##hz", wg.hz_use_cal );

			const auto has = wg.hz_cal_moves.value > 0;
			const auto dpp = hz::deg_per_px_hint( );
			char v[ 5 ][ 32 ]{};
			if ( has )
			{
				std::snprintf( v[ 0 ], 32, "%.0f ms", hz::calibrated_ms( wg.hz_cal_a.value, wg.hz_cal_b.value, 10.0f, dpp ) );
				std::snprintf( v[ 1 ], 32, "%+.1f%%  \xC2\xB1%.1f", wg.hz_cal_land.value * 100.0f, wg.hz_cal_land_sd.value * 100.0f );
				std::snprintf( v[ 2 ], 32, "%.1f%% arc", wg.hz_cal_arc.value * 100.0f );
				std::snprintf( v[ 3 ], 32, "%.3f\xC2\xB0", wg.hz_cal_shake.value * dpp );
				std::snprintf( v[ 4 ], 32, "%.1f / flick", wg.hz_cal_jerks.value );
			}
			else
			{
				for ( auto& s : v ) std::snprintf( s, 32, "-" );
			}
			stat_row( w, "10 degrees", v[ 0 ], true );
			stat_row( w, "Lands at", v[ 1 ], false );
			stat_row( w, "Trajectory", v[ 2 ], false );
			stat_row( w, "Shake", v[ 3 ], false );
			stat_row( w, "Jerks", v[ 4 ], false );
			break;
		}
		}
	}

} // namespace rendering::humanizer_ui
