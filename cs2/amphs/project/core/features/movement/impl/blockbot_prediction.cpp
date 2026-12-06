#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <protection/game_addresses.hpp>

#include "../blockbot_prediction.hpp"

namespace features::movement::detail {

	// Engine half of the lead time. Same sources the combat lag-comp code uses:
	//  - interp : get_interp_amount(local_pawn) (seconds; shared.cpp snapshot()).
	//  - latency: net channel vfunc 10, flow 0 (shared.cpp record::is_valid);
	//             falls back to the local controller's m_iPing (ms) when the
	//             net channel is not available.
	float blockbot_lead_time( )
	{
		const auto local = systems::g_local.get( );
		float interp = -1.0f, latency = -1.0f;

		// memory::call returns 0.0f for a null address, which would read as a
		// valid interp of 0: check the pattern ourselves and leave it unavailable.
		if ( const auto get_interp = PATTERN( patterns::get_interp_amount ); get_interp && local.pawn )
			interp = memory::call<float>( get_interp, local.pawn );

		if ( const auto net_channel = memory::call<std::uintptr_t>( PATTERN( patterns::get_net_channel ), 0, 0 ) )
			latency = memory::call_vfunc<float>( net_channel, 10, 0 );

		if ( !( std::isfinite( latency ) && latency >= 0.0f ) && local.controller )
		{
			if ( const auto ping = memory::safe_read<std::uint32_t>( local.controller + SCHEMA( "CCSPlayerController", "m_iPing"_hash ) );
				ping && *ping < 2000u )
				latency = static_cast< float >( *ping ) * 0.001f;
		}

		return blockbot_compose_lead_time( interp, latency, cstypes::tick_interval );
	}

} // namespace features::movement::detail
