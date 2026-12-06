#pragma once

#include <algorithm>
#include <cmath>

namespace features::movement::detail {

    // Four slots remain for the landing jump pair, analog sync and a late action.
    inline constexpr int movement_step_limit = 28;
    inline constexpr int time_quanta = 64;

    struct subtick_schedule
    {
        int start{};
        int count{};

        [[nodiscard]] float when( int index ) const
        {
            return static_cast<float>( start + index * ( time_quanta - start ) / ( count + 1 ) ) / time_quanta;
        }
    };

    [[nodiscard]] inline subtick_schedule make_subtick_schedule( float last_when, int existing )
    {
        if ( !std::isfinite( last_when ) || last_when < 0.0f || last_when >= 1.0f
            || existing < 0 || existing >= movement_step_limit )
            return {};

        const auto start = static_cast<int>( std::ceil( last_when * time_quanta ) );
        return { start, std::max( 0, std::min( { 16, movement_step_limit - existing, time_quanta - start - 1 } ) ) };
    }
}
