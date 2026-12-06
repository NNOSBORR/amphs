#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/rendering/rendering.hpp>

#include "../movement.hpp"
#include <protection/game_addresses.hpp>
#include "../contact_probe.hpp"
#include "../subtick_schedule.hpp"
#include "../edgebug_forecast.hpp"
#include "../edgebug_approach.hpp"
#include "../movement_wish_keys.hpp"
#include "../edgebug_state.hpp"
#include "../edgebug_diagnostics.hpp"
#include "../world_edge_indicator.hpp"

namespace features::movement {

	namespace {

        // Bounded feedback search with world-space continuity and quantized
        // subtick yaw controls. Each command revalidates against the live state.
        // Up to 64 commands when the measured prediction drift is small
        // (edgebug_limits::horizon); the deep passes are amortized over
        // commands (rotating option cursor) so the shared budget never grows.
        constexpr int search_horizon = 64;
        constexpr int search_trace_budget = 768;
        // Chained edgebugs (RE 10-14): commands after an observed arrest during
        // which a crouch this feature holds stays held. The search keeps its
        // shallow depth: the side-brush variant of the next edgebug can come at
        // any height (vphys_re REPORT.md section 5).
        constexpr std::intptr_t chain_max_commands = 128;
        // Boundary bisection (Solace 0x1801EA020): neighbours at most this far
        // apart, halvings until the pair is closer than ~0.01 deg, and window
        // edge halvings per side.
        constexpr float bisect_max_gap = 50.f*std::numbers::pi_v<float>/180.f;
        constexpr int bisect_steps = 12;
        constexpr float bisect_min_rad = .01f*std::numbers::pi_v<float>/180.f;
        constexpr int bisect_window_steps = 3;
        // Server Duck: a new crouch needs m_flDuckSpeed >= 1.5.
        constexpr float duck_speed_min = 1.5f;
        // Positional approach share of the budget (was 256 for 12 nearest edges;
        // now the reachable edges ranked by approach_edge_rank).
        constexpr int approach_trace_budget = 384;
        constexpr int approach_max_edges = 8;
        // Duck variants of the search: now, or pressed N commands later. A
        // delayed plan only steers this command; a later command's own search
        // finds the same contact with delay 0 and presses the duck then.
        struct duck_mode { bool crouch; int delay; };
        constexpr std::array<duck_mode, 4> search_duck_modes{{{false,0},{true,0},{true,3},{true,6}}};
        constexpr std::array<math::vector2, 9> search_moves{{
            {0.f,0.f}, {1.f,0.f}, {-1.f,0.f}, {0.f,1.f}, {0.f,-1.f},
            {1.f,1.f}, {1.f,-1.f}, {-1.f,1.f}, {-1.f,-1.f}
        }};
        // Curved options (cynth-v2 "advanced edgebug", RE 2026-10-09): the
        // player's keys with the mouse turn of the last command continued at
        // these fractions, so a strafe that curves around the corner is
        // forecast as a curve. Turn per command is clamped like the reference
        // (+-30) and the forecast stops once the path has turned 50 degrees.
        constexpr std::array<float, 5> turn_fractions{{.2f, .4f, .6f, .8f, 1.f}};
        constexpr float turn_rate_limit = 30.f;
        constexpr float turn_rate_min = .1f;
        constexpr float turn_total_limit = 50.f;
        // Below this the straight options already cover the path; the curved
        // fallback is for a real turn (log 10-10: user_avg 1-2 deg/cmd).
        constexpr float turn_rate_fallback_min = 1.f;
        // Free yaw (user 2026-10-16, video "free-yaw advanced edgebug"): while
        // a straight plan is locked, the mouse turn of the command rotates its
        // world wish, so turning a little left slides the spot left along the
        // same lip, clamped inside the measured catch window. A flick above the
        // limit is looking around, not steering.
        constexpr float free_yaw_follow_max = 15.f;
        // Catch window probes, degrees from the aim; each side stops at its
        // first miss. The window is what the spot draws and what the mouse
        // slides inside.
        constexpr std::array<float,5> window_rungs{{.125f,.5f,1.5f,4.f,10.f}};
        // Followed aim stays this share of the window inside its edge.
        constexpr float window_margin = .2f;
        // Window probes only while this many traces remain.
        constexpr int window_trace_reserve = 48;
        // Mouse push past the window (same direction, accumulated) that looks
        // for another spot that way instead of pinning at the edge.
        constexpr float free_push_switch = 12.f;
        constexpr std::array<float,5> switch_offsets{{0.f,-6.f,6.f,-15.f,15.f}};
        // Extra options around the followed direction in the general search.
        constexpr std::array<float,4> follow_fan{{-8.f,-3.f,3.f,8.f}};
        // Landed/passed pairs bisected per command (was 1).
        constexpr int bisect_max_pairs = 3;
        // Distinct slip positions kept for drawing.
        constexpr int max_spots = 8;

        [[nodiscard]] math::vector3 rotate_wish(const math::vector3& wish, float degrees)
        {
            const float angle=degrees*std::numbers::pi_v<float>/180.f;
            const float c=std::cos(angle),s=std::sin(angle);
            return {wish.x*c-wish.y*s,wish.x*s+wish.y*c,0.f};
        }

        // Mouse turn between consecutive commands, deg/command; 0 = none.
        [[nodiscard]] float measured_turn(float delta)
        {
            const float turn=std::remainder(delta,360.f);
            if(!std::isfinite(turn) || std::fabs(turn)<turn_rate_min) return 0.f;
            return std::clamp(turn,-turn_rate_limit,turn_rate_limit);
        }

		struct landing_forecast
		{
			std::vector<math::vector3> path{};
			math::vector3 impact{};
			bool valid{};
			bool corner{};
            // Free yaw spot: where the two ends of the catch window slip (the
            // drawn band) and the other slips found.
            bool window{};
            math::vector3 window_lo{},window_hi{};
            std::vector<math::vector3> spots{};
		};

		// Phase, candidate and attempt counters for the on-screen readout. Same
		// boundary rule as the forecast: plain values only.
		struct state_readout
		{
			detail::edgebug_phase phase{ detail::edgebug_phase::idle };
			detail::edgebug_candidate candidate{};
			detail::edgebug_machine::result last_result{ detail::edgebug_machine::result::none };
			const char* reason{ "not-reached" };
			float vz{};
			int cooldown{};
			int hits{};
			int misses{};
			bool slipped{};
		};

		std::mutex g_forecast_mutex{};
		landing_forecast g_forecast{};
		state_readout g_readout{};
        detail::world_edge_scan g_world_scan{};
        std::vector<detail::world_edge_segment> g_world_edges{};
        std::chrono::steady_clock::time_point g_world_edges_time{};

        // Chain state (create-move thread only): pawn and command of the last
        // observed arrest, and whether a crouch this feature holds stays held.
        struct chain_state { std::uintptr_t pawn{}; std::intptr_t command{}; bool hold{}; };
        chain_state g_chain{};

        void update_world_edges(systems::input::usercmd* cmd)
        {
            const auto clear=[] {
                g_world_scan.clear();
                std::scoped_lock lock(g_forecast_mutex);
                g_world_edges.clear();g_world_edges_time={};
            };
            if(!cmd || !(settings::g_movement.edgebug.value || settings::g_movement.pixel_surf.value || settings::g_movement.texture_bug.value)) {clear();return;}
            const auto local=systems::g_local.get();
            if(!local.pawn || !local.is_alive) {clear();return;}
            const auto& state=systems::g_prediction.pre();
            const auto probe=detail::make_contact_probe(local.pawn);
            if(!probe || !detail::finite_vector(state.networked_origin)) {clear();return;}
            auto point_probe=*probe;
            point_probe.bbox.mins=point_probe.bbox.maxs=math::vector3{};
            const auto trace=[&](auto from,auto to) {return point_probe.trace(from,to);};
            // Continuous flight of the same pawn (consecutive commands): a
            // recentre keeps the published edges (world geometry does not move)
            // until the new scan completes - clearing them mid-fall left a
            // chained edgebug without targets for 10-20 commands. Any break
            // (pawn change, command gap, teleport/respawn) clears them at once.
            static std::uintptr_t continuity_pawn{};
            static std::intptr_t continuity_command{};
            const bool continuous=continuity_pawn==local.pawn && cmd->command_number==continuity_command+1;
            continuity_pawn=local.pawn;continuity_command=cmd->command_number;
            if(g_world_scan.advance(local.pawn,cmd->command_number,state.networked_origin,trace)) {
                std::scoped_lock lock(g_forecast_mutex);
                g_world_edges=g_world_scan.segments;
                g_world_edges_time=std::chrono::steady_clock::now();
            } else if(g_world_scan.segments.empty()) {
                std::scoped_lock lock(g_forecast_mutex);
                if(!continuous) {g_world_edges.clear();g_world_edges_time={};}
                else if(!g_world_edges.empty()) g_world_edges_time=std::chrono::steady_clock::now();
            }
        }

		void clear_forecast( )
		{
			std::scoped_lock lock( g_forecast_mutex );
			g_forecast.valid = false;
			g_forecast.corner = false;
			g_forecast.path.clear( );
		}

		void publish_readout( const detail::edgebug_machine& machine, const char* reason, float vz )
		{
			std::scoped_lock lock( g_forecast_mutex );
			g_readout.phase = machine.phase;
			g_readout.candidate = machine.candidate;
			g_readout.last_result = machine.last_result;
			g_readout.reason = reason;
			g_readout.vz = vz;
			g_readout.cooldown = machine.cooldown;
			g_readout.hits = machine.hits;
			g_readout.misses = machine.misses;
			g_readout.slipped = machine.slipped;
		}

		// Display the same input/duck trajectory that selected the candidate.
		void build_forecast( const detail::slip_forecast& forecast )
		{
			landing_forecast next{};
			next.corner = forecast.hit;
            next.valid = forecast.hit || forecast.landed;
            next.impact = forecast.position;
            const auto count=std::clamp(forecast.path_count,0,static_cast<int>(forecast.path.size()));
            next.path.assign(forecast.path.begin(),forecast.path.begin()+count);
			std::scoped_lock lock( g_forecast_mutex );
			g_forecast = std::move( next );
		}

        // Length of lip the catch window covers (units, -1 unmeasured).
        [[nodiscard]] float window_units(const detail::edgebug_candidate& plan)
        {
            if(!plan.window_valid) return -1.f;
            const auto d=detail::surf_sub(plan.window_hi_position,plan.window_lo_position);
            const float units=std::hypot(d.x,d.y);
            return std::isfinite(units) ? units : -1.f;
        }

        void publish_spots(const detail::edgebug_candidate& plan,const math::vector3* spots,int count)
        {
            std::scoped_lock lock(g_forecast_mutex);
            g_forecast.window=window_units(plan)>.5f;
            g_forecast.window_lo=plan.window_lo_position;g_forecast.window_hi=plan.window_hi_position;
            g_forecast.spots.assign(spots,spots+std::clamp(count,0,max_spots));
        }

        // Fixed policy, independent of old configuration keys. More tolerance
        // does not improve accuracy; replan every command instead of muting a fall.
        struct edgebug_limits
        {
            int horizon{48};
            int cooldown{0}; // Confirmed contact retires the plan; next command may acquire another edge.
            float window_pad{};
        };
        // "Commit further out where the prediction holds": the horizon grows
        // from 48 to 64 commands while the measured one-command prediction error
        // ([edgebug prediction] mean_xy) of acted commands stays small.
        constexpr int extended_horizon = 64;
        constexpr float extended_drift_limit = .5f;
        constexpr int extended_min_checks = 8;
        [[nodiscard]] constexpr edgebug_limits read_limits() {return {};}

		[[nodiscard]] detail::edgebug_candidate make_candidate( const detail::slip_forecast& forecast,
			const detail::duck_ramp& ramp, const math::vector3& origin, int horizon, bool needs_duck,
			float forward_move, float side_move )
		{
			detail::edgebug_candidate out{};
			out.valid = forecast.hit;
			out.needs_duck = needs_duck;
			out.predicted_tick = forecast.ticks;
			out.predicted_vz = forecast.vz;
			out.forward_move = forward_move;
			out.side_move = side_move;
			out.confidence = detail::slip_confidence( forecast, ramp, horizon, needs_duck );

			if ( forecast.hit && detail::finite_vector( forecast.position ) && detail::finite_vector( origin ) )
			{
				const auto delta = forecast.position + origin * ( -1.0f );
				out.impact_distance = std::sqrt( delta.x * delta.x + delta.y * delta.y + delta.z * delta.z );
			}

			return out;
		}

		// World direction a cmd-space move would push towards, in the yaw frame of
		// THIS command. last_movement_impulses is a vector in the yaw frame of the
		// tick that produced it, so it is never reused as a direction here.
		[[nodiscard]] math::vector3 wish_direction( float view_yaw, float forward_move, float side_move )
		{
			math::vector3 forward{}, right{};
			math::helpers::angle_vectors_2d( view_yaw, forward, right );

			math::vector3 wish
			{
				forward.x * forward_move + right.x * side_move,
				forward.y * forward_move + right.y * side_move,
				0.0f
			};

			const auto length = std::sqrt( wish.x * wish.x + wish.y * wish.y );
			if ( !std::isfinite( length ) || length <= 0.0001f )
			{
				return {};
			}

			wish.x /= length;
			wish.y /= length;
			return wish;
		}

        struct steer_attempt
        {
            bool acted{};
            detail::edgebug_candidate candidate{};
            detail::slip_forecast forecast{};
            const char* reason{"auto-no-slip"};
            int traces{};
            int hits{};          // forecasts that reached the slip window this command
            int edges{};         // reachable world edges ranked for the approach
            int bisect_probes{}; // forecasts spent on the landed/passed boundary
            bool bisected{};     // the plan came from the boundary search
            int free_yaw{};      // 1 followed the mouse, 2 clamped at the window, 3 switched spot
            // Approach: edges that found nothing, by detail::approach_fail; and
            // plans that came from the second (spread) pass.
            std::array<int,6> approach_fails{};
            int approach_spread{};
            // Every distinct slip this command found (drawn as extra spots).
            std::array<math::vector3,max_spots> spots{};
            int spot_count{};
            void note_spot(const math::vector3& position) {
                if(!detail::surf_finite(position)) return;
                for(int i=0;i<spot_count;++i) {
                    const auto d=detail::surf_sub(spots[i],position);
                    if(detail::surf_dot(d,d)<8.f*8.f) return;
                }
                if(spot_count<max_spots) spots[spot_count++]=position;
            }
        };

        // Replace the complete movement stream, not just base axes: finalization
        // preserves an existing analog chain. Reserve all slots before touching
        // user input, including the duck transition emitted by the caller.
        bool apply_steering(systems::input::usercmd* cmd, detail::edgebug_candidate& candidate,
            bool reserve_duck, proto::subtick_move_step*& duck_step,
            detail::sent_buttons* sent=nullptr, std::uintptr_t pawn=0)
        {
            const auto base=cmd->csgo_user_cmd.mutable_base();
            const auto& previous=systems::g_prediction.pre().last_movement_impulses;
            if (!base || !detail::finite_vector(previous)) return false;
            const int count=base->subtick_moves_size();
            // In-game telemetry (sv_quantize_movement_input=1): a subtick yaw_delta
            // plus a release pulse with base forwardmove 0 produced ZERO air
            // acceleration (actual dv 0.000 vs modeled 48). Pixel Surf, which
            // works, rotates the command angle and holds the input all tick. Do
            // the same: no pulses, no subtick yaw.
            candidate.release_when=0.f;
            const auto angles=candidate.yaw_delta!=0.f ? base->mutable_viewangles() : nullptr;
            if (candidate.yaw_delta!=0.f && (!angles || !std::isfinite(angles->y()))) return false;
            if (count<0 || count+1+static_cast<int>(reserve_duck)>detail::movement_step_limit) return false;
            for(int i=0;i<count;++i) if(!base->mutable_subtick_moves(i)) return false;
            const auto step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
            if (step && reserve_duck) duck_step=systems::g_input.acquire_subtick_step(base->mutable_subtick_moves());
            if (!step || (reserve_duck && !duck_step)) {
                base->mutable_subtick_moves()->m_current_size=count;
                duck_step=nullptr;
                return false;
            }
            constexpr auto movement_buttons=cstypes::command_buttons::in_forward | cstypes::command_buttons::in_back
                | cstypes::command_buttons::in_moveleft | cstypes::command_buttons::in_moveright;
            constexpr auto replaced=movement_buttons | cstypes::command_buttons::in_jump | cstypes::command_buttons::in_duck;
            candidate.input_changed=base->forwardmove()!=candidate.forward_move || base->leftmove()!=candidate.side_move
                || (cmd->buttons.value & cstypes::command_buttons::in_jump)!=0 || candidate.yaw_delta!=0.f;
            for(int i=0;i<count;++i) {
                const auto old=base->mutable_subtick_moves(i);
                candidate.input_changed=candidate.input_changed || old->analog_forward_delta()!=0.f
                    || old->analog_left_delta()!=0.f || old->yaw_delta()!=0.f || (old->button() & replaced)!=0;
                old->set_analog_forward_delta(0.f);
                old->set_analog_left_delta(0.f);
                // Old strafe yaw deltas must not rotate the movement direction
                // away from the simulated command yaw.
                old->set_yaw_delta(0.f);
                old->set_button(old->button() & ~replaced);
            }
            if(angles) {
                // Same as Pixel Surf: the command carries the movement heading.
                angles->set_x(std::clamp(angles->x(),-89.f,89.f));
                angles->set_y(std::remainder(angles->y()+candidate.yaw_delta,360.f));
                angles->set_z(0.f);
            }
            step->set_button(0);step->set_pressed(false);step->set_when(0.f);step->set_yaw_delta(0.f);
            step->set_analog_forward_delta(candidate.forward_move-previous.x);
            step->set_analog_left_delta(candidate.side_move-previous.y);
            base->set_forwardmove(candidate.forward_move);
            base->set_leftmove(candidate.side_move);
            const auto keys=(candidate.forward_move>0.f ? cstypes::command_buttons::in_forward : 0)
                | (candidate.forward_move<0.f ? cstypes::command_buttons::in_back : 0)
                | (candidate.side_move>0.f ? cstypes::command_buttons::in_moveleft : 0)
                | (candidate.side_move<0.f ? cstypes::command_buttons::in_moveright : 0);
            const auto old=cmd->buttons.value;
            cmd->buttons.value=(old & ~cstypes::command_buttons::in_duck)
                | (candidate.needs_duck ? cstypes::command_buttons::in_duck : 0);
            // Duck ownership emits one press/release in the guard, not another
            // synthetic button edge on every held command.
            if(candidate.needs_duck) cmd->buttons.value_changed &= ~cstypes::command_buttons::in_duck;
            constexpr auto keys_mask=movement_buttons | cstypes::command_buttons::in_jump;
            if(sent) {
                // Like Pixel Surf: W/A/S/D/jump edges only on real transitions
                // of what was SENT (held key = no new edge, no leg flicker).
                sent->send(cmd->buttons.value,cmd->buttons.value_changed,keys_mask,keys,pawn,cmd->command_number);
            } else {
                const auto before=cmd->buttons.value;
                cmd->buttons.value=(before & ~keys_mask) | keys;
                cmd->buttons.value_changed |= (old ^ cmd->buttons.value) & ~cstypes::command_buttons::in_duck;
            }
            return true;
        }

        template<class Trace, class Support>
        [[nodiscard]] steer_attempt search_movement(systems::input::usercmd* cmd,
            const detail::contact_probe& probe, const detail::duck_ramp& ramp,
            const edgebug_limits& limits, const math::vector3& origin, const math::vector3& velocity,
            const detail::edgebug_candidate& previous, bool keep_duck, Trace&& sweep, Support&& support, int budget=search_trace_budget,
            float user_turn=0.f, bool follow=true)
        {
            steer_attempt out{};
            const int trace_limit=std::clamp(budget,0,search_trace_budget);
            const auto base=cmd->csgo_user_cmd.mutable_base();
            if (!base || !base->viewangles()) return out;
            const int steps=base->subtick_moves_size();
            if(steps<0 || steps>detail::movement_step_limit) {out.reason="auto-subtick-budget";return out;}
            for(int i=0;i<steps;++i) if(!base->mutable_subtick_moves(i)) return out;
            const auto& prestate=systems::g_prediction.pre();
            const auto max_speed=memory::safe_read<float>(probe.services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
            const auto accelerate=CONVAR("sv_airaccelerate"), wishcap=CONVAR("sv_air_max_wishspeed");
            if(!max_speed || !accelerate || !wishcap || !std::isfinite(*max_speed) || *max_speed<=1.f
                || *max_speed>1000.f || !std::isfinite(base->viewangles()->y())) return out;
            const int horizon=std::min(limits.horizon,search_horizon);
            const float view_yaw=base->viewangles()->y();
            const auto quantize=CONVAR("sv_quantize_movement_input");
            if(!quantize) return out;
            // turn: degrees the wish rotates per command (curved option), 0 = straight.
            struct option {detail::surf_control control{};math::vector3 wish{};float turn{};};
            std::array<option,48> options{};
            int option_count=0;
            const auto add=[&](detail::surf_control control,math::vector3 wish,float turn=0.f) {
                if(!detail::surf_finite(wish) || !std::isfinite(turn) || option_count>=static_cast<int>(options.size())) return;
                for(int i=0;i<option_count;++i) {
                    const auto delta=detail::surf_sub(options[i].wish,wish);
                    if(detail::surf_dot(delta,delta)<.000001f && std::fabs(options[i].turn-turn)<.0001f) return;
                }
                options[option_count++]={control,wish,turn};
            };
            const auto world_option=[&](math::vector3 wish,float turn=0.f) {
                for(const auto digital:search_moves) {
                    const auto axis=wish_direction(view_yaw,digital.x,digital.y);
                    const auto delta=detail::surf_sub(axis,wish);
                    if(detail::surf_dot(delta,delta)<.000001f) {
                        add({digital.x,digital.y,0.f,0.f},wish,turn);return;
                    }
                }
                // Quantized: full-strength W/A/S/D combination nearest the camera
                // (<= 22.5 deg of command yaw), the same encoding as Pixel Surf.
                auto control=quantize->get<bool>()
                    ? detail::encoding_control(detail::encode_world_direction(wish,view_yaw))
                    : detail::make_surf_control(wish.x,wish.y,view_yaw,false);
                control.release_when=0.f; // full tick; apply_steering rotates the command angle
                add(control,wish,turn);
            };
            // Same encoding as world_option without adding it (bisection probes).
            const auto build_option=[&](math::vector3 wish) {
                option built{};
                built.wish=wish;
                for(const auto digital:search_moves) {
                    const auto axis=wish_direction(view_yaw,digital.x,digital.y);
                    const auto delta=detail::surf_sub(axis,wish);
                    if(detail::surf_dot(delta,delta)<.000001f) {built.control={digital.x,digital.y,0.f,0.f};return built;}
                }
                built.control=quantize->get<bool>()
                    ? detail::encoding_control(detail::encode_world_direction(wish,view_yaw))
                    : detail::make_surf_control(wish.x,wish.y,view_yaw,false);
                built.control.release_when=0.f;
                return built;
            };
            const auto delayed=[&](bool crouch,int delay) {
                auto r=crouch ? ramp : detail::duck_ramp{};
                r.delay=crouch ? std::max(0,delay) : 0;
                return r;
            };
            const auto simulate=[&](const option& option,bool crouch,int ticks,int delay=0) {
                detail::air_input air{};
                air.wish_dir=option.wish;
                air.accelerate=accelerate->get<float>();air.max_wishspeed=wishcap->get<float>();
                air.max_speed=(option.control.forward!=0.f || option.control.left!=0.f) ? *max_speed : 0.f;
                air.friction=prestate.surface_friction;
                air.duration=option.control.release_when>0.f ? option.control.release_when : 1.f;
                if(option.turn==0.f)
                    return detail::forecast_slip(origin,velocity,probe.gravity,probe.standable,
                        delayed(crouch,delay),ticks,trace_limit-out.traces,
                        sweep,support,air,limits.window_pad);
                // Tick 1 is this command (camera yaw); tick k has turned (k-1)
                // commands further. Past the total limit the path is not trusted.
                const auto turning=[&](int tick,const math::vector3&,const math::vector3&) {
                    auto tick_air=air;
                    const float angle=option.turn*static_cast<float>(tick-1);
                    if(std::fabs(angle)>turn_total_limit) {tick_air.duration=0.f;return tick_air;}
                    tick_air.wish_dir=rotate_wish(option.wish,angle);
                    return tick_air;
                };
                return detail::forecast_slip(origin,velocity,probe.gravity,probe.standable,
                    delayed(crouch,delay),ticks,trace_limit-out.traces,
                    sweep,support,air,limits.window_pad,turning);
            };
            const auto make_plan=[&](const option& option,const detail::slip_forecast& forecast,bool crouch,int delay=0) {
                auto candidate=make_candidate(forecast,delayed(crouch,delay),origin,limits.horizon,crouch && delay<=0,
                    option.control.forward,option.control.left);
                candidate.duck_delay=crouch ? std::max(0,delay) : 0;
                candidate.steered=true;candidate.world_wish=option.wish;candidate.turn_rate=option.turn;
                candidate.yaw_delta=option.control.yaw_delta;candidate.release_when=option.control.release_when;
                candidate.target_valid=forecast.contact_valid;
                candidate.target_position=forecast.contact_position;candidate.target_normal=forecast.contact_normal;
                candidate.planned_command=cmd->command_number;
                candidate.deadline=cmd->command_number+forecast.ticks+2;
                if(forecast.path_count>1) candidate.next_position=forecast.path[1];
                return candidate;
            };
            // The previous plan's intent for THIS command: a curved plan has
            // turned once more since it was made (0 commands on a duplicate).
            const float previous_turn=previous.valid && previous.steered && std::isfinite(previous.turn_rate) ? previous.turn_rate : 0.f;
            const auto previous_wish=previous_turn!=0.f
                ? rotate_wish(previous.world_wish,previous_turn*static_cast<float>(std::clamp<std::intptr_t>(
                    cmd->command_number-previous.planned_command,0,1)))
                : previous.world_wish;
            const float heading=std::atan2(velocity.y,velocity.x);
            const bool moving=velocity.x*velocity.x+velocity.y*velocity.y>1.f;
            // Catch window of the chosen straight plan, measured on every exit
            // that acted: rungs on each side of its wish until the first one
            // that no longer slips on the same lip.
            const auto finish=[&]() -> steer_attempt {
                auto& plan=out.candidate;
                if(!out.acted || plan.approaching || plan.turn_rate!=0.f || !plan.target_valid) return out;
                const bool crouch=plan.needs_duck || plan.duck_delay>0;
                if(crouch && ramp.rise>0.f && ramp.speed<=0.f) return out;
                const int ticks=std::min(horizon,std::max(out.forecast.ticks,1)+4);
                // Neutral plan: no yaw window, but how far a sideways push still
                // slips on the same lip on each side is the spot the mouse moves in.
                if(detail::surf_dot(plan.world_wish,plan.world_wish)<.5f) {
                    if(!moving) return out;
                    auto lo_position=out.forecast.position,hi_position=out.forecast.position;
                    for(const float side : {-1.f,1.f}) {
                        if(trace_limit-out.traces<window_trace_reserve) return out;
                        const float yaw=heading+side*std::numbers::pi_v<float>*.5f;
                        const auto f=simulate(build_option({std::cos(yaw),std::sin(yaw),0.f}),crouch,ticks,plan.duck_delay);
                        out.traces+=f.traces;
                        if(detail::same_edge_line(plan,f)) (side<0.f ? lo_position : hi_position)=f.position;
                    }
                    plan.window_valid=true;plan.window_lo=plan.window_hi=0.f;
                    plan.window_lo_position=lo_position;plan.window_hi_position=hi_position;
                    return out;
                }
                float lo=0.f,hi=0.f;
                auto lo_position=out.forecast.position,hi_position=out.forecast.position;
                bool measured=true;
                for(const float side : {-1.f,1.f}) {
                    for(const float rung : window_rungs) {
                        if(trace_limit-out.traces<window_trace_reserve) {measured=false;break;}
                        const float angle=side*rung;
                        const auto opt=build_option(rotate_wish(plan.world_wish,angle));
                        const auto f=simulate(opt,crouch,ticks,plan.duck_delay);
                        out.traces+=f.traces;
                        if(!detail::same_edge_line(plan,f)) break;
                        (side<0.f ? lo : hi)=angle;
                        (side<0.f ? lo_position : hi_position)=f.position;
                    }
                }
                plan.window_valid=measured;
                plan.window_lo=lo;plan.window_hi=hi;
                plan.window_lo_position=lo_position;plan.window_hi_position=hi_position;
                return out;
            };
            const bool locked=!previous.approaching && detail::edge_lock_live(previous,cmd->command_number,origin);
            // Free yaw: the mouse turn this command, clamped inside the window the
            // previous command measured (0 stays inside even at an edge).
            // A neutral plan (the natural fall already slips) has no wish to
            // turn: the mouse pushes it sideways instead, toward the turn.
            const bool neutral_plan=detail::surf_dot(previous_wish,previous_wish)<=.5f;
            const bool follow_on=follow && previous.valid && previous.steered && !previous.approaching
                && previous_turn==0.f && std::isfinite(user_turn) && user_turn!=0.f
                && std::fabs(user_turn)<=free_yaw_follow_max && (!neutral_plan || moving);
            float follow_angle=0.f,follow_push=previous.free_push;
            if(follow_on && neutral_plan) {
                follow_angle=user_turn;follow_push=0.f;
            } else if(follow_on) {
                follow_angle=user_turn;
                if(previous.window_valid) {
                    const float width=previous.window_hi-previous.window_lo;
                    const float lo=previous.window_lo+width*window_margin,hi=previous.window_hi-width*window_margin;
                    follow_angle=std::clamp(user_turn,std::min(lo,0.f),std::max(hi,0.f));
                }
                // Past the window the push accumulates in one direction;
                // turning back toward the window releases it.
                const float over=user_turn-follow_angle;
                if(over!=0.f) follow_push=follow_push*over>0.f ? follow_push+over : over;
                else if(follow_push*user_turn<0.f) follow_push=0.f;
            } else if(!follow) follow_push=0.f;
            const auto followed_wish=!follow_on ? previous_wish
                : neutral_plan ? math::vector3{std::cos(heading+(user_turn>0.f ? 1.f : -1.f)*std::numbers::pi_v<float>*.5f),
                    std::sin(heading+(user_turn>0.f ? 1.f : -1.f)*std::numbers::pi_v<float>*.5f),0.f}
                : rotate_wish(previous_wish,follow_angle);
            if(locked) {
                const bool lock_crouch=previous.needs_duck || previous.duck_delay>0;
                const int lock_delay=std::max(0,previous.duck_delay
                    -static_cast<int>(cmd->command_number-previous.planned_command));
                const int remaining=static_cast<int>(std::min<std::intptr_t>(horizon,
                    previous.deadline-cmd->command_number));
                const bool posture_ok=!(lock_crouch && ramp.rise>0.f && ramp.speed<=0.f);
                // Another spot in the direction the mouse keeps pushing. Only a
                // real slip with the lock's posture replaces the current one.
                if(follow_on && posture_ok && std::fabs(follow_push)>=free_push_switch) {
                    const auto toward=rotate_wish(previous_wish,follow_angle+follow_push);
                    float best_switch=-1.f;
                    for(const float extra : switch_offsets) {
                        if(out.traces>=trace_limit) break;
                        const auto opt=build_option(rotate_wish(toward,extra));
                        const auto forecast=simulate(opt,lock_crouch,horizon,lock_delay);
                        out.traces+=forecast.traces;
                        if(!forecast.hit || detail::same_edge_target(previous,forecast)) continue;
                        auto candidate=make_plan(opt,forecast,lock_crouch,lock_delay);
                        if(candidate.confidence<.35f) continue;
                        out.note_spot(forecast.position);
                        const float score=candidate.confidence-.004f*std::fabs(extra);
                        if(score<=best_switch) continue;
                        best_switch=score;++out.hits;
                        out.acted=true;out.candidate=candidate;out.forecast=forecast;
                    }
                    if(out.acted) {
                        out.reason="slip-switched";out.free_yaw=3;out.candidate.free_push=0.f;
                        return finish();
                    }
                }
                // The spot slides with the mouse along the same lip: the turn,
                // then half and a quarter of it if the full one no longer slips.
                if(follow_on && posture_ok && remaining>0) {
                    // Directional plan: the turn, then half and a quarter of it.
                    // Neutral plan: sideways toward the turn, then the diagonals.
                    std::array<math::vector3,3> wishes{};
                    std::array<bool,3> clamps{};
                    int wish_count=0;
                    if(neutral_plan) {
                        const float side=user_turn>0.f ? 1.f : -1.f;
                        for(const float degrees : {90.f,45.f,135.f}) {
                            const float yaw=heading+side*degrees*std::numbers::pi_v<float>/180.f;
                            wishes[wish_count]={std::cos(yaw),std::sin(yaw),0.f};clamps[wish_count++]=false;
                        }
                    } else for(const float scale : {1.f,.5f,.25f}) {
                        const float angle=follow_angle*scale;
                        if(std::fabs(angle)<.01f) break;
                        wishes[wish_count]=rotate_wish(previous_wish,angle);
                        clamps[wish_count++]=scale!=1.f || follow_angle!=user_turn;
                    }
                    for(int w=0;w<wish_count && out.traces<trace_limit;++w) {
                        const auto opt=build_option(wishes[w]);
                        const auto forecast=simulate(opt,lock_crouch,remaining,lock_delay);
                        out.traces+=forecast.traces;
                        if(!detail::same_edge_line(previous,forecast)) continue;
                        ++out.hits;out.note_spot(forecast.position);
                        auto candidate=make_plan(opt,forecast,lock_crouch,lock_delay);
                        candidate.deadline=std::min(candidate.deadline,previous.deadline+2);
                        candidate.free_push=neutral_plan ? 0.f : follow_push;
                        const bool clamped=clamps[w];
                        out.acted=true;out.candidate=candidate;out.forecast=forecast;
                        out.reason=clamped ? "slip-follow-clamped" : "slip-follow";
                        out.free_yaw=clamped ? 2 : 1;
                        return finish();
                    }
                }
                world_option(previous_wish,previous_turn);
                // Try small trajectory repairs toward the SAME contact before
                // abandoning it. Their order depends on the plan, never WASD.
                if(detail::surf_dot(previous_wish,previous_wish)>.5f) {
                    // Fine repairs first (Solace keeps the yaw inside a measured
                    // window and re-centres with +-0.125..1 deg steps).
                    for(float degrees : {-.5f,.5f,-1.5f,1.5f,-5.f,5.f,-12.f,12.f})
                        world_option(rotate_wish(previous_wish,degrees),previous_turn);
                }
                // A delayed-duck plan counts down (lock_delay); at 0 the duck is pressed.
                for(int i=0;i<option_count && out.traces<trace_limit && posture_ok;++i) {
                    const auto forecast=simulate(options[i],lock_crouch,remaining,lock_delay);
                    out.traces+=forecast.traces;
                    if(detail::same_edge_target(previous,forecast)) {
                        ++out.hits;out.note_spot(forecast.position);
                        auto candidate=make_plan(options[i],forecast,lock_crouch,lock_delay);
                        candidate.target_position=previous.target_position;
                        candidate.target_normal=previous.target_normal;candidate.deadline=previous.deadline;
                        candidate.free_push=follow_push;
                        out.acted=true;out.candidate=candidate;out.forecast=forecast;out.reason="slip-locked";
                        return finish(); // W/A/S/D and alternative edges do not compete with a viable plan.
                    }
                }
            }
            // Revalidate the same WORLD intent first, even after a camera turn;
            // with free yaw, the intent turned by the mouse comes first.
            if(previous.valid && previous.steered && !previous.approaching) {
                if(follow_on) {
                    world_option(followed_wish,neutral_plan ? 0.f : previous_turn);
                    for(const float degrees : follow_fan) world_option(rotate_wish(followed_wish,degrees));
                }
                world_option(previous_wish,previous_turn);
            }
            for(const auto move:search_moves)
                add({move.x,move.y,0.f,0.f},wish_direction(view_yaw,move.x,move.y));
            const auto user_wish=wish_direction(view_yaw,base->forwardmove(),base->leftmove());
            // Fill gaps between camera-relative digital directions. The fan is
            // velocity-relative, so it follows the fall while the camera is free.
            for(int i=0;i<16;++i) {
                const float yaw=heading+static_cast<float>(i)*std::numbers::pi_v<float>/8.f;
                world_option({std::cos(yaw),std::sin(yaw),0.f});
            }
            float best=-1.f;
            // Outcome of each straight option in the current posture at its
            // deepest pass: -1 unknown, 0 fell past, 1 landed, 2 slip.
            std::array<int,48> outcome{};outcome.fill(-1);
            std::array<int,48> outcome_ticks{};
            std::array<int,48> outcome_depth{};
            // Amortized deep passes: where the previous command ran out of
            // budget the next one starts (plain static, create-move thread).
            static int deep_cursor=0;
            // Near contacts across all directions before spending the shared
            // budget on distant speculative paths. Never exceed 768 traces.
            bool exhausted=false;
            // Options of a pass in budget order: the revalidated previous intent
            // first (index 0 when present), then the rest rotated from where the
            // previous command ran out of budget. [begin,end) is the option
            // range; the curved fallback runs its own range without the cursor.
            const auto run_passes=[&](int begin,int end,bool main) {
            const bool pinned=main && previous.valid && previous.steered && !previous.approaching && end>begin;
            for(const int depth : {4,12,32,48}) {
            const int pass_horizon=std::min(depth,horizon);
            const bool rotate=main && depth>=12;
            for(int phase=0;phase<2 && !exhausted;++phase) {
                // Phase 1: late ducks (pressed 3 or 6 commands from now). Only
                // after every option had its stand/duck-now forecast.
                if(phase==1 && (depth<12 || keep_duck || ramp.rise<=0.f || ramp.speed<=0.f)) break;
                const int first=begin+(pinned ? 1 : 0);
                const int span=end-first;
                const int start=rotate && span>0 ? deep_cursor%span : 0;
                for(int step=0;step<end-begin && !exhausted;++step) {
                    const int index=pinned && step==0 ? begin : first+(start+step-(pinned ? 1 : 0))%std::max(span,1);
                    const auto& option=options[index];
                    for(const auto mode:search_duck_modes) {
                        if((mode.delay>0)!=(phase==1)) continue;
                        // A partially crouched hull must keep interpolating while
                        // held. Do not invent a frozen partial hull or instant stand.
                        if(!mode.crouch && keep_duck && ramp.rise>0.f) continue;
                        if(mode.crouch && (ramp.rise<=0.f || ramp.speed<=0.f)) continue;
                        if(out.traces>=trace_limit) {
                            if(rotate && span>0) deep_cursor=index-first;
                            exhausted=true;break;
                        }
                        const auto forecast=simulate(option,mode.crouch,pass_horizon,mode.delay);
                        out.traces+=forecast.traces;
                        if(!mode.crouch && option.turn==0.f && depth>=outcome_depth[index]) {
                            outcome_depth[index]=depth;outcome_ticks[index]=forecast.ticks;
                            outcome[index]=forecast.hit ? 2 : forecast.landed ? 1 : (forecast.ticks>=pass_horizon ? 0 : -1);
                        }
                        if(!forecast.hit) continue;
                        ++out.hits;out.note_spot(forecast.position);
                        const bool crouch=keep_duck || mode.crouch;
                        auto candidate=make_plan(option,forecast,crouch,keep_duck ? 0 : mode.delay);
                        if(candidate.confidence<.35f) continue;
                        // Prefer a small correction and a revalidated previous input
                        // over alternating equally plausible left/right solutions.
                        const auto correction=detail::surf_sub(option.wish,user_wish);
                        float score=candidate.confidence-.02f*std::sqrt(detail::surf_dot(correction,correction));
                        // Pressing now is simpler than a plan that depends on a later press.
                        if(candidate.duck_delay>0) score-=.03f;
                        // Free yaw: continuity is with the intent the mouse turned.
                        const auto continuity=detail::surf_sub(option.wish,followed_wish);
                        if(previous.valid && previous.steered && detail::surf_dot(continuity,continuity)<.000001f
                            && std::fabs(option.turn-previous_turn)<.0001f
                            && candidate.needs_duck==previous.needs_duck) score+=.06f;
                        if(score<=best) continue;
                        best=score;out.acted=true;out.candidate=candidate;out.forecast=forecast;
                    }
                }
                // A stand/duck-now plan wins outright: late ducks are a fallback.
                if(out.acted) break;
            }
            if(out.acted || exhausted || out.traces>=trace_limit || depth>=horizon) break;
            }
            };
            run_passes(0,option_count,true);
            // ---- Solace boundary search (0x1801EA020, RE 2026-10-14): a slip lies
            // between a direction that LANDS on the ledge and a neighbour that
            // FALLS PAST it - a window of hundredths of a degree the 22.5 deg fan
            // never samples. Bisect the wish yaw between the closest such pair,
            // then measure the hitting window and aim at its centre.
            if(!out.acted && !exhausted && out.traces<trace_limit) {
                struct sample { float yaw{}; int outcome{}; int ticks{}; };
                std::array<sample,48> seen{};
                int seen_count=0;
                for(int i=0;i<option_count;++i)
                    if((outcome[i]==0 || outcome[i]==1) && options[i].turn==0.f && detail::surf_dot(options[i].wish,options[i].wish)>.5f)
                        seen[seen_count++]={std::atan2(options[i].wish.y,options[i].wish.x),outcome[i],outcome_ticks[i]};
                std::sort(seen.begin(),seen.begin()+seen_count,[](const sample& a,const sample& b){return a.yaw<b.yaw;});
                // Every landed/passed neighbour pair, nearest contact first (then
                // the narrowest gap); with free yaw the pair nearest the mouse
                // direction leads. Up to bisect_max_pairs are bisected: a spot the
                // first pair misses can sit between two other fan directions.
                struct boundary { int index{}; float gap{}; int ticks{}; float aim{}; };
                std::array<boundary,48> pairs{};
                int pair_count=0;
                const float aim_yaw=std::atan2(followed_wish.y,followed_wish.x);
                for(int i=0;i<seen_count && seen_count>1;++i) {
                    const auto& a=seen[i];const auto& b=seen[(i+1)%seen_count];
                    if(a.outcome==b.outcome) continue;
                    float gap=b.yaw-a.yaw;
                    if(gap<=0.f) gap+=2.f*std::numbers::pi_v<float>;
                    if(gap>bisect_max_gap) continue;
                    const float mid=a.yaw+gap*.5f;
                    const float aim=follow_on ? std::fabs(std::remainder(mid-aim_yaw,2.f*std::numbers::pi_v<float>)) : 0.f;
                    pairs[pair_count++]={i,gap,std::max(a.ticks,b.ticks),aim};
                }
                std::sort(pairs.begin(),pairs.begin()+pair_count,[](const boundary& a,const boundary& b) {
                    if(a.aim!=b.aim) return a.aim<b.aim;
                    if(a.ticks!=b.ticks) return a.ticks<b.ticks;
                    return a.gap<b.gap;
                });
                for(int p=0;p<std::min(pair_count,bisect_max_pairs) && !out.acted && out.traces<trace_limit;++p) {
                    const int pair=pairs[p].index,pair_ticks=pairs[p].ticks;
                    const auto& first=seen[pair];const auto& second=seen[(pair+1)%seen_count];
                    float landed_yaw=first.outcome==1 ? first.yaw : second.yaw;
                    float passed_yaw=first.outcome==1 ? second.yaw : first.yaw;
                    if(passed_yaw-landed_yaw>std::numbers::pi_v<float>) passed_yaw-=2.f*std::numbers::pi_v<float>;
                    if(landed_yaw-passed_yaw>std::numbers::pi_v<float>) passed_yaw+=2.f*std::numbers::pi_v<float>;
                    const int probe_horizon=std::min(horizon,pair_ticks+4);
                    const auto probe=[&](float yaw) {
                        const auto opt=build_option({std::cos(yaw),std::sin(yaw),0.f});
                        auto f=simulate(opt,false,probe_horizon,0);
                        out.traces+=f.traces;
                        return std::pair{opt,f};
                    };
                    std::optional<std::pair<option,detail::slip_forecast>> hit{};
                    float hit_yaw{};
                    for(int step=0;step<bisect_steps && out.traces<trace_limit;++step) {
                        const float mid=(landed_yaw+passed_yaw)*.5f;
                        auto [opt,f]=probe(mid);
                        ++out.bisect_probes;
                        if(f.hit) {hit=std::pair{opt,f};hit_yaw=mid;break;}
                        (f.landed ? landed_yaw : passed_yaw)=mid;
                        if(std::fabs(landed_yaw-passed_yaw)<bisect_min_rad) break;
                    }
                    if(hit) {
                        // Window edges: a few halvings toward each side, then the centre.
                        float lo=hit_yaw,hi=hit_yaw,toward_land=landed_yaw,toward_pass=passed_yaw;
                        for(int step=0;step<bisect_window_steps && out.traces<trace_limit;++step) {
                            const float m=(lo+toward_land)*.5f;
                            auto [opt,f]=probe(m);++out.bisect_probes;
                            if(f.hit) lo=m; else toward_land=m;
                        }
                        for(int step=0;step<bisect_window_steps && out.traces<trace_limit;++step) {
                            const float m=(hi+toward_pass)*.5f;
                            auto [opt,f]=probe(m);++out.bisect_probes;
                            if(f.hit) hi=m; else toward_pass=m;
                        }
                        const float centre=(lo+hi)*.5f;
                        if(std::fabs(centre-hit_yaw)>1.e-4f && out.traces<trace_limit) {
                            auto [opt,f]=probe(centre);++out.bisect_probes;
                            if(f.hit) {hit=std::pair{opt,f};}
                        }
                        out.note_spot(hit->second.position);
                        auto candidate=make_plan(hit->first,hit->second,keep_duck,0);
                        if(candidate.confidence>=.35f) {
                            ++out.hits;out.acted=true;out.candidate=candidate;out.forecast=hit->second;
                            out.bisected=true;
                        }
                    }
                }
            }
            // Curved options (the player's keys continuing the mouse turn) only
            // with budget left and no straight plan: in game they were never
            // chosen (log 10-10) while taking ~1/3 of the budget from the fan.
            if(!out.acted && !exhausted && out.traces<trace_limit
                && std::isfinite(user_turn) && std::fabs(user_turn)>=turn_rate_fallback_min
                && detail::surf_dot(user_wish,user_wish)>.5f) {
                const int curved_begin=option_count;
                for(const float fraction:turn_fractions) world_option(user_wish,user_turn*fraction);
                if(option_count>curved_begin) run_passes(curved_begin,option_count,false);
            }
            if(out.acted) {
                out.reason=out.bisected ? "slip-bisected" : "slip-steered";
                // Still the turned intent: keep counting the push past its window.
                const auto same=detail::surf_sub(out.candidate.world_wish,followed_wish);
                if(follow_on && detail::surf_dot(same,same)<.000001f) {
                    out.candidate.free_push=follow_push;
                    if(follow_angle!=0.f) out.free_yaw=follow_angle!=user_turn ? 2 : 1;
                }
            }
            return finish();
        }

        template<class Trace>
        steer_attempt search_approach(systems::input::usercmd* cmd,const detail::contact_probe& probe,
            const edgebug_limits& limits,const detail::edgebug_candidate& previous,bool crouched,Trace&& trace,bool hold_crouch=false,
            float user_turn=0.f,bool follow=true)
        {
            steer_attempt out{};
            // Keep the restored crouch path intact. New positional acquisition
            // uses the live standing hull and no speculative posture transition.
            const auto& state=systems::g_prediction.pre();
            const bool continuing=previous.approaching && detail::edge_lock_live(previous,cmd->command_number,state.networked_origin);
            // Chain: a crouch held for the rest of the flight is a fixed hull, which
            // is exactly what the approach simulates (the probe carries it).
            if(!hold_crouch && ((crouched && !continuing) || probe.bbox.maxs.z<=detail::duck_hull_height)) return out;
            const auto base=cmd->csgo_user_cmd.mutable_base();
            const auto accel=CONVAR("sv_airaccelerate"),cap=CONVAR("sv_air_max_wishspeed"),quantize=CONVAR("sv_quantize_movement_input");
            const auto speed=memory::safe_read<float>(probe.services+SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
            if(!base || !base->viewangles() || !accel || !cap || !quantize || !speed) return out;
            const detail::surf_physics physics{probe.gravity,accel->get<float>(),*speed,cap->get<float>(),state.surface_friction,probe.standable};
            std::vector<detail::world_edge_segment> edges;
            if(continuing) edges.push_back(previous.approach_edge);
            else {
                std::scoped_lock lock(g_forecast_mutex);
                if(std::chrono::steady_clock::now()-g_world_edges_time>std::chrono::milliseconds(750)) return out;
                edges=g_world_edges;
            }
            const int horizon=continuing ? static_cast<int>(std::min<std::intptr_t>(limits.horizon,previous.deadline-cmd->command_number)) : limits.horizon;
            // v19: every edge the fall can still reach, ranked by how much of the
            // reachable lateral distance (air strafing) it needs - not only the
            // nearest to a straight-line landing guess. Trace free.
            if(!continuing) {
                std::vector<std::pair<float,detail::world_edge_segment>> ranked;
                ranked.reserve(edges.size());
                for(const auto& e:edges) {
                    const float rank=detail::approach_edge_rank(state.networked_origin,state.networked_velocity,
                        probe.bbox.mins,probe.bbox.maxs,e,probe.gravity,physics.air_wish,horizon);
                    if(rank>=0.f) ranked.emplace_back(rank,e);
                }
                std::stable_sort(ranked.begin(),ranked.end(),[](const auto& a,const auto& b){return a.first<b.first;});
                edges.clear();
                for(const auto& r:ranked) edges.push_back(r.second);
                out.edges=static_cast<int>(edges.size());
            } else out.edges=1;
            constexpr int approach_budget=approach_trace_budget;
            // Free yaw: while an approach owns the fall, the mouse turn slides
            // its spot along the same edge (approach_edge turns it into units).
            const float turn=continuing && follow && std::isfinite(user_turn) && user_turn!=0.f
                && std::fabs(user_turn)<=free_yaw_follow_max ? user_turn : 0.f;
            const int edge_count=static_cast<int>(std::min<std::size_t>(edges.size(),approach_max_edges));
            // Pass 0: each edge at its arrival spot. Pass 1 (nothing caught):
            // more spots along the same edges - a lip whose arrival point does
            // not catch can still catch a little to either side.
            // Entry presim commands shared by every edge and spot of this search.
            int presim_ticks=detail::approach_presim_ticks;
            for(int pass=0;pass<2 && !out.acted;++pass)
            for(int i=0;i<edge_count && out.traces<approach_budget;++i) {
                const auto plan=detail::approach_edge(state.networked_origin,state.networked_velocity,
                    probe.bbox.mins,probe.bbox.maxs,edges[i],base->viewangles()->y(),quantize->get<bool>(),
                    physics,horizon,approach_budget-out.traces,trace,turn,pass==1,
                    continuing && previous.target_valid ? &previous.target_position : nullptr,&presim_ticks);
                out.traces+=plan.traces;
                if(!plan.valid) {
                    if(pass==0) ++out.approach_fails[std::clamp(static_cast<int>(plan.fail),0,5)];
                    continue;
                }
                // Continuing: the same lip, the spot may have slid along it.
                if(continuing && !detail::same_edge_line(previous,plan.forecast)) continue;
                const bool slid=plan.along_shift!=0.f;
                auto candidate=make_candidate(plan.forecast,{},state.networked_origin,limits.horizon,false,
                    plan.control.forward,plan.control.left);
                candidate.steered=candidate.approaching=candidate.target_valid=true;
                candidate.approach_edge=plan.edge;candidate.world_wish=plan.wish;
                candidate.yaw_delta=plan.control.yaw_delta;candidate.release_when=plan.control.release_when;
                candidate.target_position=continuing && !slid ? previous.target_position : plan.forecast.contact_position;
                candidate.target_normal=plan.forecast.contact_normal;
                candidate.next_position=plan.forecast.path[1];candidate.planned_command=cmd->command_number;
                candidate.deadline=!continuing ? cmd->command_number+plan.forecast.ticks+2
                    : slid ? std::min<std::intptr_t>(cmd->command_number+plan.forecast.ticks+2,previous.deadline+2) : previous.deadline;
                out.acted=true;out.candidate=candidate;out.forecast=plan.forecast;
                out.note_spot(plan.forecast.position);
                out.approach_spread=pass;
                if(continuing && turn!=0.f && slid) out.free_yaw=1;
                out.reason=pass ? "edge-approach-spot" : continuing && turn!=0.f && slid ? "edge-approach-follow" : "edge-approach";
                return out;
            }
            return out;
        }
		// Which phase the tick ended in, why, and what the candidate looks like.
		// The feature rejects a tick at a dozen gates and the telemetry only lands
		// in the log every 5 s, so this is what tells a trace-side false positive
		// apart from an input that never took effect, while actually playing.
		void draw_readout( xdraw::draw_list& draw_list, const state_readout& readout )
		{
			char lines[ 6 ][ 56 ]{};
			auto count{ 0 };

			const auto push = [ & ]( const char* format, auto... args )
				{
					if ( count >= static_cast< int >( std::size( lines ) ) )
						return;
					std::snprintf( lines[ count ], sizeof( lines[ 0 ] ), format, args... );
					++count;
				};

			push( "%s", "[ EDGEBUG ]" );
			const bool locked=readout.phase==detail::edgebug_phase::executing && readout.candidate.target_valid;
			push( "state: %s", locked ? (readout.candidate.approaching && readout.candidate.predicted_tick>4 ? "APPROACH" : "LOCKED") : detail::phase_name( readout.phase ) );

            if(readout.candidate.valid) push("contact: +%d ticks",readout.candidate.predicted_tick);
            if(readout.candidate.valid && readout.candidate.window_valid)
                push("spot: %.1f u",std::max(window_units(readout.candidate),0.f));
            push("hits: %d  misses: %d",readout.hits,readout.misses);

			if ( count <= 0 )
			{
				return;
			}

			constexpr auto pad_x{ 10.0f };
			constexpr auto pad_y{ 6.0f };
			constexpr auto gap{ 2.0f };

			auto width{ 0.0f };
			auto line_h{ 0.0f };
			for ( auto i = 0; i < count; ++i )
			{
				const auto measured = xdraw::measure_text( lines[ i ] );
				width = std::max( width, measured.first );
				line_h = std::max( line_h, measured.second );
			}

			if ( line_h <= 0.0f )
			{
				return;
			}

			width += pad_x * 2.0f;
			const auto height = static_cast< float >( count ) * line_h
				+ static_cast< float >( count - 1 ) * gap + pad_y * 2.0f;

			const auto viewport = xdraw::viewport_size( );
            const float screen_w=static_cast<float>(viewport.first),screen_h=static_cast<float>(viewport.second);
            if(screen_w<=0.f || screen_h<=0.f) return;
            auto& nx=settings::g_movement.edgebug_pos_x.value;
            auto& ny=settings::g_movement.edgebug_pos_y.value;
            const auto constrain=[](float& value,float screen,float extent) {
                if(!std::isfinite(value) || value<0.f) value=-1.f;
                else value=std::clamp(value,0.f,std::max(0.f,screen-extent)/screen);
            };
            constrain(nx,screen_w,width);constrain(ny,screen_h,height);
            float x{},y{};
            const bool grabbable=rendering::hud_drag(xui::fnv1a("hud_edgebug_status"),width,height,
                std::max(0.f,screen_w*.5f-width*.5f),
                std::clamp(screen_h*.5f+90.f,0.f,std::max(0.f,screen_h-height)),nx,ny,x,y);
            x=std::floor(x);y=std::floor(y);

			// Slipping right now is the one thing worth colouring: it is the only
			// line here that reports a result instead of a prediction.
			const xdraw::color accent = readout.slipped
				? xdraw::color{ 126, 232, 168, 255 }
				: xdraw::color{ 198, 196, 214, 255 };
			const xdraw::color dim{ accent.r, accent.g, accent.b, 150 };

			draw_list.rect_filled( x, y, width, height, { 12, 14, 20, 170 }, xdraw::corner_radius{ 8.0f } );
            if(grabbable) draw_list.rect(x-2.f,y-2.f,width+4.f,height+4.f,accent,xdraw::corner_radius{8.f});

			auto text_y = y + pad_y;
			for ( auto i = 0; i < count; ++i )
			{
				draw_list.text( x + pad_x, text_y, lines[ i ], i == 0 ? accent : dim );
				text_y += line_h + gap;
			}
		}

	} // namespace

    // Pixel Surf v20 steers toward the side faces of these edges too
    // (declared in pixel_surf_forecast.hpp). Plain values, under the lock.
    int copy_world_edges(detail::world_edge_segment* out,int capacity)
    {
        if(!out || capacity<=0) return 0;
        std::scoped_lock lock(g_forecast_mutex);
        if(g_world_edges.empty()
            || std::chrono::steady_clock::now()-g_world_edges_time>std::chrono::milliseconds(750)) return 0;
        const int count=std::min(capacity,static_cast<int>(g_world_edges.size()));
        std::copy_n(g_world_edges.begin(),count,out);
        return count;
    }

	void edgebug::on_create_move( systems::input::usercmd* cmd )
	{
		this->m_active_this_tick = false;
		// 10-10 noite: safe mode bloqueia (edgebug e humanamente dificil, pattern
		// server-side de queda-no-angulo-exato e flaggavel pelo VACNet).
		if ( features::movement_safe_blocked( ) )
			return;
        static detail::edgebug_prediction_check prediction_check{};
        static detail::edgebug_lag_probe lag_probe{};
        // Movement/jump keys sent by the steering last command (edges only on
        // real transitions, hand-back flags what changed). Plain values.
        static detail::sent_buttons sent{};
        struct keys_guard {
            detail::sent_buttons& buttons;
            systems::input::usercmd* cmd{};
            bool keep{};
            ~keys_guard() {
                if(keep) return;
                if(cmd) buttons.hand_back(cmd->buttons.value,cmd->buttons.value_changed,cmd->command_number);
                else buttons={};
            }
        } keys{sent,cmd};
        // Measured drift of acted commands (EMA of [edgebug prediction] xy).
        static float drift_ema{-1.f};
        static int drift_checks{};
        // World geometry is useful before jumping too; scan independently of
        // the on-ground, rising, candidate and cooldown gates below.
        update_world_edges(cmd);

		detail::edgebug_diagnostics report{};
		report.enabled = settings::g_movement.edgebug.value;

		// Every other feature that SETS a button pairs value with value_changed
		// (legit.cpp); only strips get away with value alone. Setting
		// value by itself never produced a press edge, which is why
		// m_flDuckAmount stayed at 0.000 through four consecutive ducked ticks -
		// the duck this feature asked for was never happening at all.
		//
		// A guard so every early return still resolves the edge, and the rule
		// holds: one edge on press, one on release, never spammed per tick.
		struct duck_edge
		{
			systems::input::usercmd* cmd{};
			bool* held{};
			bool want{};
            proto::subtick_move_step* reserved{};
			// jumpbug is the feature in this codebase that provably ducks in the
			// air, and it does NOT do it through buttons.value - it emits a
			// subtick step (set_button/set_pressed/set_when). Dropping that when
			// this moved to a tick-level button is what left m_flDuckAmount at
			// 0.000 across 18 ducked ticks. Emit both: the subtick carries the
			// transition, the button mask carries the held state.
			void edge( bool pressed ) const
			{
				const auto base = cmd->csgo_user_cmd.mutable_base( );
				if ( !base )
					return;
				const auto step = reserved ? reserved : systems::g_input.acquire_subtick_step( base->mutable_subtick_moves( ) );
				if ( !step )
					return;
				step->set_button( cstypes::command_buttons::in_duck );
				step->set_pressed( pressed );
				step->set_when( 0.0f );
				step->set_yaw_delta( 0.0f );
				step->set_analog_forward_delta( 0.0f );
				step->set_analog_left_delta( 0.0f );
			}

			~duck_edge( )
			{
				if ( !cmd || !held )
					return;
				const auto user_held = ( cmd->buttons.value & cstypes::command_buttons::in_duck ) != 0;
				if ( want )
				{
					if ( !*held && (!user_held || reserved) )
					{
						edge( true );
						cmd->buttons.value_changed |= cstypes::command_buttons::in_duck;
					}
					cmd->buttons.value |= cstypes::command_buttons::in_duck;
					*held = true;
				}
				else
				{
					// Do not fabricate a release over a crouch the player is
					// holding themselves.
					if ( *held && !user_held )
					{
						edge( false );
						cmd->buttons.value_changed |= cstypes::command_buttons::in_duck;
					}
					*held = false;
				}
			}
		} duck{ cmd, &this->m_ducking };

		if ( !cmd || !settings::g_movement.edgebug.value )
		{
			report.reason = "disabled";
            prediction_check={};drift_ema=-1.f;drift_checks=0;g_chain={};
			this->m_machine = {};
			clear_forecast( );
			publish_readout( this->m_machine, report.reason, 0.0f );
			return;
		}

		auto limits = read_limits( );
		const auto& prestate = systems::g_prediction.pre( );
		report.vz = prestate.networked_velocity.z;
		report.speed_2d = prestate.networked_velocity.length_2d( );
        const auto local = systems::g_local.get();
        // Mouse turn of the player between consecutive commands (camera yaw as
        // it arrives, before this feature steers). Feeds the curved options.
        static std::uintptr_t turn_pawn{};
        static std::intptr_t turn_command{};
        static float turn_yaw{}, user_turn{};
        if(const auto incoming=cmd->csgo_user_cmd.mutable_base();
            incoming && incoming->viewangles() && std::isfinite(incoming->viewangles()->y())) {
            if(cmd->command_number!=turn_command || turn_pawn!=local.pawn) {
                const float yaw=incoming->viewangles()->y();
                const bool consecutive=turn_pawn==local.pawn && cmd->command_number==turn_command+1;
                user_turn=consecutive ? measured_turn(yaw-turn_yaw) : 0.f;
                turn_pawn=local.pawn;turn_command=cmd->command_number;turn_yaw=yaw;
            }
        } else {turn_pawn=0;user_turn=0.f;}
        report.user_turn=user_turn;
        const auto prediction_error=prediction_check.observe(local.pawn,cmd->command_number,prestate.networked_origin);
        report.prediction_checked=prediction_error.valid;
        report.prediction_xy=prediction_error.xy;report.prediction_z=prediction_error.z;
        if(prediction_error.valid) {
            drift_ema=drift_ema<0.f ? prediction_error.xy : drift_ema*.9f+prediction_error.xy*.1f;
            drift_checks=std::min(drift_checks+1,1000);
        }
        // v19: commit further out only where the prediction is measured to hold.
        if(drift_checks>=extended_min_checks && drift_ema>=0.f && drift_ema<extended_drift_limit)
            limits.horizon=extended_horizon;
        report.horizon=limits.horizon;
        const auto on_ground=(prestate.flags & cstypes::entity_flags::on_ground)!=0;
        {
            const auto lag=lag_probe.observe(local.pawn,cmd->command_number,prestate.networked_velocity,!on_ground);
            report.lag_checked=lag.valid;report.lag0=lag.lag0;report.lag1=lag.lag1;
            report.lag_actual=lag.actual;report.lag_model=lag.model;
            // User input unless this command's steering is recorded below.
            lag_probe.record(cmd->command_number,{},false);
            // Decides analog vs yaw-pulse steering.
            if(const auto quantize=CONVAR("sv_quantize_movement_input"))
                report.quantize=quantize->get<bool>() ? 1 : 0;
        }
        if (this->m_machine.identity && this->m_machine.identity!=local.pawn)
            this->m_ducking=false;
        report.slipped=this->m_machine.observe(local.pawn,cmd->command_number,
            prestate.networked_velocity.z,on_ground,limits.window_pad);

		const auto previous_candidate=this->m_machine.candidate;
		this->m_machine.begin( report.slipped, on_ground );

		// Phases and counters have to resolve on EVERY exit path: a gate that
		// returns silently is exactly what the readout exists to make visible.
		struct tick_epilogue
		{
			edgebug* self{};
			const detail::edgebug_diagnostics* report{};
			int cooldown{};

			~tick_epilogue( )
			{
				const auto& candidate=self->m_machine.candidate;
                const bool changed=self->m_active_this_tick && (candidate.needs_duck
                    || candidate.input_changed);
                self->m_machine.end( changed, cooldown );
				publish_readout( self->m_machine, report->reason, report->vz );
			}
		} epilogue{ this, &report, limits.cooldown };

		if ( !local.pawn || !local.is_alive )
		{
			report.reason = "no-pawn";
			g_chain={};
			clear_forecast( );
			return;
		}

		const auto move_type = memory::safe_read<std::uint8_t>( local.pawn + SCHEMA( "C_BaseEntity", "m_nActualMoveType"_hash ) );
		if ( !move_type || *move_type == cstypes::move_type::ladder || *move_type == cstypes::move_type::noclip )
		{
			report.reason = !move_type ? "invalid-movetype" : *move_type == cstypes::move_type::noclip ? "noclip" : "ladder";
			clear_forecast( );
			return;
		}

		if ( prestate.flags & cstypes::entity_flags::on_ground )
		{
			report.reason = "on-ground";
			g_chain={};
			clear_forecast( );
			return;
		}

        // A validated approach can begin on the way up: its forecast includes
        // the apex and the later downward collision. Other duck/strafe searches
        // remain falling-only below.
        const bool rising=prestate.networked_velocity.z>0.f;

        // Pixel Surf runs later in create_move, so this reads the previous
        // command's confirmation. Do not crouch a held surf out of its lip.
        // A resumed fall immediately releases this priority.
        if ((settings::g_movement.pixel_surf.value || settings::g_movement.texture_bug.value)
            && g_pixel_surf.contact_confirmed() && prestate.networked_velocity.z>=-8.3f) {
            report.reason="pixel-surf-contact";
            clear_forecast();
            return;
        }

        // The Pixel route owns a validated approach before contact as well.
        // Reading the previous command here prevents Edge from taking over at
        // the apex, when the Pixel route changes from rising to falling.
        if((settings::g_movement.pixel_surf.value || settings::g_movement.texture_bug.value) && g_pixel_surf.route_planned()) {
            report.reason="pixel-route-priority";clear_forecast();return;
        }

        // Edge acquisition must not interrupt a Pixel/Texture entry already
        // executing (Surf dispatch runs after Edge, so this is last command's).
        // v26: also while falling - the Pixel search now targets the same
        // ledge edges, and the edge it is steering onto is its own.
        if((settings::g_movement.pixel_surf.value || settings::g_movement.texture_bug.value)
            && g_pixel_surf.active_this_tick()) {
            report.reason="pixel-entry-priority";clear_forecast();return;
        }

        // Chain (RE 2026-10-14, MOVEMENT_RE_20261014.md): the observed arrest
        // completes this target, and the SAME command searches the next edge -
        // returning here handed the tick to Pixel Surf/Jump Bug and released
        // the crouch. A crouch this feature holds stays held for the rest of the
        // flight: a new one is refused for 0.4 s (and costs DuckSpeed), and the
        // forecasts only model the current hull, not it growing back.
        auto& chain=g_chain;
        if(chain.pawn!=local.pawn || cmd->command_number-chain.command>chain_max_commands) chain.hold=false;
        if(report.slipped) {
            chain.pawn=local.pawn;chain.command=cmd->command_number;
            chain.hold=this->m_ducking;
            report.reason="slip-confirmed";clear_forecast();
            this->m_active_this_tick=true;   // the tick of the arrest stays Edge Bug's
        }
        const bool chain_open=chain.pawn==local.pawn && chain.command!=0 && cmd->command_number-chain.command<=chain_max_commands;
        report.chain_open=chain_open;
        if(chain.hold && chain_open && this->m_ducking) duck.want=true;
        else chain.hold=false;
        const bool chain_hold=chain.hold;

		// Briefly settle after observed success. Losing a candidate is not
        // a completed attempt and must not suppress correction during this fall.
		if ( this->m_machine.muted( ) )
		{
			report.reason = "cooldown";
			clear_forecast( );
			return;
		}

        const auto probe=detail::make_contact_probe(local.pawn,&report.probe_reason);
        if (!probe || !detail::finite_vector(prestate.networked_origin)
            || !detail::finite_vector(prestate.networked_velocity)) {
            report.reason="probe-or-invalid-state";clear_forecast();return;}

        // Two passes, the way a working implementation decides it: simulate the
        // fall ahead and ask whether vertical velocity enters the slipping
        // window - once with the feet where they are, once with them raised by a
        // duck. The window IS the edgebug: a corner clip zeroes vz during the
        // move and the closing half-gravity leaves it at -6.25 while the player
        // is still airborne, where an ordinary landing would ground them at 0.
        //
        // This replaces recognising the corner from lip geometry. Telemetry on
        // Nuke showed that approach firing on 42-66 u/s near-vertical drops while
        // every 200-450 u/s pass went by as sweep-miss: the geometry could not
        // tell an edgebug apart from standing on a ledge, and the velocity window
        // does it exactly.
        // Re-decide every tick instead of latching a hold. m_flDuckSpeed is 8, so
        // the hull needs ~8 ticks to finish rising and the forecast can only find
        // the slip 16 ticks out - but holding blind for 16 ticks means acting on
        // a path the player has been strafing away from the whole time, which is
        // why both committed attempts missed.
        //
        // Re-forecasting is self-correcting: m_flDuckAmount is read live, so each
        // tick asks "given how far the hull has ALREADY risen, is the slip still
        // reachable?". The duck stays down while the answer is yes and releases
        // when it stops being true, which is the correct response to drift rather
        // than thrashing. The blind hold existed to stop air-crouching, and that
        // turned out to be the broken support probe, not the cadence.
        // Movement and support must use the same full hull. An inset support
        // test reports a false slip when the feet still overlap the platform.
        // As the predicted feet rise, shrink the top by the same amount; moving
        // an unchanged standing hull upwards invents collisions with ceilings.
        const auto sweep=[&](auto from,auto to,float raised=0.f) {
            auto simulated=*probe;
            simulated.bbox.maxs.z-=raised;
            return simulated.trace(from,to);
        };
        const auto support=sweep;
        const auto base=cmd->csgo_user_cmd.mutable_base();
        const auto accel=CONVAR("sv_airaccelerate");
        const auto wishcap=CONVAR("sv_air_max_wishspeed");
        const auto maxspeed=memory::safe_read<float>(probe->services
            +SCHEMA("CPlayer_MovementServices","m_flMaxspeed"_hash));
        if (!base || !base->viewangles() || !accel || !wishcap || !maxspeed
            || !std::isfinite(base->viewangles()->y()) || !std::isfinite(base->forwardmove())
            || !std::isfinite(base->leftmove()) || std::fabs(base->forwardmove())>1.f
            || std::fabs(base->leftmove())>1.f) {
            report.reason="invalid-command-physics";clear_forecast();return;
        }
        const auto quantize_convar=CONVAR("sv_quantize_movement_input");
        const bool quantize_on=quantize_convar && quantize_convar->get<bool>();
        detail::air_input current_air{};
        current_air.wish_dir=wish_direction(base->viewangles()->y(),base->forwardmove(),base->leftmove());
        current_air.max_speed=*maxspeed*std::min(1.f,std::hypot(base->forwardmove(),base->leftmove()));
        current_air.accelerate=accel->get<float>();
        current_air.max_wishspeed=wishcap->get<float>();
        current_air.friction=prestate.surface_friction;
        if (!std::isfinite(*maxspeed) || *maxspeed<=0.f || *maxspeed>10000.f
            || !std::isfinite(current_air.accelerate) || current_air.accelerate<=0.f
            || !std::isfinite(current_air.max_wishspeed) || current_air.max_wishspeed<=0.f
            || !std::isfinite(current_air.friction) || current_air.friction<0.f) {
            report.reason="invalid-command-physics";clear_forecast();return;
        }


        // Read the real duck interpolation rather than assuming a snap. The rise
        // is whatever is left between the CURRENT hull and duck height, so an
        // already-ducked hull reports zero.
        const float duck_rise=std::clamp(probe->bbox.maxs.z-detail::duck_hull_height,0.f,32.f);
        detail::duck_ramp ramp{};
        {
            const auto amount=memory::safe_read<float>(probe->services
                +SCHEMA("CCSPlayer_MovementServices","m_flDuckAmount"_hash));
            const auto speed=memory::safe_read<float>(probe->services
                +SCHEMA("CCSPlayer_MovementServices","m_flDuckSpeed"_hash));
            if (amount && speed && std::isfinite(*amount) && std::isfinite(*speed)
                && *amount>=0.f && *amount<=1.f && *speed>0.f && *speed<=100.f) {
                ramp.amount=*amount;
                ramp.speed=*speed;
            } else {
                // Fail closed: with no ramp data the ducked pass raises nothing
                // and can only report what the standing pass already would.
                ramp.amount=0.f;
                ramp.speed=0.f;
            }
            report.duck_amount=ramp.amount;
            report.duck_speed=ramp.speed;
            report.hull_z=probe->bbox.maxs.z;
            ramp.rise=duck_rise;
        }
        // A NEW crouch the game will refuse must not be planned (RE 10-14,
        // server Duck 0xaba100): it needs m_flDuckSpeed >= 1.5 and 0.4 s
        // (sv_timebetweenducks) since m_flLastDuckTime; every press and release
        // costs 2 DuckSpeed, recovered only walking on the ground. The forecast
        // assumed the crouch always works - the second edgebug of a flight was
        // planned on a refused duck and passed by.
        if(!this->m_ducking && ramp.speed>0.f) {
            const auto last=memory::safe_read<float>(probe->services+SCHEMA("CCSPlayer_MovementServices","m_flLastDuckTime"_hash));
            const auto tickbase=local.controller ? memory::safe_read<int>(local.controller+SCHEMA("CBasePlayerController","m_nTickBase"_hash)) : std::nullopt;
            const auto between=CONVAR("sv_timebetweenducks");
            const float wait=between ? between->get<float>() : .4f;
            const float now=tickbase ? static_cast<float>(*tickbase)*(1.f/64.f) : 0.f;
            const bool timer_ok=!last || !tickbase || !std::isfinite(*last) || now>=*last+(std::isfinite(wait) ? wait : .4f);
            if(ramp.speed<duck_speed_min || !timer_ok) {ramp.speed=0.f;report.duck_refused=true;}
        }

        // SEARCHING: from here on the tick has looked at the world. Nothing below
        // touches the command until a phase says EXECUTING.
        this->m_machine.searching();

        const auto standing=detail::forecast_slip(prestate.networked_origin,prestate.networked_velocity,
            probe->gravity,probe->standable,detail::duck_ramp{},limits.horizon,
            detail::slip_trace_budget,sweep,support,current_air,limits.window_pad);
        report.slip_traces=standing.traces;
        report.slip_ticks=standing.ticks;
        report.slip_vz=standing.vz;

        const auto show=[&](const detail::slip_forecast& forecast) {
            if (settings::g_movement.edgebug_indicator.value)
                build_forecast(forecast);
            else clear_forecast();
        };

        const bool user_duck=(cmd->buttons.value & cstypes::command_buttons::in_duck)!=0;
        steer_attempt steer{};
        if(previous_candidate.approaching || !detail::edge_lock_live(previous_candidate,cmd->command_number,prestate.networked_origin))
            steer=search_approach(cmd,*probe,limits,previous_candidate,user_duck || this->m_ducking,sweep,chain_hold,
                user_turn,!settings::g_movement.edgebug_lock_spot.value);
        if(!steer.acted && !rising) {
            const int used=steer.traces,edges=steer.edges;
            steer=search_movement(cmd,*probe,ramp,limits,prestate.networked_origin,
                prestate.networked_velocity,previous_candidate,user_duck || this->m_ducking,sweep,support,
                search_trace_budget-used,user_turn,!settings::g_movement.edgebug_lock_spot.value);
            steer.traces+=used;steer.edges=edges;
        } else if(steer.acted) steer.hits=std::max(steer.hits,1);
        report.slip_traces+=steer.traces;
        report.candidates=steer.hits;report.approach_edges=steer.edges;
        report.approach_fails=steer.approach_fails;
        if(steer.acted) {
            // W/A/S/D like Pixel Surf (lust.rip look): the world wish goes out on
            // the full-strength key combination nearest the camera, <= 22.5 deg
            // of command yaw, keeping last command's combination within 35 deg.
            // Same world direction, so the forecast that chose it still holds.
            if(quantize_on && detail::surf_dot(steer.candidate.world_wish,steer.candidate.world_wish)>.5f) {
                const bool consecutive=previous_candidate.valid && previous_candidate.steered
                    && cmd->command_number-previous_candidate.planned_command==1;
                const auto key=detail::encode_world_direction(steer.candidate.world_wish,base->viewangles()->y(),
                    consecutive ? previous_candidate.key : -1);
                if(key.index>=0) {
                    steer.candidate.forward_move=key.forward;steer.candidate.side_move=key.left;
                    steer.candidate.yaw_delta=key.yaw_delta;steer.candidate.release_when=0.f;
                    steer.candidate.key=key.index;
                }
            }
            const bool new_duck=steer.candidate.needs_duck && !this->m_ducking;
            if(!apply_steering(cmd,steer.candidate,new_duck,duck.reserved,&sent,local.pawn)) {
                report.reason="auto-subtick-budget";show(standing);return;
            }
            keys.keep=true;
            report.steered=true;report.key=steer.candidate.key;report.key_yaw=steer.candidate.yaw_delta;
            report.duck_delay=steer.candidate.duck_delay;report.chosen_distance=steer.candidate.impact_distance;
            report.chosen_turn=steer.candidate.turn_rate;
            report.free_yaw=steer.free_yaw;report.spots=steer.spot_count;report.approach_spread=steer.approach_spread;
            report.window_units=window_units(steer.candidate);
            duck.want=steer.candidate.needs_duck || chain_hold;
            report.corner=true;report.ducked=duck.want;
            report.slip_ticks=steer.candidate.predicted_tick;report.slip_vz=steer.candidate.predicted_vz;
            report.reason=steer.reason;report.scheduled=true;
            report.sample={prestate.networked_origin.x,prestate.networked_origin.y,prestate.networked_origin.z,
                prestate.networked_velocity.x,prestate.networked_velocity.y,prestate.networked_velocity.z,
                steer.forecast.vz,static_cast<float>(steer.forecast.ticks),steer.candidate.needs_duck ? ramp.rise : 0.f};
            this->m_machine.execute(steer.candidate);this->m_active_this_tick=true;
            if(steer.forecast.path_count>1)
                prediction_check.expect(local.pawn,cmd->command_number,steer.forecast.path[1]);
            lag_probe.record(cmd->command_number,steer.forecast.first_gain,true);
            show(steer.forecast);
            if(settings::g_movement.edgebug_indicator.value)
                publish_spots(steer.candidate,steer.spots.data(),steer.spot_count);
            return;
        }
        if(rising) {report.reason="rising";clear_forecast();return;}
        const auto miss_reason=[&](bool landed) {
            return landed ? "will-land" : "no-slip";
        };

        // Only an IMMINENT standing slip settles the tick. A standing hit 12 or
        // 40 ticks out is not something to stand aside for - over that long the
        // player is still strafing and the path will not hold - and returning on
        // it skipped the ducked pass entirely, which is why slip-pending reached
        // 74 of 75 detections with ducked=0.
        // The hull is already at duck height: there is no rise left to ask for,
        // so the question stops being "should I duck" and becomes "should I STAY
        // ducked". Treating rise==0 as nothing-to-do released the duck the very
        // tick it took effect, the hull stood back up, and the next tick pressed
        // again - hull swung 54..72 all window while every ducked tick still
        // measured 72, and m_flDuckSpeed showed partial values from the ramp
        // reversing. The forecast above already ran on the CURRENT hull, so its
        // answer is the right one to hold on.
        const bool already_ducked=ramp.rise<=0.f;
        if (already_ducked && this->m_ducking) {
            report.corner=standing.hit;
            if (standing.hit) {
                duck.want=true;
                this->m_active_this_tick=true;
                report.ducked=true;
                report.reason="slip-holding";
                this->m_machine.execute(make_candidate(standing,ramp,prestate.networked_origin,
                    limits.horizon,true,0.f,0.f));
                show(standing);
                return;
            }
            report.reason=miss_reason(standing.landed);
            show(standing);
            return;
        }

        if (standing.hit && standing.ticks<=detail::slip_commit_ticks) {
            // Already on course to slip: touching the duck would only move the
            // feet off the corner.
            report.corner=true;
            report.reason="slip-standing";
            this->m_active_this_tick=true;
            this->m_machine.execute(make_candidate(standing,ramp,prestate.networked_origin,
                limits.horizon,false,0.f,0.f));
            show(standing);
            return;
        }

        // A user-held crouch is theirs; never release it, and never stack an
        // automatic duck on top of one.
        if (cmd->buttons.value & cstypes::command_buttons::in_duck) {report.reason="crouch-held";show(standing);return;}

        if (already_ducked || ramp.speed<=0.f) {
            report.reason=miss_reason(standing.landed);show(standing);return;}

        const auto ducked=detail::forecast_slip(prestate.networked_origin,prestate.networked_velocity,
            probe->gravity,probe->standable,ramp,limits.horizon,
            std::max(0,detail::slip_trace_budget-standing.traces),sweep,support,
            current_air,limits.window_pad);
        report.slip_traces+=ducked.traces;

        if (!ducked.hit) {
            if (standing.hit) {
                report.corner=true;report.reason="slip-pending";
                this->m_machine.hold_candidate(make_candidate(standing,ramp,prestate.networked_origin,
                    limits.horizon,false,0.f,0.f));
                show(standing);return;}
            report.reason=miss_reason(standing.landed||ducked.landed);
            show(ducked.landed ? ducked : standing);
            return;
        }
        // Too far out to trust even with per-tick revalidation.
        if (ducked.ticks>limits.horizon) {
            report.corner=true;
            report.slip_ticks=ducked.ticks;
            report.slip_vz=ducked.vz;
            report.reason="slip-pending";
            this->m_machine.hold_candidate(make_candidate(ducked,ramp,prestate.networked_origin,
                limits.horizon,true,0.f,0.f));
            show(ducked);
            return;
        }

        report.slip_ticks=ducked.ticks;
        report.slip_vz=ducked.vz;
        report.corner=true;
        report.ducked=true;
        report.reason="slip-ducked";
        this->m_machine.execute(make_candidate(ducked,ramp,prestate.networked_origin,
            limits.horizon,true,0.f,0.f));
        show(ducked);

        // Hold the duck for the tick, exactly as the reference does on its second
        // pass. No subtick windows: the decision is which hull height to fall in,
        // not when inside this tick to toggle it.
        duck.want=true;
        this->m_active_this_tick=true;
        report.scheduled=true;
        report.sample={prestate.networked_origin.x,prestate.networked_origin.y,prestate.networked_origin.z,
            prestate.networked_velocity.x,prestate.networked_velocity.y,prestate.networked_velocity.z,
            ducked.vz,static_cast<float>(ducked.ticks),ramp.rise};
	}

	void edgebug::on_render( xdraw::draw_list& draw_list )
	{
		if ( !settings::g_movement.edgebug.value )
		{
			return;
		}

		landing_forecast forecast{};
		state_readout readout{};
        std::vector<detail::world_edge_segment> edges;
		{
			std::scoped_lock lock( g_forecast_mutex );
			forecast = g_forecast;
			readout = g_readout;
            if(std::chrono::steady_clock::now()-g_world_edges_time<std::chrono::milliseconds(750)) edges=g_world_edges;
		}

		if ( settings::g_movement.edgebug_indicator.value )
		{
            // Point on the nearest drawn edge within 24 u (the forecast stops
            // past support, so a mark at the raw origin would float).
            const auto on_edge=[&](const math::vector3& point,int* which=nullptr) -> std::optional<math::vector3> {
                std::optional<math::vector3> best;
                float closest=24.f*24.f;
                for(int i=0;i<static_cast<int>(edges.size());++i) {
                    const auto& edge=edges[i];
                    const auto span=detail::surf_sub(edge.b,edge.a);
                    const float length2=detail::surf_dot(span,span);
                    const float t=length2>0.f ? std::clamp(detail::surf_dot(detail::surf_sub(point,edge.a),span)/length2,0.f,1.f) : 0.f;
                    const auto foot=edge.a+span*t;
                    const auto delta=detail::surf_sub(point,foot);
                    if(detail::surf_dot(delta,delta)>=closest) continue;
                    closest=detail::surf_dot(delta,delta);best=foot;
                    if(which) *which=i;
                }
                return best;
            };
            int selected=-1;
            const auto contact=forecast.valid && forecast.corner ? on_edge(forecast.impact,&selected) : std::nullopt;
            for(int i=0;i<static_cast<int>(edges.size());++i) {
                const auto& edge=edges[i];
                const auto a=systems::g_view.project(edge.a),b=systems::g_view.project(edge.b);
                if(!systems::g_view.projection_valid(a) || !systems::g_view.projection_valid(b)) continue;
                const xdraw::color tint=i==selected ? xdraw::color{126,232,168,245} : xdraw::color{198,196,214,220};
                draw_list.line(a.x,a.y,b.x,b.y,{10,12,18,180},3.f);
                draw_list.line(a.x,a.y,b.x,b.y,tint,1.4f);
            }
            const auto ring=[&](const math::vector3& centre,float radius,xdraw::color color,float width) {
                constexpr int segments=48;
                for(int i=0;i<segments;++i) {
                    const auto point=[&](int index) {
                        const float angle=static_cast<float>(index)*2.f*std::numbers::pi_v<float>/segments;
                        return centre+math::vector3{std::cos(angle)*radius,std::sin(angle)*radius,.5f};
                    };
                    const auto a=systems::g_view.project(point(i)),b=systems::g_view.project(point(i+1));
                    if(!systems::g_view.projection_valid(a) || !systems::g_view.projection_valid(b)) continue;
                    draw_list.line(a.x,a.y,b.x,b.y,{10,12,18,190},width+2.f);
                    draw_list.line(a.x,a.y,b.x,b.y,color,width);
                }
            };
            // Free yaw: the whole stretch of lip the catch window covers - the
            // mouse slides the contact anywhere inside it.
            if(contact && forecast.window && selected>=0) {
                const auto& edge=edges[selected];
                const auto span=detail::surf_sub(edge.b,edge.a);
                const float length=std::sqrt(detail::surf_dot(span,span));
                if(length>.001f) {
                    const auto along=[&](const math::vector3& point) {
                        return std::clamp(detail::surf_dot(detail::surf_sub(point,edge.a),span)/length,0.f,length);
                    };
                    float lo=std::min({along(forecast.window_lo),along(forecast.window_hi),along(*contact)});
                    float hi=std::max({along(forecast.window_lo),along(forecast.window_hi),along(*contact)});
                    // Never thinner than the ring, so a narrow window still reads.
                    const float centre=along(*contact);
                    lo=std::max(0.f,std::min(lo,centre-6.f));hi=std::min(length,std::max(hi,centre+6.f));
                    const auto dir=span*(1.f/length);
                    const auto a=systems::g_view.project(edge.a+dir*lo+math::vector3{0,0,.5f});
                    const auto b=systems::g_view.project(edge.a+dir*hi+math::vector3{0,0,.5f});
                    if(systems::g_view.projection_valid(a) && systems::g_view.projection_valid(b)) {
                        draw_list.line(a.x,a.y,b.x,b.y,{10,12,18,200},9.f);
                        draw_list.line(a.x,a.y,b.x,b.y,{126,232,168,150},6.f);
                        draw_list.line(a.x,a.y,b.x,b.y,{200,255,220,235},1.5f);
                    }
                }
            }
            if(contact) ring(*contact,9.f,{174,184,255,245},1.8f);
            // Other slips this command found next to the chosen one: more spots
            // to steer to.
            if(contact) for(const auto& spot:forecast.spots) {
                const auto mark=on_edge(spot);
                if(!mark) continue;
                const auto d=detail::surf_sub(*mark,*contact);
                if(detail::surf_dot(d,d)<10.f*10.f) continue;
                ring(*mark,5.f,{126,214,232,200},1.2f);
            }
		}

		if ( settings::g_movement.edgebug_readout.value )
		{
			draw_readout( draw_list, readout );
		}
	}

} // namespace features::movement
