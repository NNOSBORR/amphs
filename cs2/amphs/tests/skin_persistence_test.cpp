#include <core/features/changer/refresh_state.hpp>
#include <cassert>
#include <iostream>
#include <limits>

using namespace features::changer;
using namespace std::chrono_literals;

int main( )
{
	life_state life;
	assert( life.observe( 0x10000, 3, 10.f ) );
	life.acknowledge( );
	assert( !life.observe( 0x10000, 3, 10.f ) && !life.pending( ) );
	// Respawn reuses the pawn; no dead frame needs to have been observed.
	assert( life.observe( 0x10000, 3, 20.f ) && life.pending( ) );
	// An application that was deferred/failed stays required on the next frame.
	assert( !life.observe( 0x10000, 3, 20.f ) && life.pending( ) );
	life.acknowledge( );
	// Equal glove settings on both teams still require the new team's bodygroup.
	assert( life.observe( 0x10000, 2, 20.f ) && life.pending( ) );
	life.acknowledge( );
	assert( !life.observe( 0x10000, 2, std::nullopt ) );
	assert( !life.observe( 0x10000, 2, std::numeric_limits<float>::quiet_NaN( ) ) );
	assert( !life.pending( ) );
	assert( life.observe( 0x20000, 2, 20.f ) );
	life.acknowledge( );
	life.reset( ); // Death or map shutdown, including an unavailable spawn field.
	assert( life.observe( 0x20000, 2, std::nullopt ) );
	life.acknowledge( );
	assert( !life.observe( 0x20000, 2, 20.f ) );
	assert( life.observe( 0x20000, 2, 30.f ) );

	material_refresh material;
	const auto start = material_refresh::clock::time_point{};
	assert( material.request( start, true, true ) );
	material.complete( start );
	// Reproduce the disappearing-skin case: identity is overwritten 50 ms after
	// rebuilding. Stamping repairs it before the 300 ms cooldown has elapsed.
	assert( !material.request( start + 50ms, false, true ) );
	assert( material.pending );
	assert( !material.request( start + 100ms, false, false ) );
	assert( material.pending ); // Cache/fields now match, material still needs work.
	assert( !material.request( start + 299ms, false, false ) );
	assert( material.request( start + 300ms, false, false ) );
	material.complete( start + 300ms );
	assert( !material.pending );
	// Stable weapons never rebuild on a timer alone.
	assert( !material.request( start + 10s, false, false ) );
	// A changed paint/cosmetic setting takes effect even inside the cooldown.
	assert( material.request( start + 310ms, true, false ) );
	material.complete( start + 310ms );
	// Repeated identity overwrites are bounded by the rebuild cooldown.
	int rebuilds = 0;
	for ( int ms = 320; ms <= 1310; ms += 10 )
	{
		const auto now = start + std::chrono::milliseconds( ms );
		if ( material.request( now, false, true ) )
		{
			++rebuilds;
			material.complete( now );
		}
	}
	assert( rebuilds == 3 );
	std::cout << "Skin persistence: lifecycle and deferred material regression tests passed.\n";
}
