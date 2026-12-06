// Humanizer (2026-11-10): bezier, passo do aim (converge, overshoot, alvo
// andando) e analise da calibracao com 24 flicks sinteticos de parametros
// conhecidos. Rodar: tests\run_humanizer_tests.bat
#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/combat/humanize/humanizer.hpp>
#include <cstdio>

namespace hz = features::combat::humanize::humanizer;

static int g_fail = 0;
#define CHECK( cond, ... ) do { if ( !( cond ) ) { ++g_fail; std::printf( "FAIL %s:%d  ", __FILE__, __LINE__ ); std::printf( __VA_ARGS__ ); std::printf( "\n" ); } } while ( 0 )

static float mj( float t )
{
	t = std::clamp( t, 0.0f, 1.0f );
	return t * t * t * ( 10.0f - 15.0f * t + 6.0f * t * t );
}

static void test_bezier( )
{
	const auto& lin = hz::k_presets[ 2 ].curve;
	for ( int i = 0; i <= 10; ++i )
	{
		const auto t = static_cast< float >( i ) / 10.0f;
		CHECK( std::fabs( hz::bezier_eval( lin, t ) - t ) < 0.01f, "linear t=%.1f -> %.3f", t, hz::bezier_eval( lin, t ) );
	}
	for ( int k = 0; k < hz::k_preset_count; ++k )
	{
		const auto& b = hz::k_presets[ k ].curve;
		CHECK( hz::bezier_eval( b, 0.0f ) == 0.0f && hz::bezier_eval( b, 1.0f ) == 1.0f, "preset %d endpoints", k );
		auto prev = 0.0f;
		for ( int i = 1; i <= 50; ++i )
		{
			const auto v = hz::bezier_eval( b, static_cast< float >( i ) / 50.0f );
			CHECK( v >= prev - 1e-4f, "preset %d nao monotono em %d", k, i );
			prev = v;
		}
	}
	// natural: rapido no comeco (mais da metade do caminho na 1a terca parte)
	CHECK( hz::bezier_eval( hz::k_presets[ 1 ].curve, 0.33f ) > 0.5f, "natural lento demais" );
}

static hz::params base_params( )
{
	auto& g = settings::g_combat.m_legitbot.groups[ 0 ];
	g.humanizer.value = true;
	g.hz_use_cal.value = false;
	return hz::resolve( g, 20, 0.022f, 1.0f );
}

static void test_step_static( )
{
	auto p = base_params( );
	p.shake_deg = 0.0f;
	p.jerks_per_s = 0.0f;
	p.land_sd = 0.0f;
	p.arc_sd = 0.0f;
	p.speed_sd = 0.0f;
	p.land = 0.05f;

	hz::state st{};
	float vp = 0.0f, vy = 0.0f;
	const float tp = 3.0f, ty = 12.0f; // ~12,4 graus
	const auto dist0 = std::sqrt( tp * tp + ty * ty );
	const auto dur = hz::move_duration( p, dist0 );
	auto max_proj = 0.0f;
	auto settled_at = -1.0f;
	auto max_lat = 0.0f;
	for ( int i = 0; i < 64 * 3; ++i )
	{
		const auto o = hz::step( st, p, vp, vy, tp, ty, 1.0f / 64.0f );
		vp = o.pitch;
		vy = o.yaw;
		const auto proj = ( vp * tp + vy * ty ) / dist0;
		const auto lat = std::fabs( -vp * ty / dist0 + vy * tp / dist0 );
		max_proj = std::max( max_proj, proj );
		max_lat = std::max( max_lat, lat );
		const auto err = std::sqrt( ( tp - vp ) * ( tp - vp ) + ( ty - vy ) * ( ty - vy ) );
		if ( settled_at < 0.0f && err < 0.1f && i > 4 ) settled_at = static_cast< float >( i ) / 64.0f;
	}
	const auto err = std::sqrt( ( tp - vp ) * ( tp - vp ) + ( ty - vy ) * ( ty - vy ) );
	CHECK( err < 0.05f, "nao convergiu: erro %.3f", err );
	CHECK( max_proj > dist0 * 1.03f && max_proj < dist0 * 1.08f, "overshoot %.3f (esperado ~%.3f)", max_proj, dist0 * 1.05f );
	CHECK( max_lat > dist0 * 0.03f, "sem arco: %.3f", max_lat );
	CHECK( settled_at > dur * 0.8f && settled_at < dur + 0.6f, "assentou em %.3f s (movimento %.3f s)", settled_at, dur );
	std::printf( "step: dist %.2f dur %.3f s, overshoot %.2f%%, arco %.2f%%, assentou %.3f s\n", dist0, dur, ( max_proj / dist0 - 1.0f ) * 100.0f, max_lat / dist0 * 100.0f, settled_at );
}

static void test_step_moving( )
{
	auto p = base_params( );
	hz::state st{};
	float vp = 0.0f, vy = 0.0f;
	float ty = 8.0f;
	auto worst = 0.0f;
	for ( int i = 0; i < 64 * 4; ++i )
	{
		ty += 25.0f / 64.0f; // strafe a 25 graus/s
		const auto o = hz::step( st, p, vp, vy, 0.0f, ty, 1.0f / 64.0f );
		vp = o.pitch;
		vy = o.yaw;
		CHECK( std::isfinite( vp ) && std::isfinite( vy ), "nan" );
		if ( i > 64 * 2 ) worst = std::max( worst, std::fabs( ty - vy ) );
	}
	CHECK( worst < 1.2f, "tracking perdeu o alvo: %.3f graus", worst );
	std::printf( "tracking 25 deg/s: pior atraso %.3f graus\n", worst );
}

// flick sintetico: min-jerk ate D*(1+land) com arco, correcao, parada com tremor
static hz::move_rec synth( float sx, float sy, float tx, float ty, float a_ms, float b_ms, float land, float arc, std::uint32_t& rng, float fps = 144.0f, float poll_hz = 0.0f )
{
	auto r01 = [ & ]( ) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return static_cast< float >( rng >> 8 ) / 16777216.0f; };
	hz::move_rec m{};
	m.sx = sx; m.sy = sy; m.tx = tx; m.ty = ty;
	const auto dx = tx - sx, dy = ty - sy;
	const auto d = std::sqrt( dx * dx + dy * dy );
	const auto ux = dx / d, uy = dy / d;
	const auto T = ( a_ms + b_ms * std::log2( 1.0f + d / 32.0f ) ) / 1000.0f;
	const auto rt = 0.18f;
	const auto tc = 0.11f;
	const auto dwell = 0.15f;
	const auto dt = 1.0f / fps;
	const auto side = r01( ) < 0.5f ? -1.0f : 1.0f;
	float held_x = sx, held_y = sy, held_until = -1.0f;
	for ( float tf = 0.0f; tf < rt + T + tc + dwell; tf += dt )
	{
		// mouse com polling: a posicao so muda a cada 1/poll_hz (frames no meio repetem)
		const auto t = poll_hz > 0.0f ? std::floor( tf * poll_hz ) / poll_hz : tf;
		if ( poll_hz > 0.0f && t <= held_until )
		{
			m.samples.push_back( hz::sample{ tf, held_x, held_y } );
			m.click_t = tf;
			continue;
		}
		held_until = t;
		float px = sx, py = sy;
		if ( t >= rt )
		{
			const auto tau = std::min( ( t - rt ) / T, 1.0f );
			const auto prog = d * ( 1.0f + land ) * mj( tau );
			const auto lat = side * arc * d * 4.0f * tau * ( 1.0f - tau );
			px = sx + ux * prog - uy * lat;
			py = sy + uy * prog + ux * lat;
			if ( t > rt + T )
			{
				const auto c = mj( ( t - rt - T ) / tc );
				px -= ux * d * land * c;
				py -= uy * d * land * c;
			}
			if ( t > rt + T + tc )
			{
				px += ( r01( ) - 0.5f ) * 1.6f;
				py += ( r01( ) - 0.5f ) * 1.6f;
			}
		}
		held_x = std::round( px );
		held_y = std::round( py );
		m.samples.push_back( hz::sample{ tf, held_x, held_y } );
		m.click_t = tf;
	}
	return m;
}

static void test_analyze( float fps, float poll_hz )
{
	std::printf( "-- analyze com %.0f fps, mouse %s\n", fps, poll_hz > 0.0f ? "125 Hz" : "continuo" );
	std::uint32_t rng = 1234567u;
	std::vector<hz::move_rec> moves{};
	float x = 500.0f, y = 300.0f;
	for ( int i = 0; i < 24; ++i )
	{
		const auto d = 70.0f + 360.0f * ( static_cast< float >( ( i * 7 ) % 24 ) + 0.5f ) / 24.0f;
		const auto a = static_cast< float >( i ) * 2.39996f;
		auto tx = x + std::cos( a ) * d, ty = y + std::sin( a ) * d;
		tx = std::clamp( tx, 30.0f, 1000.0f );
		ty = std::clamp( ty, 30.0f, 600.0f );
		moves.push_back( synth( x, y, tx, ty, 90.0f, 70.0f, 0.05f, 0.06f, rng, fps, poll_hz ) );
		x = tx; y = ty;
	}
	hz::calibration c{};
	const auto ok = hz::analyze( moves, c );
	CHECK( ok, "analyze falhou" );
	std::printf( "analyze: moves %d  a %.1f b %.1f  land %.3f+-%.3f  arc %.3f+-%.3f  shake %.2f px  jerks %.2f  speed_sd %.3f  curve %.2f %.2f %.2f %.2f\n",
		c.moves, c.a_ms, c.b_ms, c.land, c.land_sd, c.arc, c.arc_sd, c.shake_px, c.jerks, c.speed_sd, c.curve.x1, c.curve.y1, c.curve.x2, c.curve.y2 );
	CHECK( c.moves >= 20, "poucos movimentos aproveitados: %d", c.moves );
	// a janela medida corta as caudas do min-jerk (~85% do tempo total)
	const auto t200 = c.a_ms + c.b_ms * std::log2( 1.0f + 200.0f / 32.0f );
	const auto true200 = 90.0f + 70.0f * std::log2( 1.0f + 200.0f / 32.0f );
	CHECK( t200 > true200 * 0.7f && t200 < true200 * 1.05f, "tempo de 200px %.1f ms (real %.1f)", t200, true200 );
	CHECK( c.b_ms > 35.0f, "inclinacao de Fitts %.1f", c.b_ms );
	CHECK( c.land > 0.03f && c.land < 0.065f, "land %.3f", c.land );
	CHECK( c.arc > 0.04f && c.arc < 0.08f, "arc %.3f", c.arc );
	CHECK( c.jerks < 1.5f, "jerks %.2f", c.jerks );
	CHECK( c.shake_px > 0.1f && c.shake_px < 2.0f, "shake %.2f", c.shake_px );
	// curva media ~ min-jerk recortado (simetrico): meio ~ 0,5
	CHECK( std::fabs( hz::bezier_eval( c.curve, 0.5f ) - 0.5f ) < 0.08f, "curva no meio %.3f", hz::bezier_eval( c.curve, 0.5f ) );

	// store + resolve calibrado
	auto& g = settings::g_combat.m_legitbot.groups[ 0 ];
	hz::store( g, c );
	g.hz_use_cal.value = true;
	const auto p = hz::resolve( g, 60, 0.022f, 1.0f );
	CHECK( p.calibrated, "resolve nao usou a calibracao" );
	const auto d10 = hz::move_duration( p, 10.0f );
	std::printf( "calibrado: 10 graus = %.0f ms (sens 1)\n", d10 * 1000.0f );
	CHECK( d10 > 0.1f && d10 < 1.0f, "10 graus calibrado = %.3f s", d10 );

	// poucos movimentos -> falha limpa
	std::vector<hz::move_rec> few( moves.begin( ), moves.begin( ) + 5 );
	hz::calibration c2{};
	CHECK( !hz::analyze( few, c2 ), "analyze com 5 movimentos deveria falhar" );
}

int main( )
{
	test_bezier( );
	test_step_static( );
	test_step_moving( );
	test_analyze( 144.0f, 0.0f );
	test_analyze( 300.0f, 125.0f );
	test_analyze( 60.0f, 0.0f );
	if ( g_fail )
	{
		std::printf( "%d falha(s)\n", g_fail );
		return 1;
	}
	std::printf( "humanizer: todos ok\n" );
	return 0;
}
