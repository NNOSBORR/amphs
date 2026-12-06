#pragma once
#include <algorithm>

namespace features::changer::cosmetics {

	// During the 120 ms native attachment delay only the charm ID is deliberately
	// zero. All sticker attributes and charm position/seed must still match.
	template <typename Desired, typename Live, typename IsOwned>
	bool attributes_match( const Desired& desired, const Live& live, IsOwned owned, bool pending_keychain )
	{
		for ( const auto& entry : desired )
		{
			const auto it = live.find( entry.definition );
			if ( it == live.end( ) ) return false;
			if ( it->second != entry.bits &&
				!( pending_keychain && entry.definition == 299 && it->second == 0 ) ) return false;
		}
		for ( const auto& [definition, bits] : live )
		{
			if ( owned( definition ) && !std::any_of( desired.begin( ), desired.end( ),
				[definition]( const auto& entry ) { return entry.definition == definition; } ) ) return false;
		}
		return true;
	}

}
