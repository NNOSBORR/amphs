#include <pch/pch.hpp>
#include <utilities/random/random.hpp>
#include "session_state.hpp"

namespace features::combat::humanize::session {

	namespace {

		// Perfis base por fase. O wobble multiplica cada campo em runtime.
		constexpr params k_phase_params[ ] = {
			// warmup
			{ 320.0f, 0.45f, 1.50f, 0.35f, 0.35f, 0.08f, 1.25f },
			// peak
			{ 220.0f, 0.30f, 1.00f, 0.55f, 0.60f, 0.03f, 1.00f },
			// fatigue
			{ 260.0f, 0.40f, 1.20f, 0.48f, 0.45f, 0.05f, 1.10f },
			// tilt
			{ 240.0f, 0.55f, 1.40f, 0.42f, 0.75f, 0.12f, 1.25f },
			// flow
			{ 190.0f, 0.22f, 0.85f, 0.65f, 0.70f, 0.02f, 0.95f },
		};

		constexpr float k_warmup_duration_s = 5.0f * 60.0f;
		constexpr float k_peak_duration_s   = 25.0f * 60.0f;   // ate 30 min
		constexpr float k_tilt_min_s        = 60.0f;           // 1 round
		constexpr float k_tilt_max_s        = 240.0f;          // 4 rounds
		constexpr float k_flow_min_s        = 90.0f;
		constexpr float k_flow_max_s        = 180.0f;
		constexpr float k_death_window_s    = 90.0f;           // 3 deaths <90s = tilt
		constexpr int   k_death_count_tilt  = 3;

		struct state_t
		{
			phase        current{ phase::warmup };
			params       effective{ k_phase_params[ 0 ] };
			float        session_start_s{ -1.0f };
			float        phase_entered_s{ 0.0f };
			float        phase_exit_s{ k_warmup_duration_s };
			// death ring
			std::array<float, 8> death_times{};
			int          death_head{};
			int          death_count{};
			// kills na fase atual (sair de tilt)
			int          kills_in_phase{};
			// semente da sessao (wobble determinista por attach)
			uint32_t     session_seed{ 0 };
			float        last_tick_time_s{ 0.0f };
		};

		state_t& s( )
		{
			static state_t v{};
			return v;
		}

		float wobble( uint32_t key, float period_s, float t_s, float amplitude )
		{
			// noise 1D barato: hash do (key, floor(t/period)) + interp cossenoidal.
			const auto u = t_s / period_s;
			const auto base = static_cast< int64_t >( std::floor( u ) );
			const auto frac = static_cast< float >( u - static_cast< double >( base ) );

			auto h = []( uint32_t k, int64_t i ) {
				auto x = k ^ static_cast< uint32_t >( i * 2654435761u );
				x ^= x >> 16; x *= 0x7feb352du;
				x ^= x >> 15; x *= 0x846ca68bu;
				x ^= x >> 16;
				return ( static_cast< float >( x ) / 4294967295.0f ) * 2.0f - 1.0f;
				};

			const auto a = h( key, base );
			const auto b = h( key, base + 1 );
			const auto t = ( 1.0f - std::cos( frac * 3.14159265f ) ) * 0.5f;
			return ( a * ( 1.0f - t ) + b * t ) * amplitude;
		}

		void apply_wobble( params& p, float t_s, uint32_t seed )
		{
			// +/- 5% por campo, periodos diferentes pra nao batucarem juntos
			p.rt_mean_ms       *= 1.0f + wobble( seed ^ 0x1u, 20.0f, t_s, 0.05f );
			p.rt_sigma         *= 1.0f + wobble( seed ^ 0x2u, 15.0f, t_s, 0.05f );
			p.aim_variance_mul *= 1.0f + wobble( seed ^ 0x3u, 25.0f, t_s, 0.05f );
			p.overshoot_mul    *= 1.0f + wobble( seed ^ 0x4u, 18.0f, t_s, 0.05f );
			p.miss_bias         = std::max( 0.0f, p.miss_bias + wobble( seed ^ 0x5u, 30.0f, t_s, 0.015f ) );
			p.aggression        = std::clamp( p.aggression + wobble( seed ^ 0x6u, 22.0f, t_s, 0.08f ), 0.0f, 1.0f );
		}

		void enter_phase( phase new_phase, float now_s, float duration_s )
		{
			auto& st = s( );
			st.current = new_phase;
			st.phase_entered_s = now_s;
			st.phase_exit_s = now_s + duration_s;
			st.kills_in_phase = 0;
		}

		int recent_deaths( float now_s )
		{
			auto& st = s( );
			auto cnt = 0;
			for ( auto i = 0; i < st.death_count; ++i )
			{
				const auto t = st.death_times[ ( st.death_head + 8 - 1 - i ) % 8 ];
				if ( now_s - t <= k_death_window_s )
					++cnt;
				else
					break;
			}
			return cnt;
		}

		void maybe_transition( float now_s )
		{
			auto& st = s( );

			// deaths acumuladas disparam tilt mesmo fora de timer
			if ( st.current != phase::tilt && recent_deaths( now_s ) >= k_death_count_tilt )
			{
				const auto dur = random::floating( k_tilt_min_s, k_tilt_max_s );
				enter_phase( phase::tilt, now_s, dur );
				return;
			}

			if ( now_s < st.phase_exit_s )
				return;

			switch ( st.current )
			{
			case phase::warmup:
				enter_phase( phase::peak, now_s, k_peak_duration_s );
				break;

			case phase::peak:
				enter_phase( phase::fatigue, now_s, 60.0f * 60.0f ); // fatigue aberto
				break;

			case phase::fatigue:
				// permanece em fatigue; so sai por tilt/flow
				st.phase_exit_s = now_s + 60.0f * 60.0f;
				break;

			case phase::tilt:
				// 2+ kills ja saiu de tilt (ver on_player_kill); timer tambem fecha
				enter_phase( phase::peak, now_s, k_peak_duration_s * 0.5f );
				break;

			case phase::flow:
				enter_phase( phase::peak, now_s, k_peak_duration_s );
				break;
			}
		}

	} // namespace

	void tick( int /*current_tick*/, float current_time_s )
	{
		auto& st = s( );

		if ( st.session_start_s < 0.0f )
		{
			st.session_start_s = current_time_s;
			st.phase_entered_s = current_time_s;
			st.phase_exit_s = current_time_s + k_warmup_duration_s;
			st.current = phase::warmup;
			st.session_seed = static_cast< uint32_t >( random::integer( 1, 2147483646 ) );
		}

		// evita processar o mesmo tempo multiplas vezes (pode acontecer com
		// create_move dupla no mesmo tick de servidor em frames altos)
		if ( std::abs( current_time_s - st.last_tick_time_s ) < 1e-5f )
			return;
		st.last_tick_time_s = current_time_s;

		maybe_transition( current_time_s );

		auto p = k_phase_params[ static_cast< int >( st.current ) ];
		apply_wobble( p, current_time_s - st.session_start_s, st.session_seed );
		st.effective = p;
	}

	phase current_phase( )
	{
		return s( ).current;
	}

	const params& current_params( )
	{
		return s( ).effective;
	}

	void on_player_death( )
	{
		auto& st = s( );
		const auto now = st.last_tick_time_s;
		st.death_times[ st.death_head ] = now;
		st.death_head = ( st.death_head + 1 ) % 8;
		if ( st.death_count < 8 )
			++st.death_count;
	}

	void on_player_kill( )
	{
		auto& st = s( );
		++st.kills_in_phase;
		if ( st.current == phase::tilt && st.kills_in_phase >= 2 )
		{
			enter_phase( phase::peak, st.last_tick_time_s, k_peak_duration_s * 0.5f );
		}
	}

	void on_round_end( )
	{
		auto& st = s( );
		if ( st.current == phase::peak && random::floating( 0.0f, 1.0f ) < 0.05f )
		{
			const auto dur = random::floating( k_flow_min_s, k_flow_max_s );
			enter_phase( phase::flow, st.last_tick_time_s, dur );
		}
	}

	void reset( )
	{
		s( ) = {};
	}

	const char* phase_name( )
	{
		switch ( s( ).current )
		{
		case phase::warmup:  return "warmup";
		case phase::peak:    return "peak";
		case phase::fatigue: return "fatigue";
		case phase::tilt:    return "tilt";
		case phase::flow:    return "flow";
		}
		return "unknown";
	}

	float session_elapsed_s( )
	{
		auto& st = s( );
		if ( st.session_start_s < 0.0f )
			return 0.0f;
		return std::max( 0.0f, st.last_tick_time_s - st.session_start_s );
	}

} // namespace features::combat::humanize::session
