// Teste standalone da logica pura de core/features/esp/player_flags.hpp.
// xdraw vem do stub em tests/stubs/player_flags (draw_list grava as chamadas).
// Build/run: tests\run_player_flags_tests.bat
#include <core/features/esp/player_flags.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace pf = features::esp::player_flags;
using call_t = xdraw::draw_call::type;

static int g_case_failures{};
static int g_total_failures{};

#define CHECK( cond )                                                                         \
	do                                                                                        \
	{                                                                                         \
		if ( !( cond ) )                                                                      \
		{                                                                                     \
			std::printf( "    FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond );               \
			++g_case_failures;                                                                \
		}                                                                                     \
	} while ( 0 )

#define CHECKF( cond, fmt, ... )                                                              \
	do                                                                                        \
	{                                                                                         \
		if ( !( cond ) )                                                                      \
		{                                                                                     \
			std::printf( "    FAIL %s:%d: %s -- " fmt "\n", __FILE__, __LINE__, #cond, __VA_ARGS__ ); \
			++g_case_failures;                                                                \
		}                                                                                     \
	} while ( 0 )

template <class F>
static void run_case( const char* name, F&& fn )
{
	g_case_failures = 0;
	fn( );
	std::printf( "[%s] %s\n", g_case_failures ? "FAIL" : "PASS", name );
	g_total_failures += g_case_failures;
}

static constexpr float k_dt{ 1.0f / 144.0f };
static constexpr float k_line_h{ xdraw::k_stub_line_h };

static pf::entry make( int id, bool active, std::string text, xdraw::color col = { 255, 255, 255, 255 }, pf::kind type = pf::kind::plain, float value = 0.0f )
{
	return pf::entry{ id, active, std::move( text ), col, type, value };
}

static void step1( pf::state& s, const pf::entry& e, float dt )
{
	pf::step( s, std::span<const pf::entry>( &e, 1 ), dt );
}

static bool state_is_default( const pf::state& s )
{
	for ( int i = 0; i < pf::k_max; ++i )
	{
		if ( s.presence[ i ] != 0.0f || s.since[ i ] != 0.0f || !s.last_text[ i ].empty( ) || s.last_value[ i ] != 0.0f )
			return false;
		if ( !( s.last_color[ i ] == xdraw::color{} ) )
			return false;
	}
	return s.ping_shown == -1.0f;
}

static std::vector<xdraw::draw_call> texts( const xdraw::draw_list& dl )
{
	std::vector<xdraw::draw_call> out;
	for ( const auto& c : dl.calls )
		if ( c.kind == call_t::text )
			out.push_back( c );
	return out;
}

static bool ends_with( const std::string& s, const char* suf )
{
	const auto n = std::strlen( suf );
	return s.size( ) >= n && s.compare( s.size( ) - n, n, suf ) == 0;
}

int main( )
{
	// 1. Fade in / fade out / clamp de dt.
	run_case( "1 step: fade in monotonic, fade out to exactly 0, dt clamp", [ ] {
		pf::state s;
		const auto on = make( 3, true, "zoom" );
		const auto off = make( 3, false, "zoom" );

		float prev = s.presence[ 3 ];
		CHECK( prev == 0.0f );
		float t = 0.0f;
		float t_reach = -1.0f;
		bool mono = true;
		for ( int k = 0; k < 144; ++k )
		{
			step1( s, on, k_dt );
			t += k_dt;
			const auto p = s.presence[ 3 ];
			if ( p < prev ) mono = false;
			if ( p < 0.0f || p > 1.0f ) mono = false;
			if ( t_reach < 0.0f && p > 0.99f ) t_reach = t;
			prev = p;
		}
		CHECK( mono );
		CHECKF( t_reach > 0.0f && t_reach <= 0.5f, "reached >0.99 at t=%.4f", t_reach );
		CHECK( s.presence[ 3 ] == 1.0f );	// snap > 0.998

		// Fade out: monotonic decrescente, termina em exatamente 0.
		prev = s.presence[ 3 ];
		bool mono_out = true;
		for ( int k = 0; k < 288; ++k )
		{
			step1( s, off, k_dt );
			if ( s.presence[ 3 ] > prev ) mono_out = false;
			prev = s.presence[ 3 ];
		}
		CHECK( mono_out );
		CHECKF( s.presence[ 3 ] == 0.0f, "presence after 2 s fade out = %g", s.presence[ 3 ] );

		// Clamp: 5 s == 0.1 s.
		pf::state a, b;
		step1( a, on, 5.0f );
		step1( b, on, 0.1f );
		CHECKF( a.presence[ 3 ] == b.presence[ 3 ], "dt=5 -> %g, dt=0.1 -> %g", a.presence[ 3 ], b.presence[ 3 ] );
		CHECKF( a.presence[ 3 ] < 0.9f && a.presence[ 3 ] > 0.0f, "single clamped step should not finish fade: %g", a.presence[ 3 ] );
		CHECK( a.since[ 3 ] == b.since[ 3 ] );
		CHECK( std::fabs( a.since[ 3 ] - 0.1f ) < 1e-6f );

		// dt negativo vira 0: nada anda.
		pf::state c;
		step1( c, on, -1.0f );
		CHECK( c.presence[ 3 ] == 0.0f );
		CHECK( c.since[ 3 ] == 0.0f );
	} );

	// 2. last_text/last_color mantem o ultimo valor ACESO durante o fade out.
	run_case( "2 fade out keeps last ACTIVE text/color/value", [ ] {
		pf::state s;
		const xdraw::color red{ 200, 10, 10, 255 };
		const xdraw::color blue{ 10, 10, 200, 255 };
		for ( int k = 0; k < 100; ++k )
			step1( s, make( 5, true, "hostage", red, pf::kind::hostage, 0.0f ), k_dt );
		CHECK( s.last_text[ 5 ] == "hostage" );
		CHECK( s.last_color[ 5 ] == red );

		// Saida em 2 fases: o texto apaga na 1a metade (presenca 1 -> 0.5). 8 passos
		// de 1/144 s = ~0.056 s -> presenca ~0.79, texto ainda visivel.
		bool kept = true;
		for ( int k = 0; k < 8; ++k )
		{
			step1( s, make( 5, false, "OFF-TEXT", blue, pf::kind::hostage, 1.0f ), k_dt );
			if ( s.last_text[ 5 ] != "hostage" || !( s.last_color[ 5 ] == red ) || s.last_value[ 5 ] != 0.0f )
				kept = false;
		}
		CHECK( kept );
		CHECK( s.presence[ 5 ] > 0.0f && s.presence[ 5 ] < 1.0f );	// ainda no meio do fade

		// E o draw do fade out usa o texto/cor acesos.
		xdraw::draw_list dl;
		const auto e = make( 5, false, "OFF-TEXT", blue, pf::kind::plain );
		pf::draw( dl, 0.0f, 0.0f, std::span<const pf::entry>( &e, 1 ), s, 0.0f );
		const auto t = texts( dl );
		CHECK( t.size( ) == 1 );
		if ( !t.empty( ) )
		{
			CHECKF( t[ 0 ].text == "hostage", "drawn '%s'", t[ 0 ].text.c_str( ) );
			CHECK( t[ 0 ].col.r == red.r && t[ 0 ].col.g == red.g && t[ 0 ].col.b == red.b );
			CHECK( t[ 0 ].col.a < 255 );	// fade no alpha
		}
	} );

	// 3. since[] acumula aceso e zera apagado.
	run_case( "3 since[] accumulates while active, resets when inactive", [ ] {
		pf::state s;
		for ( int k = 0; k < 72; ++k )
			step1( s, make( 0, true, "x" ), k_dt );
		CHECKF( std::fabs( s.since[ 0 ] - 72 * k_dt ) < 1e-4f, "since=%g", s.since[ 0 ] );
		// Um frame apagado (flag piscando) NAO zera: senao o flash refaz toda hora.
		step1( s, make( 0, false, "x" ), k_dt );
		CHECK( s.since[ 0 ] > 0.0f );
		// So zera depois que o texto apagou (presenca < 0.5).
		for ( int k = 0; k < 144 && s.presence[ 0 ] >= 0.5f; ++k )
			step1( s, make( 0, false, "x" ), k_dt );
		step1( s, make( 0, false, "x" ), k_dt );
		CHECK( s.since[ 0 ] == 0.0f );
		step1( s, make( 0, true, "x" ), k_dt );
		CHECK( std::fabs( s.since[ 0 ] - k_dt ) < 1e-6f );
		// Clamp tambem vale pro since.
		step1( s, make( 0, true, "x" ), 3.0f );
		CHECK( std::fabs( s.since[ 0 ] - ( k_dt + 0.1f ) ) < 1e-6f );
	} );

	// 3b. Sem sobreposicao: texto so aparece com a linha toda aberta e, na saida,
	// some antes da linha comecar a fechar.
	run_case( "3b two-phase: text only visible while the row is fully open", [ ] {
		pf::state s;
		bool ok = true;
		for ( int k = 0; k < 144; ++k )
		{
			step1( s, make( 0, k < 72, "x" ), k_dt );
			const auto h = pf::row_height( s, 0, 10.0f );
			if ( pf::opacity( s, 0 ) > 0.0f && h < 10.0f - 1e-4f )
				ok = false;
		}
		CHECK( ok );
		CHECK( s.presence[ 0 ] == 0.0f );
	} );

	// 4. ping_shown: snap no primeiro uso e quando apagado; tween quando aceso.
	run_case( "4 ping_shown snap/tween", [ ] {
		pf::state s;
		CHECK( s.ping_shown == -1.0f );
		step1( s, make( 9, true, "", {}, pf::kind::ping, 30.0f ), k_dt );
		CHECKF( s.ping_shown == 30.0f, "first use should snap, got %g", s.ping_shown );

		step1( s, make( 9, true, "", {}, pf::kind::ping, 80.0f ), k_dt );
		CHECKF( s.ping_shown > 30.0f && s.ping_shown < 80.0f, "tween after one step = %g", s.ping_shown );
		const auto after1 = s.ping_shown;
		step1( s, make( 9, true, "", {}, pf::kind::ping, 80.0f ), k_dt );
		CHECK( s.ping_shown > after1 && s.ping_shown < 80.0f );

		// Converge.
		for ( int k = 0; k < 400; ++k )
			step1( s, make( 9, true, "", {}, pf::kind::ping, 80.0f ), k_dt );
		CHECK( std::fabs( s.ping_shown - 80.0f ) < 0.01f );

		// Apagado: snap.
		step1( s, make( 9, false, "", {}, pf::kind::ping, 140.0f ), k_dt );
		CHECK( s.ping_shown == 140.0f );

		// Tipo nao-ping nao mexe no ping_shown.
		step1( s, make( 2, true, "x", {}, pf::kind::plain, 999.0f ), k_dt );
		CHECK( s.ping_shown == 140.0f );
	} );

	// 5. row_height e ids fora do intervalo.
	run_case( "5 row_height range/monotonic + out-of-range ids ignored", [ ] {
		pf::state s;
		CHECK( pf::row_height( s, 4, k_line_h ) == 0.0f );

		float prev = 0.0f;
		bool mono = true, in_range = true;
		for ( int k = 0; k < 144; ++k )
		{
			step1( s, make( 4, true, "x" ), k_dt );
			const auto h = pf::row_height( s, 4, k_line_h );
			if ( h < prev ) mono = false;
			if ( h < 0.0f || h > k_line_h ) in_range = false;
			prev = h;
		}
		CHECK( mono && in_range );
		CHECK( pf::row_height( s, 4, k_line_h ) == k_line_h );

		prev = k_line_h;
		bool mono_out = true;
		for ( int k = 0; k < 288; ++k )
		{
			step1( s, make( 4, false, "x" ), k_dt );
			const auto h = pf::row_height( s, 4, k_line_h );
			if ( h > prev || h < 0.0f ) mono_out = false;
			prev = h;
		}
		CHECK( mono_out );
		CHECK( pf::row_height( s, 4, k_line_h ) == 0.0f );

		// ids invalidos
		pf::state full;
		full.presence.fill( 1.0f );
		CHECK( pf::row_height( full, -1, k_line_h ) == 0.0f );
		CHECK( pf::row_height( full, pf::k_max, k_line_h ) == 0.0f );
		CHECK( pf::row_height( full, 1000, k_line_h ) == 0.0f );

		pf::state clean;
		const pf::entry bad[]{
			make( -1, true, "neg", { 1, 2, 3, 4 }, pf::kind::ping, 50.0f ),
			make( pf::k_max, true, "over", { 1, 2, 3, 4 }, pf::kind::reload, 7.0f ),
			make( 1000, true, "far", { 1, 2, 3, 4 }, pf::kind::spotted, 7.0f ),
		};
		for ( int k = 0; k < 10; ++k )
			pf::step( clean, bad, k_dt );
		CHECK( state_is_default( clean ) );

		xdraw::draw_list dl;
		pf::draw( dl, 10.0f, 10.0f, bad, clean, k_dt );
		CHECK( dl.calls.empty( ) );
		CHECK( state_is_default( clean ) );
	} );

	// 6. draw(): empilhamento e chamadas por tipo.
	run_case( "6 draw stacking + per-kind calls", [ ] {
		pf::state s;
		const pf::entry stack[]{
			make( 0, true, "AAA" ),
			make( 1, false, "BBB" ),
			make( 2, true, "CCC" ),
		};
		for ( int k = 0; k < 288; ++k )
			pf::step( s, stack, k_dt );
		CHECK( s.presence[ 0 ] == 1.0f && s.presence[ 1 ] == 0.0f && s.presence[ 2 ] == 1.0f );

		xdraw::draw_list dl;
		pf::draw( dl, 100.0f, 50.0f, stack, s, 0.0f );
		const auto t = texts( dl );
		CHECKF( t.size( ) == 2, "text calls = %zu", t.size( ) );
		if ( t.size( ) == 2 )
		{
			CHECK( t[ 0 ].text == "AAA" && t[ 1 ].text == "CCC" );
			CHECKF( t[ 0 ].y == 50.0f, "A y=%g", t[ 0 ].y );
			CHECKF( t[ 1 ].y - t[ 0 ].y == k_line_h, "C-A dy=%g", t[ 1 ].y - t[ 0 ].y );
			CHECK( t[ 0 ].x == 100.0f && t[ 1 ].x == 100.0f );
			CHECK( t[ 0 ].style == xdraw::text_style::outlined );
			CHECK( t[ 0 ].col.a == 255 );
		}
		CHECK( dl.count( call_t::rect_filled ) == 0 && dl.count( call_t::circle ) == 0 );

		// presence 0 -> nenhuma chamada
		{
			pf::state z;
			xdraw::draw_list d0;
			const auto e = make( 7, false, "hidden", {}, pf::kind::reload );
			pf::draw( d0, 0.0f, 0.0f, std::span<const pf::entry>( &e, 1 ), z, k_dt );
			CHECK( d0.calls.empty( ) );
			const auto e2 = make( 8, false, "hidden", {}, pf::kind::spotted );
			pf::draw( d0, 0.0f, 0.0f, std::span<const pf::entry>( &e2, 1 ), z, k_dt );
			CHECK( d0.calls.empty( ) );
		}

		const auto settle = [ ]( pf::state& st, const pf::entry& e ) {
			for ( int k = 0; k < 288; ++k )
				step1( st, e, k_dt );
		};

		// reload -> spinner (16 rect_filled: 8 contorno + 8 pixels), sem circle
		{
			pf::state r;
			const auto e = make( 6, true, "reload", { 255, 0, 0, 255 }, pf::kind::reload );
			settle( r, e );
			xdraw::draw_list d;
			pf::draw( d, 0.0f, 0.0f, std::span<const pf::entry>( &e, 1 ), r, 0.0f );
			CHECK( d.count( call_t::text ) == 1 );
			CHECKF( d.count( call_t::rect_filled ) == 16, "rect_filled=%zu", d.count( call_t::rect_filled ) );
			CHECK( d.count( call_t::circle ) == 0 );
			// spinner fica a direita do texto
			bool right = true;
			for ( const auto& c : d.calls )
				if ( c.kind == call_t::rect_filled && c.x < 6.0f * 6.0f )
					right = false;
			CHECK( right );
		}

		// spotted -> radar ping (2 circles + 2 rects)
		{
			pf::state r;
			const auto e = make( 8, true, "spotted", { 0, 255, 0, 255 }, pf::kind::spotted );
			settle( r, e );
			xdraw::draw_list d;
			pf::draw( d, 0.0f, 0.0f, std::span<const pf::entry>( &e, 1 ), r, 0.0f );
			CHECK( d.count( call_t::text ) == 1 );
			CHECKF( d.count( call_t::circle ) == 2, "circle=%zu", d.count( call_t::circle ) );
			CHECK( d.count( call_t::rect_filled ) == 2 );
		}

		// ping -> "<n>ms" + 3 barras (6 rect_filled)
		{
			pf::state r;
			const auto e = make( 9, true, "", {}, pf::kind::ping, 42.0f );
			settle( r, e );
			xdraw::draw_list d;
			pf::draw( d, 0.0f, 0.0f, std::span<const pf::entry>( &e, 1 ), r, 0.0f );
			const auto tt = texts( d );
			CHECK( tt.size( ) == 1 );
			if ( !tt.empty( ) )
			{
				CHECKF( ends_with( tt[ 0 ].text, "ms" ), "ping text '%s'", tt[ 0 ].text.c_str( ) );
				CHECKF( tt[ 0 ].text == "42ms", "ping text '%s'", tt[ 0 ].text.c_str( ) );
				const auto pc = pf::ping_color( 42 );
				CHECK( tt[ 0 ].col.r == pc.r && tt[ 0 ].col.g == pc.g && tt[ 0 ].col.b == pc.b );
			}
			CHECKF( d.count( call_t::rect_filled ) == 6, "rect_filled=%zu", d.count( call_t::rect_filled ) );
		}

		// hostage pegando -> texto com 0..3 pontos
		{
			pf::state r;
			const auto e = make( 3, true, "grabbing", {}, pf::kind::hostage, 1.0f );
			settle( r, e );
			xdraw::draw_list d;
			pf::draw( d, 0.0f, 0.0f, std::span<const pf::entry>( &e, 1 ), r, 0.0f );
			const auto tt = texts( d );
			CHECK( tt.size( ) == 1 );
			if ( !tt.empty( ) )
			{
				const auto& txt = tt[ 0 ].text;
				CHECK( txt.rfind( "grabbing", 0 ) == 0 && txt.size( ) <= 8 + 3 );
				CHECK( txt.find_first_not_of( '.', 8 ) == std::string::npos );
			}
		}

		// master_alpha 0 -> texto com alpha 0
		{
			xdraw::draw_list d;
			pf::draw( d, 0.0f, 0.0f, std::span<const pf::entry>( &stack[ 0 ], 1 ), s, 0.0f, 0.0f );
			const auto tt = texts( d );
			CHECK( tt.size( ) == 1 && tt[ 0 ].col.a == 0 );
		}
	} );

	// 7. Limiares.
	run_case( "7 ping_color / ping_bars thresholds", [ ] {
		const xdraw::color green{ 98, 217, 109, 255 }, yellow{ 230, 206, 137, 255 }, orange{ 230, 156, 110, 255 }, red{ 222, 59, 59, 255 };
		CHECK( pf::ping_color( 0 ) == green );
		CHECK( pf::ping_color( 20 ) == green );
		CHECK( pf::ping_color( 21 ) == yellow );
		CHECK( pf::ping_color( 50 ) == yellow );
		CHECK( pf::ping_color( 51 ) == orange );
		CHECK( pf::ping_color( 70 ) == orange );
		CHECK( pf::ping_color( 71 ) == red );
		CHECK( pf::ping_color( 999 ) == red );

		CHECK( pf::ping_bars( 0 ) == 3 );
		CHECK( pf::ping_bars( 50 ) == 3 );
		CHECK( pf::ping_bars( 51 ) == 2 );
		CHECK( pf::ping_bars( 100 ) == 2 );
		CHECK( pf::ping_bars( 101 ) == 1 );
		CHECK( pf::ping_bars( 500 ) == 1 );
	} );

	// Observacao (nao falha): texto/cor do ping usam lround(ping_shown), barras usam truncamento.
	{
		pf::state s;
		const auto e = make( 9, true, "", {}, pf::kind::ping, 50.6f );
		for ( int k = 0; k < 100; ++k )
			step1( s, e, k_dt );
		xdraw::draw_list d;
		pf::draw( d, 0.0f, 0.0f, std::span<const pf::entry>( &e, 1 ), s, 0.0f );
		const auto tt = texts( d );
		std::printf( "[INFO] ping 50.6 -> text '%s', bars(trunc)=%d vs bars(round)=%d\n",
			tt.empty( ) ? "" : tt[ 0 ].text.c_str( ), pf::ping_bars( static_cast<int>( s.ping_shown ) ), pf::ping_bars( static_cast<int>( std::lround( s.ping_shown ) ) ) );
	}

	std::printf( "\n%s (%d failed checks)\n", g_total_failures ? "FAILED" : "ALL PASSED", g_total_failures );
	return g_total_failures ? 1 : 0;
}
