#pragma once

// Used only on the create-move thread; never retain engine pointers across ticks.
namespace features::movement::detail {

    [[nodiscard]] inline bool finite_vector( const math::vector3& v )
    {
        return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
    }

    struct contact_probe
    {
        std::uintptr_t services{};
        systems::tracing::bbox_collision bbox{};
        systems::tracing::player_movement_filter filter{};
        float gravity{};
        float standable{};
        std::uintptr_t pawn{};
        std::uintptr_t trace_mask{};

        [[nodiscard]] systems::tracing::result trace( const math::vector3& start, const math::vector3& end ) const
        {
            return systems::g_tracing.trace_player_bbox( start, end, bbox, filter, services );
        }

        // Thin downward probe for "is there still floor here?".
        //
        // It deliberately does NOT use the player hull: a 32x32x72 box swept
        // sideways at a ledge lip overlaps the ledge in most directions and
        // reports all_solid whenever it starts inside nearby geometry, so a
        // hull-based side scan can never see a corner on a real map.
        [[nodiscard]] bool ground_below( const math::vector3& at, float depth ) const
        {
            if ( !finite_vector( at ) || !std::isfinite( depth ) || depth <= 0.0f )
                return true;
            const math::vector3 mins{ -2.0f, -2.0f, 0.0f };
            const math::vector3 maxs{ 2.0f, 2.0f, 2.0f };
            const auto end = at + math::vector3{ 0.0f, 0.0f, -depth };
            const auto hit = systems::g_tracing.trace_hull( at, end, mins, maxs, pawn, trace_mask, 4 );
            // Unknown or degenerate answers count as "floor": they must never be
            // the reason an edge is reported where there is none.
            if ( !std::isfinite( hit.fraction ) || hit.all_solid )
                return true;
            return hit.fraction < 1.0f;
        }

        [[nodiscard]] bool landing( const systems::prediction::state& state, systems::tracing::result* observed = nullptr ) const
        {
            if ( state.networked_velocity.z > 0.0f )
                return false;
            auto end = state.networked_origin + state.networked_velocity * cstypes::tick_interval;
            end.z -= gravity * cstypes::tick_interval * cstypes::tick_interval * 0.5f + 2.0f;
            const auto hit = trace( state.networked_origin, end );
            if ( observed ) *observed = hit;
            // Yield on a solid/invalid result too: no speculative steering there.
            return hit.all_solid || !std::isfinite( hit.fraction )
                || ( hit.fraction >= 0.0f && hit.fraction < 1.0f && hit.normal.z >= standable );
        }
    };

    [[nodiscard]] inline std::optional<contact_probe> make_contact_probe( std::uintptr_t pawn, const char** failure = nullptr )
    {
        const auto fail = [failure]( const char* reason ) -> std::optional<contact_probe> {
            if ( failure ) *failure = reason;
            return std::nullopt;
        };
        if ( failure ) *failure = "ok";
        if ( !pawn || !PATTERN( patterns::trace_hull ) || !PATTERN( patterns::trace_filter_set_collision ) )
            return fail( "trace-patterns" );
        const auto services = memory::safe_read<std::uintptr_t>( pawn + SCHEMA( "C_BasePlayerPawn", "m_pMovementServices"_hash ) );
        if ( !services || !*services )
            return fail( "movement-services" );
        const auto collision = pawn + SCHEMA( "C_BaseModelEntity", "m_Collision"_hash );
        const auto mins = memory::safe_read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMins"_hash ) );
        const auto maxs = memory::safe_read<math::vector3>( collision + SCHEMA( "CCollisionProperty", "m_vecMaxs"_hash ) );
        const auto gravity_scale = memory::safe_read<float>( pawn + SCHEMA( "C_BaseEntity", "m_flGravityScale"_hash ) );
        if ( !mins || !maxs || !gravity_scale || !finite_vector( *mins ) || !finite_vector( *maxs )
            || mins->x >= maxs->x || mins->y >= maxs->y || mins->z >= maxs->z
            || maxs->x - mins->x > 128.0f || maxs->y - mins->y > 128.0f || maxs->z - mins->z > 128.0f
            || !std::isfinite( *gravity_scale ) || *gravity_scale < 0.0f || *gravity_scale > 10.0f )
            return fail( "hull-or-gravity-scale" );

        // Same movement-filter layout as bunnyhop, but validate before following.
        const auto owner = memory::safe_read<std::uintptr_t>( *services + 56 );
        if ( !owner || *owner != pawn )
            return fail( "movement-owner" );
        const auto mask = memory::safe_read<std::uintptr_t>( *owner + 0xd50 );
        const auto flags = memory::safe_read<std::uint32_t>( *owner + SCHEMA( "C_BaseEntity", "m_fFlags"_hash ) );
        const auto gravity_var = CONVAR( "sv_gravity" );
        const auto standable_var = CONVAR( "sv_standable_normal" );
        if ( !mask || !flags || !gravity_var || !standable_var )
            return fail( "mask-or-convars" );
        const auto gravity = gravity_var->get<float>( ) * *gravity_scale;
        const auto standable = standable_var->get<float>( );
        if ( !std::isfinite( gravity ) || gravity <= 0.0f || gravity > 10000.0f
            || !std::isfinite( standable ) || standable <= 0.0f || standable > 1.0f )
            return fail( "gravity-or-standable" );
        const auto movement_mask = *mask | ( ( *flags & 0x10 ) ? 0x20ull : 0ull );
        return contact_probe{ *services, { *mins, *maxs },
            systems::g_tracing.make_player_movement_filter( pawn, movement_mask, 11 ),
            gravity, standable, pawn, movement_mask };
    }
}
