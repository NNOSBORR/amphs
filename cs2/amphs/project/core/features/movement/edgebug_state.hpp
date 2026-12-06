#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include "edgebug_forecast.hpp"
#include "world_edge_indicator.hpp"

namespace features::movement::detail {

    // Edge Bug used to decide everything inline in create_move, which made the
    // difference between "nothing was detected" and "something was detected and
    // then dropped" invisible from the outside. The phases below name that:
    // searching only forecasts, candidate holds a slip that is still ahead,
    // executing is the ONLY phase that touches input. Cooldown settles a
    // confirmed success; a lost forecast remains eligible for correction.
    enum class edgebug_phase : std::uint8_t
    {
        idle,
        searching,
        candidate,
        executing,
        cooldown
    };

    [[nodiscard]] inline const char* phase_name( edgebug_phase phase )
    {
        switch ( phase )
        {
        case edgebug_phase::searching: return "SEARCHING";
        case edgebug_phase::candidate: return "CANDIDATE";
        case edgebug_phase::executing: return "EXECUTING";
        case edgebug_phase::cooldown:  return "COOLDOWN";
        default:                      return "IDLE";
        }
    }

    struct edgebug_candidate
    {
        bool valid{};
        // Whether the slip needs the duck at all: a standing hit is already on
        // course and touching the hull would only move the feet off the corner.
        bool needs_duck{};
        bool steered{}; // Owns the movement stream, including neutral input.
        bool input_changed{}; // Do not attribute an unchanged natural path to steering.
        int predicted_tick{ -1 };
        float predicted_vz{};
        // Straight-line units from the current origin to the forecast contact.
        // Diagnostics only - the decision never looks at distance.
        float impact_distance{ -1.0f };
        // Move the search settled on, in cmd space (-1..1). Zero for the pass
        // that simply followed what the player was already doing.
        float forward_move{};
        float side_move{};
        float confidence{};
        // Persist intent in world space so mouse rotation cannot rotate a plan.
        math::vector3 world_wish{};
        // Curved plan: world_wish turns this many degrees per command (the
        // player's own mouse turn continued, cynth "advanced"). 0 = straight.
        float turn_rate{};
        float yaw_delta{};
        float release_when{};
        bool target_valid{};
        math::vector3 target_position{},target_normal{},next_position{};
        std::intptr_t planned_command{},deadline{};
        bool approaching{};
        world_edge_segment approach_edge{};
        // v19: W/A/S/D combination carrying world_wish (movement_wish_keys.hpp),
        // -1 = neutral/analog; kept across commands for key hysteresis.
        int key{ -1 };
        // Commands until this plan presses the duck (0 = now / not a duck plan).
        int duck_delay{};
        // Free yaw (2026-10-16): measured catch window of world_wish, degrees
        // relative to it (lo <= 0 <= hi), and where each end slips. The mouse
        // slides the aim inside it; the drawn spot is the whole window.
        bool window_valid{};
        float window_lo{}, window_hi{};
        math::vector3 window_lo_position{}, window_hi_position{};
        // Mouse turn pushed past the window, degrees (signed). Enough of it in
        // one direction searches for another spot that way.
        float free_push{};
    };

    // Free yaw: the same lip, anywhere along it. The contact may slide while
    // the player steers, but height and face stay those of the plan.
    inline constexpr float free_yaw_slide_max = 64.f;
    [[nodiscard]] inline bool same_edge_line(const edgebug_candidate& plan,const slip_forecast& forecast)
    {
        if(!plan.target_valid || !forecast.hit || !forecast.contact_valid
            || !surf_finite(plan.target_position) || !surf_finite(plan.target_normal)
            || !surf_finite(forecast.contact_position) || !surf_finite(forecast.contact_normal)) return false;
        const auto delta=surf_sub(forecast.contact_position,plan.target_position);
        return std::hypot(delta.x,delta.y)<=free_yaw_slide_max && std::fabs(delta.z)<=1.f
            && surf_dot(plan.target_normal,forecast.contact_normal)>=.98f;
    }

    // A commitment is bounded in both time and space. Keep the ORIGINAL anchor
    // and deadline when revalidating; moving them each tick permits endless drift.
    [[nodiscard]] inline bool edge_lock_live(const edgebug_candidate& plan,
        std::intptr_t command, math::vector3 origin)
    {
        if(!plan.valid || !plan.steered || !plan.target_valid || plan.planned_command<=0
            || command<plan.planned_command || command>plan.planned_command+1
            || command>plan.deadline || !surf_finite(origin) || !surf_finite(plan.next_position)) return false;
        if(command==plan.planned_command) return true; // duplicate prediction of the same command
        const auto drift=surf_sub(origin,plan.next_position);
        return std::hypot(drift.x,drift.y)<=8.f && std::fabs(drift.z)<=8.f;
    }

    [[nodiscard]] inline bool same_edge_target(const edgebug_candidate& plan,const slip_forecast& forecast)
    {
        if(!plan.target_valid || !forecast.hit || !forecast.contact_valid
            || !surf_finite(plan.target_position) || !surf_finite(plan.target_normal)
            || !surf_finite(forecast.contact_position) || !surf_finite(forecast.contact_normal)) return false;
        const auto delta=surf_sub(forecast.contact_position,plan.target_position);
        return std::hypot(delta.x,delta.y)<=8.f && std::fabs(delta.z)<=1.f
            && surf_dot(plan.target_normal,forecast.contact_normal)>=.98f;
    }

    // How much to trust a forecast hit, so the readout can say WHY a tick was
    // or was not acted on. Three things decide it, in this order of weight:
    //
    //  - how soon the contact is (a hit 30 ticks out is a path the player is
    //    still strafing away from),
    //  - how centred vz sits in the slipping window (the window is 2.7 u/s
    //    wide; a hit against its edge survives less gravity-scale variation),
    //  - whether the duck ramp can actually finish in time, since CS2
    //    interpolates the hull instead of snapping it.
    [[nodiscard]] inline float slip_confidence( const slip_forecast& forecast, const duck_ramp& ramp,
        int horizon, bool needs_duck )
    {
        if ( !forecast.hit || horizon <= 0 )
            return 0.0f;

        const auto ticks = std::clamp( forecast.ticks, 0, horizon );
        const auto proximity = 1.0f - ( static_cast< float >( ticks ) / static_cast< float >( horizon ) );

        const auto centre = ( slip_velocity_lower + slip_velocity_upper ) * 0.5f;
        const auto half_width = ( slip_velocity_upper - slip_velocity_lower ) * 0.5f;
        const auto centring = ( half_width > 0.0f && std::isfinite( forecast.vz ) )
            ? 1.0f - std::clamp( std::fabs( forecast.vz - centre ) / half_width, 0.0f, 1.0f )
            : 0.0f;

        // A standing hit needs no hull movement, so feasibility is a given. A
        // ducked one is only as good as the fraction of the raise that will have
        // happened by the contact tick.
        const auto ducking = std::max( 0, ticks - std::max( 0, ramp.delay ) );
        const auto feasibility = needs_duck
            ? std::clamp( ramp.amount + ramp.speed * ( static_cast< float >( ducking ) / 64.0f ), 0.0f, 1.0f )
            : 1.0f;

        return std::clamp( proximity * 0.4f + centring * 0.35f + feasibility * 0.25f, 0.0f, 1.0f );
    }

    // Compare the selected trajectory's next point with the next live command.
    // This measures model drift, not success; discontinuities discard the sample.
    struct edgebug_prediction_check {
        struct error {bool valid{};float xy{},z{};};
        std::uintptr_t pawn{};
        std::intptr_t command{};
        math::vector3 expected{};
        bool pending{};
        error observe(std::uintptr_t who,std::intptr_t sequence,const math::vector3& actual) {
            if(pending && who==pawn && sequence==command) return {};
            error result{};
            if(pending && who==pawn && sequence==command+1 && surf_finite(actual)) {
                const float x=actual.x-expected.x,y=actual.y-expected.y,z=actual.z-expected.z;
                const float xy=std::hypot(x,y);
                if(xy<128.f && std::fabs(z)<128.f) result={true,xy,z};
            }
            pending=false;return result;
        }
        void expect(std::uintptr_t who,std::intptr_t sequence,const math::vector3& position) {
            pawn=who;command=sequence;expected=position;
            pending=who!=0 && sequence>0 && surf_finite(position);
        }
    };

    // Which command does the live state reflect? Compares the observed
    // horizontal air-velocity change between consecutive commands with the
    // modeled change of command N-1 (no lag) and of N-2 (one-command lag).
    // Constant inputs cannot tell these apart; changing ones can.
    struct edgebug_lag_probe {
        struct slot {std::intptr_t command{-1};math::vector3 gain{};bool valid{};};
        struct sample {bool valid{};float lag0{},lag1{},actual{},model{};};
        std::uintptr_t pawn{};
        std::intptr_t last_command{};
        math::vector3 last_velocity{};
        bool have{};
        std::array<slot,4> history{};
        const slot* find(std::intptr_t command) const {
            const auto& s=history[static_cast<std::size_t>(command&3)];
            return s.command==command && s.valid ? &s : nullptr;
        }
        sample observe(std::uintptr_t who,std::intptr_t command,const math::vector3& velocity,bool airborne) {
            if(who!=pawn) {*this={};pawn=who;}
            if(have && command==last_command) return {};
            sample out{};
            if(have && airborne && command==last_command+1 && surf_finite(velocity)) {
                const math::vector3 actual{velocity.x-last_velocity.x,velocity.y-last_velocity.y,0.f};
                const auto a=find(command-1),b=find(command-2);
                if(a && b) {
                    const auto e0=surf_sub(actual,a->gain),e1=surf_sub(actual,b->gain);
                    out={true,std::hypot(e0.x,e0.y),std::hypot(e1.x,e1.y),std::hypot(actual.x,actual.y),std::hypot(a->gain.x,a->gain.y)};
                }
            }
            last_command=command;last_velocity=velocity;have=airborne && surf_finite(velocity);
            return out;
        }
        void record(std::intptr_t command,const math::vector3& gain,bool valid) {
            history[static_cast<std::size_t>(command&3)]={command,gain,valid && surf_finite(gain)};
        }
    };

    // Phase bookkeeping and attempt accounting. Kept out of the feature class so
    // the transitions can be exercised without an engine behind them.
    struct edgebug_machine
    {
        enum class result : std::uint8_t { none, hit, miss };

        edgebug_phase phase{ edgebug_phase::idle };
        edgebug_candidate candidate{};
        int cooldown{};
        int hits{}, misses{};
        result last_result{ result::none };
        // Ground truth for the current tick: velocity already sitting in the
        // slipping window means an edgebug is happening right now.
        bool slipped{};
        bool grounded{};

        bool acted_last_tick{};
        bool counted_attempt{};
        bool attempt_open{};
        std::uintptr_t identity{};
        std::intptr_t last_command{};
        float previous_vz{};
        bool previous_airborne{};

        // A velocity in the window alone also occurs at a normal jump apex.
        // Require a falling-to-arrested transition in consecutive commands.
        // Pawn changes and discontinuities discard ownership of old attempts.
        bool observe(std::uintptr_t pawn, std::intptr_t command, float vz, bool on_ground, float pad)
        {
            if (identity==pawn && last_command==command) return slipped;
            const bool continuous=identity==pawn && last_command>0 && command==last_command+1;
            const bool arrested=continuous && previous_airborne && !on_ground
                && previous_vz<slip_velocity_lower-pad && in_slip_window(vz,pad);
            if (!continuous) *this={};
            identity=pawn; last_command=command; previous_vz=vz;
            previous_airborne=!on_ground && std::isfinite(vz);
            return arrested;
        }

        // Start of tick. Landing ends any cooldown: the fall it was guarding is
        // over, and muting the next one would cost back-to-back edgebugs.
        void begin( bool slipped_now, bool on_ground )
        {
            slipped = slipped_now;
            grounded = on_ground;
            candidate = {};
            phase = edgebug_phase::idle;

            if ( on_ground )
                cooldown = 0;
            else if ( cooldown > 0 )
                --cooldown;
        }

        [[nodiscard]] bool muted( ) const { return cooldown > 0; }

        void searching( ) { phase = edgebug_phase::searching; }

        void hold_candidate( const edgebug_candidate& found )
        {
            candidate = found;
            phase = edgebug_phase::candidate;
        }

        void execute( const edgebug_candidate& found )
        {
            candidate = found;
            phase = edgebug_phase::executing;
        }

        // Losing a forecast is not a failed landing. Keep the fall open so
        // the next command can correct/reacquire without waiting in cooldown.
        void end(bool acted, int cooldown_ticks)
        {
            const bool pending=attempt_open;
            if(pending && slipped && !counted_attempt) {
                ++hits;last_result=result::hit;counted_attempt=true;
                attempt_open=false;
                cooldown=grounded ? 0 : std::clamp(cooldown_ticks,0,64);
            } else if(grounded) {
                if(pending && !counted_attempt) {++misses;last_result=result::miss;}
                attempt_open=false;counted_attempt=false;cooldown=0;
            }
            // Do not credit a natural slip first observed on this command to
            // the action we are only about to send. Wait for a new falling run.
            if(!slipped && cooldown==0 && !attempt_open) counted_attempt=false;
            if(acted && !grounded && !slipped && cooldown==0 && !counted_attempt)
                attempt_open=true;
            acted_last_tick=acted;
            if(cooldown>0 && phase==edgebug_phase::idle) phase=edgebug_phase::cooldown;
        }

    };
}
