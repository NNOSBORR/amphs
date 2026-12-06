#pragma once
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>

namespace features::preview {

    inline std::uint64_t next_material_generation() {
        static std::atomic_uint64_t generation{0};
        return generation.fetch_add(1,std::memory_order_relaxed)+1;
    }

	// Native composite cache keys do not contain our injected colors. Give each
	// sampled tint edit a distinct preview-only wear key. This never changes the
	// saved wear or live weapon. At most 0.004 wear difference, including wear=1.
	inline float material_key_wear( float wear, std::uint64_t generation )
	{
		wear = std::isfinite( wear ) ? std::clamp( wear, .0001f, 1.f ) : .0001f;
		if ( !generation ) return wear;
		const auto original = std::bit_cast<std::uint32_t>( wear );
		auto base = original & 0xffff0000u;
		if ( base < std::bit_cast<std::uint32_t>( .0001f ) ) base += 0x10000u;
		if ( base >= std::bit_cast<std::uint32_t>( 1.f ) ) base -= 0x10000u;
		// Spread samples across the allowed range; 40507 is coprime to both
		// 65535 and 65536, preserving uniqueness with or without a skipped wear.
		const auto sample = generation * 40507ull;
		auto low = static_cast<std::uint32_t>( sample & 0xffffu );
		if ( base == ( original & 0xffff0000u ) )
		{
			low = static_cast<std::uint32_t>( ( sample - 1 ) % 65535u );
			if ( low >= ( original & 0xffffu ) ) ++low;
		}
		const auto bits = base | low;
		return std::bit_cast<float>( bits );
	}

}
