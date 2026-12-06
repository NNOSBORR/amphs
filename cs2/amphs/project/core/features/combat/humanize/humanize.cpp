#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include "humanize.hpp"

namespace features::combat::humanize {

	namespace {

		bool g_initialized = false;

	} // namespace

	void initialize( )
	{
		if ( g_initialized )
			return;
		session::reset( );
		perception::flush( );
		aim::set_config( {} );
		g_initialized = true;
	}

	void begin_cmd( int current_tick, float current_time_s )
	{
		if ( !g_initialized )
			initialize( );

		// UI oculta (features::k_hide_humanize): config antigo com os toggles
		// ligados nao pode manter a camada rodando sem o usuario ver/desligar.
		if constexpr ( features::k_hide_humanize )
		{
			auto& m = ::settings::g_misc;
			m.humanize_session.value = false;
			m.humanize_perception.value = false;
			m.humanize_aim.value = false;
		}

		// session_state nao olha pro toggle: ele sempre roda (fonte de verdade).
		// Features decidem CONSUMIR ou nao pelos toggles do menu.
		session::tick( current_tick, current_time_s );

		// perception_gate so avanca se ligado (quando off, submit tambem e NOP).
		if ( ::settings::g_misc.humanize_perception.value )
		{
			perception::expire_and_promote( current_tick );
		}

		// aim_physics puxa config do settings se o toggle estiver on
		if ( ::settings::g_misc.humanize_aim.value )
		{
			aim::config c{};
			c.flick_threshold_deg = std::clamp(
				static_cast< float >( ::settings::g_misc.humanize_aim_flick_threshold.value ),
				3.0f, 20.0f );
			c.overshoot_mul = std::clamp(
				static_cast< float >( ::settings::g_misc.humanize_aim_overshoot.value ) / 100.0f,
				0.0f, 2.0f );
			c.tremor_mul = std::clamp(
				static_cast< float >( ::settings::g_misc.humanize_aim_tremor.value ) / 100.0f,
				0.0f, 1.5f );
			c.flick_duration_mul = std::clamp(
				static_cast< float >( ::settings::g_misc.humanize_aim_duration.value ) / 100.0f,
				0.5f, 2.0f );
			c.tracking_kp = 35.0f;
			c.max_accel_deg_s2 = 8000.0f;

			// multiplicador do smooth vem do apply_aimbot (aim::set_user_smooth,
			// com o slider do grupo efetivo); aqui so preserva
			c.user_smooth_mul = aim::get_config( ).user_smooth_mul;

			aim::set_config( c );
		}
	}

	void end_cmd( )
	{
		// reservado pra telemetria interna
	}

	resolved_params resolve_params( )
	{
		const auto& sp = session::current_params( );

		resolved_params out{};
		out.rt_mean_ms       = sp.rt_mean_ms;
		out.rt_sigma         = sp.rt_sigma;
		out.aim_variance_mul = sp.aim_variance_mul;
		out.overshoot_mul    = sp.overshoot_mul;
		out.miss_bias        = sp.miss_bias;

		// Override manual (settings) se o usuario preencheu um RT base
		const auto override_rt = ::settings::g_misc.humanize_rt_base.value;
		if ( override_rt > 0 && ::settings::g_misc.humanize_session.value )
		{
			out.rt_mean_ms = static_cast< float >( override_rt );
		}

		return out;
	}

} // namespace features::combat::humanize
