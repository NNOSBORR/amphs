#include <pch/pch.hpp>
#include <utilities/random/random.hpp>
#include "aim_physics.hpp"
#include "session_state.hpp"

namespace features::combat::humanize::aim {

	namespace {

		config& cfg( )
		{
			static config v{};
			return v;
		}

		// Diferenca angular menor-caminho (-180..180).
		float wrap180( float a )
		{
			a = std::fmod( a + 180.0f, 360.0f );
			if ( a < 0.0f ) a += 360.0f;
			return a - 180.0f;
		}

		// Minimum-jerk 5a ordem: 10t^3 - 15t^4 + 6t^5. Perfil kinematico que
		// humanos geram em movimentos balisticos (literatura motora).
		float mj( float t )
		{
			t = std::clamp( t, 0.0f, 1.0f );
			const auto t3 = t * t * t;
			const auto t4 = t3 * t;
			const auto t5 = t4 * t;
			return 10.0f * t3 - 15.0f * t4 + 6.0f * t5;
		}

	} // namespace

	void set_config( const config& c )
	{
		cfg( ) = c;
	}

	const config& get_config( )
	{
		return cfg( );
	}

	void set_user_smooth( int legit_smooth_1_100 )
	{
		// smooth/10: 10 -> 1 (Kp cheio), 60 -> 6, 100 -> 10. O mapa antigo
		// (0.5..2.5) deixava o tracking em ~22%/tick ate no smooth 100 e a
		// mira grudava em qualquer valor do slider.
		const auto sm = std::clamp( legit_smooth_1_100, 1, 100 );
		cfg( ).user_smooth_mul = std::max( 0.3f, static_cast< float >( sm ) / 10.0f );
	}

	float min_jerk_profile( float t )
	{
		return mj( t );
	}

	float estimate_flick_duration( float distance_deg )
	{
		// Lei de Fitts simplificada: duracao ~ a + b*log2(distancia).
		// Em CS a mao do jogador pro mouse opera na faixa 100-400ms pra flicks
		// de 10-90 graus. Calibragem empirica abaixo.
		const auto d = std::clamp( distance_deg, 1.0f, 180.0f );
		const auto base = 0.090f;                                          // minimo
		const auto gain = 0.045f * std::log2( 1.0f + d / 2.0f );          // escala
		return ( base + gain ) * cfg( ).flick_duration_mul;
	}

	step_result step( state& st,
	                  float current_pitch, float current_yaw,
	                  float target_pitch,  float target_yaw,
	                  float distance_deg,  float dt_s )
	{
		step_result out{};
		out.next_pitch = current_pitch;
		out.next_yaw   = current_yaw;

		if ( dt_s <= 0.0f )
			dt_s = 0.015625f;
		if ( dt_s > 0.100f )
			dt_s = 0.100f;
		st.last_dt_s = dt_s;

		const auto delta_pitch = wrap180( target_pitch - current_pitch );
		const auto delta_yaw   = wrap180( target_yaw   - current_yaw );

		const auto& c = cfg( );
		const auto& sp = session::current_params( );

		// Dead-zone: dentro desta distancia a mira "esta no alvo". So aplica
		// tremor; isso evita o P-controller rastejar eternamente em delta de
		// decimo de grau e simula a mao real que para no alvo.
		constexpr auto k_dead_zone_deg = 0.08f;
		if ( distance_deg < k_dead_zone_deg )
		{
			st.in_flick = false;
			st.velocity_x *= 0.4f;
			st.velocity_y *= 0.4f;
			out.settled = true;

			// so o tremor, pra nao ficar perfeitamente estatico
			const auto freq = 2.0f + random::floating( 0.0f, 6.0f );
			st.tremor_phase += freq * dt_s * 2.0f * 3.14159265f;
			if ( st.tremor_phase > 1000.0f ) st.tremor_phase -= 1000.0f;
			st.tremor_env = st.tremor_env * 0.92f + random::floating( 0.0f, 1.0f ) * 0.08f;
			const auto amp = 0.08f * c.tremor_mul * sp.aim_variance_mul * st.tremor_env;
			out.next_pitch = current_pitch + std::sin( st.tremor_phase ) * amp * 0.5f;
			out.next_yaw   = current_yaw   + std::cos( st.tremor_phase * 1.37f ) * amp;
			return out;
		}

		// Reset de flick se o alvo PULOU (switch de player): distancia saltou
		// bastante em relacao ao que o flick estava executando. Evita que um
		// flick velho "continue" acelerando num alvo novo.
		if ( st.in_flick )
		{
			const auto jump = std::abs( distance_deg - st.flick_start_dist );
			if ( jump > 15.0f )
			{
				st.in_flick = false;
				st.velocity_x = 0.0f;
				st.velocity_y = 0.0f;
			}
		}

		float move_pitch = 0.0f;
		float move_yaw   = 0.0f;

		// Efeito do slider "smooth" do legit (set_user_smooth: smooth/10).
		// Divide o Kp do tracking; a duracao do flick escala com a raiz
		// (smooth 100 = flick ~3x mais longo, nao 10x).
		const auto user_mul = std::clamp( c.user_smooth_mul, 0.3f, 10.0f );

		if ( distance_deg >= c.flick_threshold_deg )
		{
			// FLICK: perfil minimum-jerk.
			if ( !st.in_flick )
			{
				st.in_flick = true;
				st.flick_t = 0.0f;
				st.flick_start_dist = distance_deg;
				st.flick_start_x = current_pitch;
				st.flick_start_y = current_yaw;
				st.flick_duration_s = estimate_flick_duration( distance_deg ) * std::sqrt( user_mul );
			}

			const auto inv_dur = 1.0f / std::max( st.flick_duration_s, 1e-3f );
			const auto prev_t = st.flick_t;
			st.flick_t = std::min( 1.05f, st.flick_t + dt_s * inv_dur );
			const auto progress_now  = mj( std::clamp( st.flick_t, 0.0f, 1.0f ) );
			const auto progress_prev = mj( std::clamp( prev_t,       0.0f, 1.0f ) );
			// delta e o que FALTA (nao o total do inicio): o passo do perfil vira
			// fracao do restante. Multiplicar o restante direto por dstep fazia
			// o flick andar so ~60% do caminho e o resto cair no tracking
			const auto dstep = ( progress_now - progress_prev ) / std::max( 1.0f - progress_prev, 1e-3f );

			auto overshoot = 1.0f;
			if ( st.flick_t > 0.85f && st.flick_t < 1.05f )
			{
				overshoot = 1.0f + 0.08f * c.overshoot_mul * sp.overshoot_mul;
			}

			move_pitch = delta_pitch * dstep * overshoot;
			move_yaw   = delta_yaw   * dstep * overshoot;

			if ( st.flick_t >= 1.0f )
			{
				out.overshot = true;
				st.in_flick = false;
			}
		}
		else
		{
			// TRACKING: P-controller com Kp maior pra convergir rapido.
			st.in_flick = false;
			const auto kp = ( c.tracking_kp / user_mul ) * ( 1.0f + random::normal( 0.0f, 0.08f ) );
			const auto want_vel_pitch = delta_pitch * kp;
			const auto want_vel_yaw   = delta_yaw   * kp;

			const auto accel_max = c.max_accel_deg_s2 * dt_s;
			st.velocity_x += std::clamp( want_vel_pitch - st.velocity_x, -accel_max, accel_max );
			st.velocity_y += std::clamp( want_vel_yaw   - st.velocity_y, -accel_max, accel_max );

			move_pitch = st.velocity_x * dt_s;
			move_yaw   = st.velocity_y * dt_s;

			// Nao atravessar o alvo: se o passo passaria do delta, satura
			// (evita oscilacao sobre o alvo quando o alvo esta parado).
			if ( std::signbit( move_pitch ) == std::signbit( delta_pitch ) && std::abs( move_pitch ) > std::abs( delta_pitch ) )
			{
				move_pitch = delta_pitch;
				st.velocity_x *= 0.3f;
			}
			if ( std::signbit( move_yaw ) == std::signbit( delta_yaw ) && std::abs( move_yaw ) > std::abs( delta_yaw ) )
			{
				move_yaw = delta_yaw;
				st.velocity_y *= 0.3f;
			}
		}

		// Settle tremor: senoide 2-8Hz com envelope AR(1) (nao-constante).
		// So aplica quando "quase parado" (velocidade do movimento planejado
		// pequena), igual mao real descansando no mouse.
		const auto moving_fast = ( std::abs( move_pitch ) + std::abs( move_yaw ) ) > 0.5f;
		if ( !moving_fast )
		{
			const auto freq = 2.0f + random::floating( 0.0f, 6.0f );
			st.tremor_phase += freq * dt_s * 2.0f * 3.14159265f;
			if ( st.tremor_phase > 1000.0f ) st.tremor_phase -= 1000.0f;

			// AR(1) envelope: resposta lenta a variacoes
			const auto target_env = random::floating( 0.0f, 1.0f );
			st.tremor_env = st.tremor_env * 0.92f + target_env * 0.08f;

			const auto tremor_amp = 0.10f * c.tremor_mul * sp.aim_variance_mul * st.tremor_env;
			const auto tx = std::sin( st.tremor_phase ) * tremor_amp;
			const auto ty = std::cos( st.tremor_phase * 1.37f ) * tremor_amp;
			move_pitch += tx * 0.5f;
			move_yaw   += ty;
		}

		out.next_pitch = current_pitch + move_pitch;
		out.next_yaw   = current_yaw   + move_yaw;
		out.settled    = ( std::abs( delta_pitch ) + std::abs( delta_yaw ) ) < 0.1f;

		return out;
	}

} // namespace features::combat::humanize::aim
