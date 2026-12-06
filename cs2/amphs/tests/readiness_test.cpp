// Teste da logica pura da readiness bar (core/features/esp/readiness_bar.hpp).
// run_readiness_tests.bat
#include <core/features/esp/readiness_bar.hpp>
#include <cstdio>
#include <cmath>

namespace rd = features::esp::readiness;

static int g_fail{};
#define CHECK( cond ) do { if ( !( cond ) ) { std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond ); ++g_fail; } } while ( 0 )

static bool near( float a, float b, float eps = 0.02f ) { return std::fabs( a - b ) <= eps; }

int main( )
{
	// 1. proximo ataque networkado: awp 1.45 s depois do tiro
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.now = 100.0f; in.clip = 5;
		CHECK( !t.update( in, r ).busy );
		in.next_attack = 101.45f; in.clip = 4;
		auto o = t.update( in, r );
		CHECK( o.busy && near( o.ready, 0.0f ) );
		in.now = 100.725f;
		o = t.update( in, r );
		CHECK( o.busy && near( o.ready, 0.5f ) );
		in.now = 101.5f;
		CHECK( !t.update( in, r ).busy );
	}
	// 2. cadencia curta (rifle automatico) nao acende
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.now = 50.0f; in.next_attack = 50.1f;
		CHECK( !t.update( in, r ).busy );
	}
	// 3. sem campo networkado: troca de arma = deploy pela VData
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.now = 10.0f; in.deploy_duration = 1.0f;
		CHECK( !t.update( in, r ).busy );	// 1a vez nao e troca
		in.weapon = 0x2000;
		auto o = t.update( in, r );
		CHECK( o.busy && near( o.ready, 0.0f ) );
		in.now = 10.5f;
		o = t.update( in, r );
		CHECK( o.busy && near( o.ready, 0.5f ) );
		in.now = 11.05f;
		CHECK( !t.update( in, r ).busy );
	}
	// 4. deploy tick networkado tem prioridade sobre a troca vista
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.now = 20.0f; in.deploy_duration = 1.2f; in.deploy_start = 19.8f;
		auto o = t.update( in, r );
		CHECK( o.busy && near( o.remaining, 1.0f ) );
	}
	// 5. tiro pelo m_iClip1 (m_fLastShotTime ausente) + cycle de scout 1.25 s
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.now = 30.0f; in.clip = 10; in.cycle_time = 1.25f;
		CHECK( !t.update( in, r ).busy );
		in.clip = 9;
		auto o = t.update( in, r );
		CHECK( o.busy && near( o.remaining, 1.25f ) );
		in.now = 31.3f;
		CHECK( !t.update( in, r ).busy );
	}
	// 6. m_fLastShotTime networkado
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.now = 40.0f; in.last_shot = 10.0f; in.cycle_time = 1.45f;
		CHECK( !t.update( in, r ).busy );	// valor antigo visto na 1a vez
		in.last_shot = 39.95f;
		auto o = t.update( in, r );
		CHECK( o.busy && near( o.remaining, 1.4f ) );
	}
	// 7. reload: estimativa padrao, aprende a duracao real
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.def_index = 7; in.now = 60.0f; in.clip = 0;
		t.update( in, r );
		in.in_reload = true;
		auto o = t.update( in, r );
		CHECK( o.busy && near( o.remaining, rd::k_default_reload ) );
		in.now = 63.0f;	// estimativa venceu, flag ainda true: segura no fim
		o = t.update( in, r );
		CHECK( o.busy && o.ready > 0.9f );
		in.now = 63.2f; in.in_reload = false; in.clip = 30;
		CHECK( !t.update( in, r ).busy );
		CHECK( r.count( 7 ) && near( r[ 7 ], 3.2f ) );
		in.now = 70.0f; in.in_reload = true;
		o = t.update( in, r );
		CHECK( o.busy && near( o.remaining, 3.2f ) );
	}
	// 8. lixo / valores fora de faixa
	{
		rd::tracker t{}; rd::reload_table r{};
		rd::input in{}; in.weapon = 0x1000; in.now = 5.0f; in.next_attack = 5000.0f;
		CHECK( !t.update( in, r ).busy );
		in.now = NAN;
		CHECK( !t.update( in, r ).busy );
		in.now = 5.0f; in.weapon = 0;
		CHECK( !t.update( in, r ).busy );
	}
	// 9. fade: aparece sem animar de cheio pra vazio, completa e some
	{
		rd::fade f{};
		f.step( true, 0.1f, 0.016f );
		CHECK( f.alpha > 0.0f && near( f.shown, 0.1f ) );
		for ( int i = 0; i < 60; ++i ) f.step( false, 1.0f, 0.016f );
		CHECK( f.alpha <= 0.0f && near( f.shown, 1.0f ) );
	}

	if ( g_fail )
	{
		std::printf( "%d falha(s)\n", g_fail );
		return 1;
	}
	std::printf( "readiness: ok\n" );
	return 0;
}
