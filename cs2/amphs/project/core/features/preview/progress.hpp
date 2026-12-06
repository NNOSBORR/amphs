#pragma once
#include <chrono>
#include <cstdint>

namespace features::preview::progress {

	using clock = std::chrono::steady_clock;

	inline bool coalesce_edit( bool in_flight, clock::time_point started, clock::time_point now )
	{
		return in_flight && started.time_since_epoch( ).count( ) != 0 &&
			now - started < std::chrono::seconds{ 2 };
	}

	inline bool candidate_expired( bool active, bool promoted, clock::time_point started,
		clock::time_point now, std::uint32_t matched_targets )
	{
		return active && !promoted && started.time_since_epoch( ).count( ) != 0 &&
			now - started >= ( matched_targets ? std::chrono::seconds{ 8 } : std::chrono::seconds{ 3 } );
	}

}
