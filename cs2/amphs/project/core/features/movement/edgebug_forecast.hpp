#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <type_traits>
#include "pixel_surf_prediction.hpp"

namespace features::movement::detail {

    // The slipping window. An edgebug IS this: the corner clip zeroes vertical
    // velocity during the move, and the half-gravity step that closes the tick
    // leaves vz at sv_gravity/64/2 = -6.25 while the player is still airborne.
    // Landing instead sets FL_ONGROUND and vz to 0, so the window separates the
    // two without needing any lip geometry at all.
    //
    // Bounds taken from a working implementation; -6.25 sits inside them, and
    // the spread absorbs gravity scale and surface-friction variation.
    inline constexpr float slip_velocity_lower = -8.293333f;
    inline constexpr float slip_velocity_upper = -5.628950f;

    // The reference looks a full second ahead (radius 64). Each free-fall tick
    // costs one trace here and only a clipped tick adds a support probe, so the
    // usual cost is far below the worst case.
    inline constexpr int slip_horizon = 64;

    // Shared ceiling across both passes. Measured 129 traces in a single tick
    // before this existed; pixel surf holds itself to 96 for the same reason.
    inline constexpr int slip_trace_budget = 96;

    // A slip the player reaches on their own needs no help, and stepping in
    // late would only move the feet off the corner. Only treat that as settled
    // when it is imminent; further out it is still a forecast.
    inline constexpr int slip_commit_ticks = 4;

    // How far out a ducked slip may still be acted on. This is NOT a hold
    // length: the decision is re-made every tick against the live hull, so a
    // path that drifts releases the duck on the next tick by itself. It was 16
    // back when the duck was latched blind for N ticks, and kept filtering after
    // that latch was removed - telemetry then showed the real opportunities
    // sitting at 17-25 ticks, rejected as slip-pending by a bound that no longer
    // guarded anything. Half a second, matched to what the fall actually offers.
    inline constexpr int slip_commit_horizon = 32;

    // CS2 standing hull is 72 tall, ducked 54. Ducking in the air lifts the feet
    // by the difference, which is what the second pass simulates.
    inline constexpr float duck_hull_height = 54.0f;

    // Padding the window accepts on either side, in u/s. The bounds above come
    // from a working implementation and are deliberately tight; this exists so a
    // map with an unusual gravity scale can be widened without editing them, and
    // defaults to zero so the shipped behaviour is unchanged.
    inline constexpr float slip_window_max_pad = 4.0f;

    [[nodiscard]] inline bool in_slip_window( float vz, float pad = 0.0f )
    {
        if ( !std::isfinite( vz ) )
            return false;
        const auto padding = std::clamp( std::isfinite( pad ) ? pad : 0.0f, 0.0f, slip_window_max_pad );
        return vz >= slip_velocity_lower - padding && vz <= slip_velocity_upper + padding;
    }

    // Air acceleration for the forecast, so a pass can ask "where would I land if
    // I held THIS strafe input". Zero wish_dir means "no input", which is the
    // ballistic sweep the feature has always run.
    //
    // Same rule the engine applies once per tick: cap the wish speed, add at most
    // the missing speed along the wish direction. airstrafe.cpp halves its gain
    // because it splits the tick into 28 substeps; a per-tick step does not.
    struct air_input
    {
        math::vector3 wish_dir{};
        float accelerate{};
        float max_wishspeed{ 30.0f };
        float max_speed{};
        float friction{ 1.0f };
        float duration{ 1.0f }; // Active fraction; remainder coasts with neutral input.

        [[nodiscard]] bool active( ) const
        {
            return surf_finite( wish_dir )
                && ( std::fabs( wish_dir.x ) > 0.0001f || std::fabs( wish_dir.y ) > 0.0001f )
                && std::isfinite( accelerate ) && accelerate > 0.0f
                && std::isfinite( max_speed ) && max_speed > 0.0f
                && std::isfinite( max_wishspeed ) && max_wishspeed > 0.0f
                && std::isfinite( friction ) && friction >= 0.0f;
        }

        // CS2 AirAccelerate splits acceleration around TryPlayerMove. The
        // first half moves/clips this command; the remainder is added to the
        // resulting velocity afterwards (not re-clipped). Verified against
        // client.dll 2026-10-03: AirAccelerate RVA 0x8bfc80 and deferred add
        // RVA 0x8e1b9b. Returning the deferred delta makes this order explicit.
        [[nodiscard]] math::vector3 apply_before_move(math::vector3& velocity,float dt) const {
            if(!active() || !std::isfinite(dt) || dt<=0.f) return {};
            const float add=std::min(max_speed,max_wishspeed)-surf_dot(velocity,wish_dir);
            if(add<=0.f || !std::isfinite(add)) return {};
            const float full=accelerate*max_speed*dt*friction;
            if(!std::isfinite(full) || full<=0.f) return {};
            const float before=std::min(add,full*.5f);
            const float after=std::min(add,full)-before;
            velocity=velocity+wish_dir*before;
            return wish_dir*after;
        }

        void apply( math::vector3& velocity, float dt ) const
        {
            if ( !active( ) || !std::isfinite( dt ) || dt <= 0.0f )
                return;

            const auto capped = std::fmin( max_speed, max_wishspeed );
            const auto current = velocity.x * wish_dir.x + velocity.y * wish_dir.y;
            const auto add = capped - current;
            if ( add <= 0.0f )
                return;

            const auto gain = std::fmin( accelerate * max_speed * dt * friction, add );
            if ( !std::isfinite( gain ) || gain <= 0.0f )
                return;

            velocity.x += wish_dir.x * gain;
            velocity.y += wish_dir.y * gain;
        }
    };

    inline constexpr float native_move_epsilon=.03125f;
    [[nodiscard]] inline math::vector3 native_move_clip(math::vector3 velocity,math::vector3 normal) {
        // TryPlayerMove 0x1808e904b / 0x1808e9111, matching installed
        // client SHA256 d7db25d4...35ba89b9: bias outward by 1/32 u/s.
        return velocity+normal*(std::max(-surf_dot(velocity,normal),0.f)+native_move_epsilon);
    }

    struct slip_forecast
    {
        bool hit{};        // vz enters the slipping window inside the horizon
        bool landed{};     // the path resolves into an ordinary landing first
        int ticks{};       // ticks until whichever of those happened
        float vz{};        // vertical velocity at that point
        int traces{};
        math::vector3 position{}; // where the path stopped, for the readout only
        std::array<math::vector3,slip_horizon+1> path{};
        int path_count{};
        math::vector3 contact_position{}, contact_normal{};
        bool contact_valid{};
        math::vector3 first_gain{}; // horizontal air-accel velocity change of tick 1
        // Pixel Surf v20 (only with a slip_hold_rule): the hull is HELD in the
        // air - a clip arrested the fall, there is no standable support under
        // it (same trace as the sweep), and vz stays near zero on `required`
        // consecutive ticks. hold_tick is the first tick of that run.
        bool held{};
        int hold_tick{}, hold_count{};
        math::vector3 hold_position{}, hold_normal{};
    };

    // Pixel Surf v20: what counts as a held (pixel) tick in the forecast.
    // A held pixel ends every tick at about -gravity*dt/2 (-6.25): the clip
    // zeroes vz during the move and the closing half-gravity is all that is
    // left. Rising slightly out of a chamfer clip (+) is a hold as well.
    struct slip_hold_rule
    {
        int required{ 2 };   // consecutive held ticks that make a pixel hold
        float pad{ 2.0f };   // extra u/s below -gravity*dt/2
    };
    [[nodiscard]] inline bool in_hold_window( float vz, float gravity, float pad = 2.0f )
    {
        if ( !std::isfinite( vz ) || !std::isfinite( gravity ) || gravity <= 0.0f )
            return false;
        const float half = gravity * ( 1.0f / 64.0f ) * 0.5f;
        return vz >= -half - std::clamp( std::isfinite( pad ) ? pad : 0.0f, 0.0f, 8.0f ) && vz <= half;
    }

    // Forward-simulate the fall and watch vz, instead of trying to recognise a
    // corner from geometry. This mirrors how a working edgebug decides: run the
    // movement ahead N ticks and ask whether the slipping window is reached -
    // once with the feet where they are, once with them raised by a duck.
    //
    // The reference does it by calling the engine's RunCommand on the live pawn.
    // That needs full save/restore of player state and 100+ engine simulations a
    // frame, so this keeps the codebase's bounded geometric sweep (same collision
    // clipping as forecast_surf) and only borrows the decision rule.
    // How far the feet are raised at a given tick of the forecast. CS2 does NOT
    // snap the hull: m_flDuckAmount ramps towards 1 at m_flDuckSpeed per second,
    // and jumpbug in this codebase already compensates the same way. Modelling
    // it as instantaneous made the whole ducked pass a lie - committing 16 ticks
    // out gave the ramp time but the path had drifted, committing 2 ticks out
    // kept the path but the hull had barely moved, and neither produced a slip.
    struct duck_ramp
    {
        float rise{};    // full raise in units, 0 for the standing pass
        float amount{};  // m_flDuckAmount now, 0..1
        float speed{};   // m_flDuckSpeed, fraction per second
        // v19: commands before the duck is pressed (0 = this command). A
        // delayed plan only steers now; the duck itself is pressed by a later
        // command whose own search finds the same contact with delay 0.
        int delay{};

        [[nodiscard]] float offset_at( int tick ) const
        {
            if ( rise <= 0.0f ) return 0.0f;
            const auto ducking = std::max( 0, tick - std::max( 0, delay ) );
            const auto fraction = std::clamp(
                amount + speed * ( static_cast< float >( ducking ) / 64.0f ), 0.0f, 1.0f );
            // rise is the REMAINING difference from the live hull, whose origin
            // already reflects amount. Do not teleport it again at tick zero.
            const auto remaining = 1.0f - std::clamp(amount, 0.0f, 1.0f);
            return remaining > 0.f ? rise * std::clamp((fraction-amount)/remaining, 0.f, 1.f) : 0.f;
        }
    };

    // `air` and `window_pad` default to "off", so a call that leaves them out
    // runs exactly the ballistic sweep this function has always run.
    template<class Trace, class SupportTrace, class Controller=std::nullptr_t>
    slip_forecast forecast_slip( math::vector3 origin, math::vector3 velocity, float gravity,
        float standable, const duck_ramp& duck, int max_ticks, int trace_budget,
        Trace&& trace, SupportTrace&& support_trace, const air_input& air = {},
        float window_pad = 0.0f, Controller controller=nullptr, const slip_hold_rule* hold=nullptr )
    {
        slip_forecast out{};
        constexpr float dt = 1.0f / 64.0f;
        if ( !surf_finite( origin ) || !surf_finite( velocity )
            || !std::isfinite( gravity ) || gravity <= 0.0f
            || !std::isfinite( duck.rise ) || !std::isfinite( duck.amount )
            || !std::isfinite( duck.speed ) || !std::isfinite(standable)
            || standable <= 0.f || standable > 1.f
            || !std::isfinite(air.duration) || air.duration <= 0.f || air.duration > 1.f )
            return out;

        auto applied = duck.offset_at( 0 );
        origin.z += applied;
        out.path[out.path_count++]=origin;

        for ( int tick = 1; tick <= std::clamp(max_ticks,0,slip_horizon); ++tick )
        {
            if ( out.traces >= trace_budget )
                return out;
            // Raise the feet by however much the hull actually rose this tick.
            const auto target = duck.offset_at( tick );
            origin.z += target - applied;
            applied = target;
            auto tick_air=air;
            if constexpr (!std::is_same_v<Controller,std::nullptr_t>) tick_air=controller(tick,origin,velocity);
            if(!std::isfinite(tick_air.duration) || tick_air.duration<=0.f || tick_air.duration>1.f) return out;
            velocity.z -= gravity * dt * 0.5f;
            auto clipped = false;
            bool arrested = false;
            // Hold mode: any clip that slows the fall (the edgebug rule above
            // needs entering vz below -gravity*dt/2, which a held pixel that
            // rose a little out of a chamfer clip does not reach).
            bool slowed = false;
            math::vector3 slowed_normal{};
            const int segments = tick_air.duration < 1.f ? 2 : 1;
            for (int segment=0; segment<segments; ++segment) {
            auto remaining = dt * (segment == 0 ? tick_air.duration : 1.f-tick_air.duration);
            math::vector3 deferred{};
            if (segment == 0) {
                const auto before=velocity;
                deferred=tick_air.apply_before_move(velocity,remaining);
                if(tick==1) out.first_gain={velocity.x+deferred.x-before.x,velocity.y+deferred.y-before.y,0.f};
            }
            std::array<math::vector3,4> planes{};
            int plane_count=0;
            float progressed=0.f;
            const float initial_speed=std::max(1.f,std::sqrt(surf_dot(velocity,velocity)));
            for ( int bump = 0; bump < 4 && remaining > 0.0000001f; ++bump )
            {
                if (out.traces >= trace_budget) return out;
                auto end = origin + velocity * remaining;
                // The native mover separates the next endpoint from a single
                // contact plane by 1/32 unit (0x1808e8c92). Trace the displaced
                // segment, not the mathematical tangent inside the wall skin.
                if(plane_count==1) end=end+planes[0]*native_move_epsilon;
                ++out.traces;
                const auto hit = [&] {
                    if constexpr (requires { trace(origin,end,applied); }) return trace(origin,end,applied);
                    else return trace(origin,end);
                }();
                if ( hit.all_solid || !std::isfinite( hit.fraction )
                    || hit.fraction < 0.0f || hit.fraction > 1.0f )
                    return out;
                float fraction=hit.fraction;
                const float travel=std::sqrt(surf_dot(velocity,velocity))*remaining;
                if(progressed==0.f && fraction<1.f && travel>=native_move_epsilon
                    && fraction*travel<native_move_epsilon) fraction=0.f;
                if(fraction*initial_speed>native_move_epsilon) {
                    origin=origin+surf_sub(end,origin)*fraction;
                    plane_count=0;
                }
                progressed+=fraction;
                if ( fraction >= 1.0f )
                {
                    remaining = 0.0f;
                    break;
                }
                const float length2=surf_dot(hit.normal,hit.normal);
                if ( !surf_finite( hit.normal ) || length2<.9f || length2>1.1f )
                    return out;
                // Native zero-fraction contacts still receive the separation bias.
                remaining *= 1.0f - fraction;
                planes[plane_count++]=hit.normal;
                const auto entering=velocity;
                velocity = native_move_clip( velocity, hit.normal );
                for(int i=0;i<plane_count;++i) {
                    if(surf_dot(velocity,planes[i])>=-.00001f) continue;
                    velocity=native_move_clip(velocity,planes[i]);
                    if(surf_dot(velocity,hit.normal)<-.00001f) {
                        const auto a=planes[i], b=hit.normal;
                        math::vector3 crease{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
                        const float size=std::sqrt(surf_dot(crease,crease));
                        if(size<.00001f) return out;
                        crease=crease*(1.f/size);
                        velocity=crease*surf_dot(entering,crease);
                    }
                }
                for(int i=0;i<plane_count;++i)
                    if(surf_dot(velocity,planes[i])<-.0001f) return out;
                const bool arrest=entering.z < -gravity*dt*.5f && velocity.z > entering.z;
                if(arrest) {
                    out.contact_position=origin;out.contact_normal=hit.normal;out.contact_valid=true;
                }
                arrested |= arrest;
                if(entering.z < -0.1f && velocity.z-entering.z > gravity*dt*.25f) {slowed=true;slowed_normal=hit.normal;}
                clipped = true;
            }

            // Four movement bumps are a completed native command, even if
            // some time remains. Only an entirely blocked move zeroes velocity
            // and deferred acceleration (TryPlayerMove 0x1808e9477).
            // Trace-budget exits above remain unknown/incomplete forecasts.
            if(progressed==0.f && plane_count>0) {velocity={};deferred={};}
            velocity=velocity+deferred;
            }
            velocity.z -= gravity * dt * 0.5f;

            if ( !surf_finite(velocity) || !surf_finite(origin) )
                return out;
            out.path[out.path_count++]=origin;

            // Ground categorization also runs on ticks with no move collision.
            // Otherwise a path can pass within ground-snap distance, stay falsely
            // airborne and manufacture an edge hit on a later tick.
            {
                // A floor clip becomes an edge slip only after the entire hull
                // has travelled beyond support during the rest of the move.
                if (out.traces >= trace_budget) return out;
                ++out.traces;
                const auto support = [&] {
                    const auto end=origin + math::vector3{0.f,0.f,-2.f};
                    if constexpr (requires { support_trace(origin,end,applied); }) return support_trace(origin,end,applied);
                    else return support_trace(origin,end);
                }();
                (void)applied;
                if (!std::isfinite(support.fraction) || support.fraction<0.f || support.fraction>1.f
                    || (support.fraction<1.f && !surf_finite(support.normal))) return out;
                const auto grounded = support.all_solid
                    || ( std::isfinite( support.fraction ) && support.fraction < 1.0f
                        && std::isfinite( support.normal.z ) && support.normal.z >= standable );
                if ( grounded )
                {
                    out.landed = true;
                    out.ticks = tick;
                    out.vz = velocity.z;
                    out.position = origin;
                    return out;
                }
                if ( hold )
                {
                    // Pixel hold run: consecutive airborne ticks whose clip
                    // slowed the fall and left vz near zero. The edgebug slip
                    // (one such tick, then free fall) does not count.
                    if ( clipped && slowed && in_hold_window( velocity.z, gravity, hold->pad ) )
                    {
                        if ( out.hold_count++ == 0 )
                        {
                            out.hold_tick = tick;
                            out.hold_position = origin;
                            out.hold_normal = slowed_normal;
                        }
                        if ( out.hold_count >= std::max( hold->required, 1 ) )
                        {
                            out.held = true;
                            out.ticks = out.hold_tick;
                            out.vz = velocity.z;
                            out.position = out.hold_position;
                            return out;
                        }
                    }
                    else out.hold_count = 0;
                    continue;
                }
                if ( clipped && arrested && in_slip_window( velocity.z, window_pad ) )
                {
                    out.hit = true;
                    out.ticks = tick;
                    out.vz = velocity.z;
                    out.position = origin;
                    return out;
                }
            }
        }
        return out;
    }
}

