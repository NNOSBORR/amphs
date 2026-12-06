#include <pch/pch.hpp>
#include "humanizer.hpp"

namespace features::combat::humanize::humanizer {

	const preset k_presets[ k_preset_count ]{
		{ "custom",      { 0.22f, 0.68f, 0.40f, 1.00f } },
		{ "natural",     { 0.22f, 0.68f, 0.40f, 1.00f } },
		{ "linear",      { 0.33f, 0.33f, 0.67f, 0.67f } },
		{ "ease out",    { 0.00f, 0.00f, 0.58f, 1.00f } },
		{ "ease in-out", { 0.42f, 0.00f, 0.58f, 1.00f } },
		{ "snappy",      { 0.08f, 0.92f, 0.22f, 1.00f } },
		{ "lazy",        { 0.50f, 0.10f, 0.30f, 1.00f } },
	};

	const char* const k_preset_names[ k_preset_count ]{ "custom", "natural", "linear", "ease out", "ease in-out", "snappy", "lazy" };
	const char* const k_side_names[ 3 ]{ "random", "left", "right" };

	namespace {

		constexpr float k_pi = 3.14159265f;

		float wrap180( float a )
		{
			a = std::fmod( a + 180.0f, 360.0f );
			if ( a < 0.0f ) a += 360.0f;
			return a - 180.0f;
		}

		float min_jerk( float t )
		{
			t = std::clamp( t, 0.0f, 1.0f );
			const auto t3 = t * t * t;
			return t3 * ( 10.0f - 15.0f * t + 6.0f * t * t );
		}

		// xorshift32 no proprio estado: sem std::random (custo) nem global
		float rand01( std::uint32_t& s )
		{
			s ^= s << 13;
			s ^= s >> 17;
			s ^= s << 5;
			return static_cast< float >( s >> 8 ) * ( 1.0f / 16777216.0f );
		}

		float randn( std::uint32_t& s )
		{
			// Box-Muller (um dos dois valores)
			const auto u1 = std::max( rand01( s ), 1e-6f );
			const auto u2 = rand01( s );
			return std::sqrt( -2.0f * std::log( u1 ) ) * std::cos( 2.0f * k_pi * u2 );
		}

		std::atomic<float> g_deg_per_px_hint{ 0.022f };

		struct pointer_cache
		{
			float mul{ 1.0f };
			std::chrono::steady_clock::time_point at{};
			bool valid{};
		};

	} // namespace

	void bezier_point( const bezier& b, float u, float& x, float& y )
	{
		const auto v = 1.0f - u;
		const auto c1 = 3.0f * v * v * u;
		const auto c2 = 3.0f * v * u * u;
		const auto c3 = u * u * u;
		x = c1 * b.x1 + c2 * b.x2 + c3;
		y = c1 * b.y1 + c2 * b.y2 + c3;
	}

	float bezier_eval( const bezier& b, float t )
	{
		t = std::clamp( t, 0.0f, 1.0f );
		if ( t <= 0.0f ) return 0.0f;
		if ( t >= 1.0f ) return 1.0f;

		// x(u) e monotona com x1,x2 em [0,1]: Newton com bisseccao de reserva
		auto lo = 0.0f, hi = 1.0f, u = t;
		for ( int i = 0; i < 10; ++i )
		{
			float x{}, y{};
			bezier_point( b, u, x, y );
			const auto err = x - t;
			if ( std::fabs( err ) < 1e-5f ) break;
			if ( err > 0.0f ) hi = u; else lo = u;
			const auto v = 1.0f - u;
			const auto dx = 3.0f * v * v * b.x1 + 6.0f * v * u * ( b.x2 - b.x1 ) + 3.0f * u * u * ( 1.0f - b.x2 );
			auto next = std::fabs( dx ) > 1e-4f ? u - err / dx : ( lo + hi ) * 0.5f;
			if ( next <= lo || next >= hi ) next = ( lo + hi ) * 0.5f;
			u = next;
		}
		float x{}, y{};
		bezier_point( b, u, x, y );
		return y;
	}

	bezier group_curve( const settings::combat::legitbot::weapon_group& g )
	{
		const auto idx = g.hz_preset.value;
		if ( idx > 0 && idx < k_preset_count )
		{
			return k_presets[ idx ].curve;
		}
		return bezier{
			std::clamp( g.hz_curve_x1.value, 0.0f, 1.0f ), std::clamp( g.hz_curve_y1.value, 0.0f, 1.0f ),
			std::clamp( g.hz_curve_x2.value, 0.0f, 1.0f ), std::clamp( g.hz_curve_y2.value, 0.0f, 1.0f ) };
	}

	bezier calibrated_curve( const settings::combat::legitbot::weapon_group& g )
	{
		return bezier{
			std::clamp( g.hz_cal_x1.value, 0.0f, 1.0f ), std::clamp( g.hz_cal_y1.value, 0.0f, 1.0f ),
			std::clamp( g.hz_cal_x2.value, 0.0f, 1.0f ), std::clamp( g.hz_cal_y2.value, 0.0f, 1.0f ) };
	}

	params resolve( const settings::combat::legitbot::weapon_group& g, int smooth, float deg_per_px, float scope_mul )
	{
		params p{};
		const auto sm = static_cast< float >( std::clamp( smooth, 0, 100 ) );
		const auto cal = g.hz_use_cal.value && g.hz_cal_moves.value > 0;

		p.curve = cal ? calibrated_curve( g ) : group_curve( g );
		// smooth so pesa sem calibracao: calibrado o tempo ja e o do proprio usuario
		const auto smooth_mul = cal ? 1.0f : 0.6f + sm / 40.0f;
		p.duration_mul = static_cast< float >( std::clamp( g.hz_duration.value, 50, 250 ) ) / 100.0f * smooth_mul;
		p.curve_threshold = std::clamp( g.hz_curve_threshold.value, 0.2f, 20.0f );
		p.switch_threshold = std::clamp( g.hz_switch_threshold.value, 0.0f, 30.0f );
		p.arc_side = std::clamp( g.hz_arc_side.value, 0, 2 );
		p.correction_s = static_cast< float >( std::clamp( g.hz_correction.value, 40, 300 ) ) / 1000.0f;
		p.shake_hz = static_cast< float >( std::clamp( g.hz_shake_hz.value, 3, 14 ) );
		p.track_tau_s = 0.03f + sm * 0.0025f;
		p.scope_mul = std::clamp( scope_mul, 0.05f, 1.0f );
		p.deg_per_px = std::max( deg_per_px, 1e-4f );

		if ( cal )
		{
			p.calibrated = true;
			p.cal_a_ms = g.hz_cal_a.value;
			p.cal_b_ms = g.hz_cal_b.value;
			p.arc = std::clamp( g.hz_cal_arc.value, 0.0f, 0.5f );
			p.arc_sd = std::clamp( g.hz_cal_arc_sd.value, 0.0f, 0.3f );
			p.land = std::clamp( g.hz_cal_land.value, -0.3f, 0.3f );
			p.land_sd = std::clamp( g.hz_cal_land_sd.value, 0.0f, 0.2f );
			p.shake_deg = std::clamp( g.hz_cal_shake.value, 0.0f, 6.0f ) * p.deg_per_px;
			// sub-movimentos por flick -> trancos por segundo (flick medio ~0,3 s)
			p.jerks_per_s = std::clamp( g.hz_cal_jerks.value * 1.5f, 0.0f, 3.0f );
			p.speed_sd = std::clamp( g.hz_cal_speed_sd.value, 0.0f, 0.4f );
		}
		else
		{
			const auto arc = static_cast< float >( std::clamp( g.hz_arc.value, 0, 40 ) ) / 100.0f;
			p.arc = arc;
			p.arc_sd = arc * 0.4f;
			p.land = static_cast< float >( std::clamp( g.hz_land.value, -15, 15 ) ) / 100.0f;
			p.land_sd = static_cast< float >( std::clamp( g.hz_land_spread.value, 0, 15 ) ) / 100.0f;
			// 100% = 0,08 grau (2-4 counts de mouse com sens 1)
			p.shake_deg = static_cast< float >( std::clamp( g.hz_shake.value, 0, 100 ) ) / 100.0f * 0.08f * p.scope_mul;
			p.jerks_per_s = std::clamp( g.hz_jerks.value, 0.0f, 3.0f );
			p.speed_sd = static_cast< float >( std::clamp( g.hz_speed_var.value, 0, 40 ) ) / 100.0f;
		}
		p.jerk_deg = 0.22f * p.scope_mul;
		return p;
	}

	float calibrated_ms( float a_ms, float b_ms, float distance_deg, float deg_per_px )
	{
		const auto d_px = std::max( distance_deg, 0.0f ) / std::max( deg_per_px, 1e-4f );
		return a_ms + b_ms * std::log2( 1.0f + d_px / 32.0f );
	}

	float move_duration( const params& p, float distance_deg )
	{
		float base_s{};
		if ( p.calibrated )
		{
			base_s = calibrated_ms( p.cal_a_ms, p.cal_b_ms, distance_deg, p.deg_per_px ) / 1000.0f;
		}
		else
		{
			// Fitts em graus (mesma calibragem do aim_physics); no escopo o mesmo
			// angulo pede mais mao, entao a distancia "fisica" cresce
			const auto d = std::clamp( distance_deg / p.scope_mul, 0.5f, 180.0f );
			base_s = 0.090f + 0.045f * std::log2( 1.0f + d / 2.0f );
		}
		return std::clamp( base_s * p.duration_mul, 0.04f, 2.5f );
	}

	void reset( state& st )
	{
		const auto seed = st.rng ? st.rng : 0x9E3779B9u;
		st = state{};
		st.rng = seed;
	}

	step_out step( state& st, const params& p, float view_pitch, float view_yaw, float target_pitch, float target_yaw, float dt )
	{
		dt = std::clamp( dt, 0.001f, 0.1f );

		const auto dx = wrap180( target_pitch - view_pitch );
		const auto dy = wrap180( target_yaw - view_yaw );
		const auto dist = std::sqrt( dx * dx + dy * dy );

		// velocidade do alvo (feed-forward do tracking) e salto do alvo
		auto jump = 0.0f;
		if ( st.has_last )
		{
			const auto jx = wrap180( target_pitch - st.last_tx );
			const auto jy = wrap180( target_yaw - st.last_ty );
			jump = std::sqrt( jx * jx + jy * jy );
			if ( jump < 3.0f )
			{
				st.tvx += ( jx / dt - st.tvx ) * 0.35f;
				st.tvy += ( jy / dt - st.tvy ) * 0.35f;
			}
			else
			{
				st.tvx = st.tvy = 0.0f;
			}
		}
		st.last_tx = target_pitch;
		st.last_ty = target_yaw;
		st.has_last = true;

		// alvo trocou / hitbox pulou no meio do movimento: replaneja do ponto atual
		if ( ( st.ph == phase::move || st.ph == phase::correct ) && p.switch_threshold > 0.0f && jump > p.switch_threshold )
		{
			st.ph = phase::idle;
			st.pending_correct = false;
		}
		// acompanhando e o alvo fugiu (ou alvo novo): movimento novo
		if ( st.ph == phase::track && dist > p.curve_threshold * 1.5f + 0.5f )
		{
			st.ph = phase::idle;
		}

		const auto plan = [ & ]( phase kind, float duration_s )
			{
				st.ph = kind;
				st.t = 0.0f;
				st.prev_p = 0.0f;
				st.lat_prev = 0.0f;
				st.dist0 = dist;
				st.dir_x = dx / dist;
				st.dir_y = dy / dist;
				st.dur = duration_s;

				auto side = 1.0f;
				if ( p.arc_side == 2 ) side = -1.0f;
				else if ( p.arc_side == 0 ) side = rand01( st.rng ) < 0.5f ? -1.0f : 1.0f;

				if ( kind == phase::move )
				{
					st.land = std::clamp( p.land + randn( st.rng ) * p.land_sd, -0.3f, 0.3f );
					const auto arc = std::clamp( p.arc + randn( st.rng ) * p.arc_sd, 0.0f, 0.5f );
					st.arc_amp = side * arc * dist;
				}
				else
				{
					// correcao: curta, quase reta, sem passar do alvo
					st.land = 0.0f;
					st.arc_amp = side * std::clamp( p.arc * 0.3f, 0.0f, 0.15f ) * dist;
				}
			};

		if ( st.ph == phase::idle )
		{
			if ( st.pending_correct && dist > 0.05f )
			{
				const auto dur = p.correction_s * ( 0.8f + 0.4f * rand01( st.rng ) ) * std::sqrt( std::clamp( dist / 1.0f, 0.4f, 2.5f ) );
				plan( phase::correct, std::clamp( dur, 0.03f, 0.5f ) );
			}
			else if ( dist > p.curve_threshold )
			{
				const auto var = std::clamp( 1.0f + randn( st.rng ) * p.speed_sd, 0.6f, 1.6f );
				plan( phase::move, move_duration( p, dist ) * var );
			}
			else
			{
				st.ph = phase::track;
			}
			st.pending_correct = false;
		}

		auto mvx = 0.0f, mvy = 0.0f;

		if ( st.ph == phase::move || st.ph == phase::correct )
		{
			st.t += dt / std::max( st.dur, 1e-3f );
			const auto tn = std::min( st.t, 1.0f );
			const auto pn = std::clamp( st.ph == phase::move ? bezier_eval( p.curve, tn ) : min_jerk( tn ), 0.0f, 1.0f );

			// o passo do perfil vira fracao do que FALTA (alvo andando e mouse do
			// usuario entram no restante, o movimento sempre converge)
			const auto frac = std::clamp( ( pn - st.prev_p ) / std::max( 1.0f - st.prev_p, 1e-3f ), 0.0f, 1.0f );
			const auto rx = dx + st.dir_x * st.dist0 * st.land;
			const auto ry = dy + st.dir_y * st.dist0 * st.land;
			mvx = rx * frac;
			mvy = ry * frac;

			// arco: desvio lateral 4p(1-p) em cima da direcao original (soma 0 no fim)
			const auto lat = st.arc_amp * 4.0f * pn * ( 1.0f - pn );
			const auto dl = lat - st.lat_prev;
			st.lat_prev = lat;
			mvx += -st.dir_y * dl;
			mvy += st.dir_x * dl;
			st.prev_p = pn;

			if ( st.t >= 1.0f )
			{
				const auto ex = dx - mvx, ey = dy - mvy;
				const auto residual = std::sqrt( ex * ex + ey * ey );
				// chegou fora (overshoot/falta ou alvo andou): uma correcao curta
				st.pending_correct = st.ph == phase::move && residual > std::max( 0.12f, st.dist0 * 0.015f );
				st.ph = st.pending_correct ? phase::idle : phase::track;
			}
		}
		else if ( st.ph == phase::track && dist > 0.01f )
		{
			// acompanha: P suave (tau pelo smooth) + feed-forward da velocidade do alvo
			const auto k = 1.0f - std::exp( -dt / std::max( p.track_tau_s, 0.005f ) );
			mvx = dx * k + st.tvx * dt * 0.85f;
			mvy = dy * k + st.tvy * dt * 0.85f;
			const auto len = std::sqrt( mvx * mvx + mvy * mvy );
			const auto cap = dist + std::sqrt( st.tvx * st.tvx + st.tvy * st.tvy ) * dt;
			if ( len > cap && len > 1e-6f )
			{
				mvx *= cap / len;
				mvy *= cap / len;
			}
		}

		// tremor: deslocamento oscilante (aplicado como diferenca, nao acumula)
		if ( p.shake_deg > 0.0f )
		{
			st.shake_phase += 2.0f * k_pi * p.shake_hz * ( 0.85f + 0.3f * rand01( st.rng ) ) * dt;
			if ( st.shake_phase > 1000.0f ) st.shake_phase -= 1000.0f;
			st.shake_env += ( rand01( st.rng ) - st.shake_env ) * 0.08f;
			const auto amp = p.shake_deg * ( 0.5f + st.shake_env );
			const auto ox = std::sin( st.shake_phase ) * amp * 0.6f;
			const auto oy = std::cos( st.shake_phase * 1.31f ) * amp;
			mvx += ox - st.shake_ox;
			mvy += oy - st.shake_oy;
			st.shake_ox = ox;
			st.shake_oy = oy;
		}
		else
		{
			mvx -= st.shake_ox;
			mvy -= st.shake_oy;
			st.shake_ox = st.shake_oy = 0.0f;
		}

		// trancos: deslocamento curto numa direcao qualquer; o tracking/restante
		// do movimento devolve a mira depois (igual mao corrigindo)
		if ( st.jerk_t < 0.0f )
		{
			if ( p.jerks_per_s > 0.0f && rand01( st.rng ) < p.jerks_per_s * dt )
			{
				const auto a = rand01( st.rng ) * 2.0f * k_pi;
				const auto size = p.jerk_deg * ( 0.5f + rand01( st.rng ) );
				st.jerk_x = std::sin( a ) * size * 0.6f;
				st.jerk_y = std::cos( a ) * size;
				st.jerk_dur = 0.04f + 0.05f * rand01( st.rng );
				st.jerk_t = 0.0f;
				st.jerk_prev = 0.0f;
			}
		}
		if ( st.jerk_t >= 0.0f )
		{
			st.jerk_t += dt / std::max( st.jerk_dur, 1e-3f );
			const auto jp = min_jerk( std::min( st.jerk_t, 1.0f ) );
			mvx += st.jerk_x * ( jp - st.jerk_prev );
			mvy += st.jerk_y * ( jp - st.jerk_prev );
			st.jerk_prev = jp;
			if ( st.jerk_t >= 1.0f ) st.jerk_t = -1.0f;
		}

		return step_out{ view_pitch + mvx, view_yaw + mvy, st.ph };
	}

	// ---- calibracao ----

	namespace {

		struct move_stats
		{
			float d_px{};
			float t_s{};
			float land{};
			float arc{};
			float jerks{};
			std::array<float, 21> profile{};
			float shake_sum{};
			int shake_n{};
		};

		float lerp_s( const std::vector<sample>& s, const std::vector<float>& v, float t )
		{
			if ( t <= s.front( ).t ) return v.front( );
			for ( std::size_t i = 1; i < s.size( ); ++i )
			{
				if ( s[ i ].t >= t )
				{
					const auto span = std::max( s[ i ].t - s[ i - 1 ].t, 1e-6f );
					const auto a = ( t - s[ i - 1 ].t ) / span;
					return v[ i - 1 ] + ( v[ i ] - v[ i - 1 ] ) * a;
				}
			}
			return v.back( );
		}

		bool analyze_one( const move_rec& m, move_stats& out )
		{
			const auto& s = m.samples;
			if ( s.size( ) < 6 )
				return false;

			const auto vx = m.tx - m.sx, vy = m.ty - m.sy;
			const auto d = std::sqrt( vx * vx + vy * vy );
			if ( d < 40.0f )
				return false;
			const auto ux = vx / d, uy = vy / d;

			std::vector<float> prog( s.size( ) ), lat( s.size( ) ), speed( s.size( ) );
			for ( std::size_t i = 0; i < s.size( ); ++i )
			{
				const auto px = s[ i ].x - m.sx, py = s[ i ].y - m.sy;
				prog[ i ] = ( px * ux + py * uy ) / d;
				lat[ i ] = ( -px * uy + py * ux ) / d;
			}
			// velocidade numa janela de +-12 ms, nao por frame: mouse de 125 Hz com
			// jogo a 300 fps deixa 2 de cada 3 frames parados no meio do flick e a
			// velocidade por frame "zerava" antes da hora
			std::vector<float> pos_x( s.size( ) ), pos_y( s.size( ) );
			for ( std::size_t i = 0; i < s.size( ); ++i )
			{
				pos_x[ i ] = s[ i ].x;
				pos_y[ i ] = s[ i ].y;
			}
			constexpr auto k_half = 0.012f;
			for ( std::size_t i = 0; i < s.size( ); ++i )
			{
				const auto ta = std::max( s[ i ].t - k_half, s.front( ).t );
				const auto tb = std::min( s[ i ].t + k_half, s.back( ).t );
				if ( tb - ta < 1e-4f )
				{
					speed[ i ] = 0.0f;
					continue;
				}
				const auto ddx = lerp_s( s, pos_x, tb ) - lerp_s( s, pos_x, ta );
				const auto ddy = lerp_s( s, pos_y, tb ) - lerp_s( s, pos_y, ta );
				speed[ i ] = std::sqrt( ddx * ddx + ddy * ddy ) / ( tb - ta );
			}
			// suaviza 3 amostras (frame irregular gera pico falso)
			std::vector<float> sm( speed );
			for ( std::size_t i = 1; i + 1 < s.size( ); ++i )
				sm[ i ] = ( speed[ i - 1 ] + speed[ i ] * 2.0f + speed[ i + 1 ] ) * 0.25f;

			std::size_t ipk = 0;
			for ( std::size_t i = 1; i < sm.size( ); ++i )
				if ( sm[ i ] > sm[ ipk ] ) ipk = i;
			const auto vmax = sm[ ipk ];
			if ( vmax < 80.0f )
				return false;

			auto i_on = ipk;
			while ( i_on > 0 && sm[ i_on ] > vmax * 0.1f ) --i_on;
			auto i_end = ipk;
			while ( i_end + 1 < sm.size( ) && sm[ i_end ] > vmax * 0.12f ) ++i_end;

			const auto t_on = s[ i_on ].t;
			const auto t_end = s[ i_end ].t;
			const auto dur = t_end - t_on;
			if ( dur < 0.04f || dur > 2.0f )
				return false;

			const auto p_on = prog[ i_on ];
			const auto p_end = prog[ i_end ];
			if ( p_end - p_on < 0.4f )
				return false;

			out.d_px = d;
			out.t_s = dur;
			out.land = p_end - 1.0f;

			auto arc = 0.0f;
			for ( auto i = i_on; i <= i_end; ++i )
				arc = std::max( arc, std::fabs( lat[ i ] - lat[ i_on ] ) );
			out.arc = arc;

			for ( int k = 0; k <= 20; ++k )
			{
				const auto t = t_on + dur * static_cast< float >( k ) / 20.0f;
				const auto v = ( lerp_s( s, prog, t ) - p_on ) / ( p_end - p_on );
				out.profile[ static_cast< std::size_t >( k ) ] = std::clamp( v, -0.2f, 1.3f );
			}

			// sub-movimentos depois do primario: picos de velocidade > 18% do pico
			auto jerks = 0;
			for ( auto i = i_end + 1; i + 1 < sm.size( ); ++i )
			{
				if ( sm[ i ] > vmax * 0.18f && sm[ i ] >= sm[ i - 1 ] && sm[ i ] > sm[ i + 1 ] )
					++jerks;
			}
			out.jerks = static_cast< float >( jerks );

			// tremor: segunda diferenca (janela de +-10 ms) com a mao quase parada
			constexpr auto k_sh = 0.010f;
			for ( std::size_t i = 1; i + 1 < s.size( ); ++i )
			{
				if ( i < i_end || sm[ i ] > vmax * 0.15f )
					continue;
				const auto t = s[ i ].t;
				if ( t - k_sh < s.front( ).t || t + k_sh > s.back( ).t )
					continue;
				const auto rx = lerp_s( s, pos_x, t ) - ( lerp_s( s, pos_x, t - k_sh ) + lerp_s( s, pos_x, t + k_sh ) ) * 0.5f;
				const auto ry = lerp_s( s, pos_y, t ) - ( lerp_s( s, pos_y, t - k_sh ) + lerp_s( s, pos_y, t + k_sh ) ) * 0.5f;
				out.shake_sum += rx * rx + ry * ry;
				++out.shake_n;
			}
			return true;
		}

		float curve_error( const bezier& b, const std::array<float, 21>& prof )
		{
			auto e = 0.0f;
			for ( int k = 0; k <= 20; ++k )
			{
				const auto d = bezier_eval( b, static_cast< float >( k ) / 20.0f ) - prof[ static_cast< std::size_t >( k ) ];
				e += d * d;
			}
			return e;
		}

		bezier fit_curve( const std::array<float, 21>& prof )
		{
			bezier best{ 0.22f, 0.68f, 0.40f, 1.0f };
			auto best_e = curve_error( best, prof );

			// grade grossa 0,1 nos 4 controles e depois busca por padrao
			for ( int a = 0; a <= 10; ++a )
				for ( int b = 0; b <= 10; ++b )
					for ( int c = 0; c <= 10; ++c )
						for ( int d = 0; d <= 10; ++d )
						{
							const bezier cand{ a * 0.1f, b * 0.1f, c * 0.1f, d * 0.1f };
							const auto e = curve_error( cand, prof );
							if ( e < best_e )
							{
								best_e = e;
								best = cand;
							}
						}

			for ( auto stepv = 0.05f; stepv > 0.004f; stepv *= 0.5f )
			{
				auto improved = true;
				for ( int guard = 0; improved && guard < 40; ++guard )
				{
					improved = false;
					for ( int k = 0; k < 4; ++k )
					{
						for ( const auto sgn : { -1.0f, 1.0f } )
						{
							auto cand = best;
							auto* v = k == 0 ? &cand.x1 : k == 1 ? &cand.y1 : k == 2 ? &cand.x2 : &cand.y2;
							*v = std::clamp( *v + sgn * stepv, 0.0f, 1.0f );
							const auto e = curve_error( cand, prof );
							if ( e + 1e-7f < best_e )
							{
								best_e = e;
								best = cand;
								improved = true;
							}
						}
					}
				}
			}
			return best;
		}

	} // namespace

	bool analyze( std::span<const move_rec> moves, calibration& out )
	{
		std::vector<move_stats> st{};
		st.reserve( moves.size( ) );
		for ( const auto& m : moves )
		{
			move_stats ms{};
			if ( analyze_one( m, ms ) )
				st.push_back( ms );
		}
		if ( st.size( ) < 8 )
			return false;

		const auto n = static_cast< float >( st.size( ) );

		// Fitts: T = a + b * log2( 1 + D / 32 ), minimos quadrados
		auto sx = 0.0f, sy = 0.0f, sxx = 0.0f, sxy = 0.0f;
		for ( const auto& m : st )
		{
			const auto x = std::log2( 1.0f + m.d_px / 32.0f );
			const auto y = m.t_s * 1000.0f;
			sx += x; sy += y; sxx += x * x; sxy += x * y;
		}
		const auto den = n * sxx - sx * sx;
		auto b = std::fabs( den ) > 1e-4f ? ( n * sxy - sx * sy ) / den : 0.0f;
		b = std::clamp( b, 0.0f, 400.0f );
		auto a = ( sy - b * sx ) / n;
		if ( a < 30.0f )
		{
			// intercepto negativo/minusculo: refaz com a preso em 30 ms
			a = 30.0f;
			b = std::clamp( sxx > 1e-4f ? ( sxy - a * sx ) / sxx : 0.0f, 0.0f, 400.0f );
		}
		a = std::clamp( a, 30.0f, 600.0f );

		auto var_t = 0.0f;
		for ( const auto& m : st )
		{
			const auto fit = a + b * std::log2( 1.0f + m.d_px / 32.0f );
			const auto r = ( m.t_s * 1000.0f - fit ) / std::max( fit, 1.0f );
			var_t += r * r;
		}

		std::array<float, 21> prof{};
		auto land = 0.0f, arc = 0.0f, jerks = 0.0f, shake_sum = 0.0f;
		auto shake_n = 0;
		for ( const auto& m : st )
		{
			for ( std::size_t k = 0; k < prof.size( ); ++k ) prof[ k ] += m.profile[ k ] / n;
			land += m.land / n;
			arc += m.arc / n;
			jerks += m.jerks / n;
			shake_sum += m.shake_sum;
			shake_n += m.shake_n;
		}
		auto land_v = 0.0f, arc_v = 0.0f;
		for ( const auto& m : st )
		{
			land_v += ( m.land - land ) * ( m.land - land ) / n;
			arc_v += ( m.arc - arc ) * ( m.arc - arc ) / n;
		}
		prof[ 0 ] = 0.0f;
		prof[ 20 ] = 1.0f;
		for ( auto& v : prof ) v = std::clamp( v, 0.0f, 1.0f );

		out.moves = static_cast< int >( st.size( ) );
		out.a_ms = a;
		out.b_ms = b;
		out.curve = fit_curve( prof );
		out.land = std::clamp( land, -0.3f, 0.3f );
		out.land_sd = std::clamp( std::sqrt( land_v ), 0.0f, 0.2f );
		out.arc = std::clamp( arc, 0.0f, 0.5f );
		out.arc_sd = std::clamp( std::sqrt( arc_v ), 0.0f, 0.3f );
		out.shake_px = shake_n >= 4 ? std::clamp( std::sqrt( shake_sum / static_cast< float >( shake_n ) ), 0.0f, 6.0f ) : 0.4f;
		out.jerks = std::clamp( jerks, 0.0f, 4.0f );
		out.speed_sd = std::clamp( std::sqrt( var_t / n ), 0.0f, 0.4f );
		return true;
	}

	void store( settings::combat::legitbot::weapon_group& g, const calibration& c )
	{
		g.hz_cal_moves.value = c.moves;
		g.hz_cal_a.value = c.a_ms;
		g.hz_cal_b.value = c.b_ms;
		g.hz_cal_x1.value = c.curve.x1;
		g.hz_cal_y1.value = c.curve.y1;
		g.hz_cal_x2.value = c.curve.x2;
		g.hz_cal_y2.value = c.curve.y2;
		g.hz_cal_land.value = c.land;
		g.hz_cal_land_sd.value = c.land_sd;
		g.hz_cal_arc.value = c.arc;
		g.hz_cal_arc_sd.value = c.arc_sd;
		g.hz_cal_shake.value = c.shake_px;
		g.hz_cal_jerks.value = c.jerks;
		g.hz_cal_speed_sd.value = c.speed_sd;
	}

	void set_deg_per_px_hint( float v )
	{
		if ( std::isfinite( v ) && v > 1e-5f )
			g_deg_per_px_hint.store( v, std::memory_order_relaxed );
	}

	float deg_per_px_hint( )
	{
		return g_deg_per_px_hint.load( std::memory_order_relaxed );
	}

	float pointer_speed_mul( )
	{
		// "Velocidade do ponteiro" do Windows: 10 = 1 px por count (EPP ignorado)
		static pointer_cache cache{};
		static std::mutex mtx{};
		const std::scoped_lock lock( mtx );
		const auto now = std::chrono::steady_clock::now( );
		if ( !cache.valid || now - cache.at > std::chrono::seconds( 5 ) )
		{
			static constexpr float k_table[ 21 ]{ 1.0f,
				1.0f / 32.0f, 1.0f / 16.0f, 1.0f / 8.0f, 2.0f / 8.0f, 3.0f / 8.0f, 4.0f / 8.0f, 5.0f / 8.0f, 6.0f / 8.0f, 7.0f / 8.0f, 1.0f,
				1.25f, 1.5f, 1.75f, 2.0f, 2.25f, 2.5f, 2.75f, 3.0f, 3.25f, 3.5f };
			int speed = 10;
			if ( !SystemParametersInfoW( SPI_GETMOUSESPEED, 0, &speed, 0 ) )
				speed = 10;
			cache.mul = k_table[ std::clamp( speed, 1, 20 ) ];
			cache.at = now;
			cache.valid = true;
		}
		return cache.mul;
	}

} // namespace features::combat::humanize::humanizer
