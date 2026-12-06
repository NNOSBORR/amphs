#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <string_view>
#include <utilities/diag.hpp>

namespace features::movement::detail {

    // Same shape as surf_diagnostics: create-move owns the counters, nothing
    // engine-owned is retained, and the aggregate is formatted at most once
    // every 5 s. Edge Bug rejects a tick silently at a dozen different gates,
    // which is indistinguishable from the feature not running; this says which.
    struct edgebug_diagnostics
    {
        struct entry { const char* reason{}; unsigned count{}; };

        bool enabled{}, scheduled{}, corner{}, ducked{};
        // An observed airborne fall-to-arrest transition. It can still be
        // natural; only the state machine relates it to a prior assisted tick.
        bool slipped{};
        bool prediction_checked{};
        float prediction_xy{},prediction_z{};
        bool lag_checked{};
        int quantize{-1}; // sv_quantize_movement_input, -1 unknown
        float lag0{},lag1{},lag_actual{},lag_model{};
        int slip_ticks{ -1 }, slip_traces{};
        float vz{}, speed_2d{}, slip_vz{};
        // The duck interpolation the forecast was built on. Removed once in a
        // cleanup before it had been used - do not drop it again while the
        // ducked pass depends on the ramp being right.
        float duck_amount{ -1.0f }, duck_speed{ -1.0f };
        // Hull height (m_vecMaxs.z): 72 standing, 54 ducked. This is the only
        // unambiguous evidence that the duck actually took effect. m_flDuckAmount
        // stayed 0.000 across 18 ducked ticks, which is either the input not
        // landing or that field tracking the GROUND crouch interpolation only -
        // Source finishes an airborne duck immediately instead of ramping it.
        float hull_z{ -1.0f };
        const char* reason{ "not-reached" };
        const char* probe_reason{ "not-run" };
        std::array<float, 9> sample{};
        // v19 search telemetry: forecasts that hit the slip window this command
        // (candidates), reachable world edges ranked for the approach, the
        // horizon in commands, and the steering actually sent: W/A/S/D combo
        // index (-1 neutral) with its command-yaw offset from the camera.
        bool steered{};
        int candidates{ -1 }, approach_edges{ -1 }, horizon{}, key{ -1 }, duck_delay{};
        float chosen_distance{ -1.0f }, key_yaw{};
        // Curved options: measured mouse turn (deg/command) and the turn of
        // the plan that was sent (0 = straight plan).
        float user_turn{}, chosen_turn{};
        // Free yaw: 1 the spot followed the mouse, 2 clamped at the catch
        // window, 3 switched to another spot; slips found this command and the
        // length of lip the catch window covers (units, -1 unmeasured).
        int free_yaw{}, spots{}, approach_spread{};
        // Approach edges that found nothing this command, by approach_fail
        // (none, precheck, landed, passed, contact, budget).
        std::array<int, 6> approach_fails{};
        float window_units{ -1.0f };
        // Chain (RE 10-14): a new crouch the game would refuse (0.4 s timer /
        // DuckSpeed < 1.5) was not planned; command inside an open chain.
        bool duck_refused{}, chain_open{};

        ~edgebug_diagnostics( )
        {
            static auto next_log = std::chrono::steady_clock::time_point{};
            static std::array<entry, 20> reasons{};
            static unsigned overflow{}, samples{}, scheduled_samples{}, corner_samples{};
            static unsigned airborne_samples{}, duck_samples{}, peak_traces{};
            static unsigned slipped_samples{}, slip_runs{};
            static unsigned duck_refused_samples{}, chain_samples{};
            static bool was_slipping{};
            static int nearest_slip{ -1 };
            static float slip_vz_seen{};
            static std::array<float, 9> last_sample{};
            static bool have_sample{};
            // Fastest rejected falling tick of the window. A real edgebug pass is
            // a fast one, so this names the gate that is eating them.
            static const char* fast_reason = "none";
            static float fast_vz{}, fast_speed{ -1.0f };
            static float seen_amount{ -1.0f }, seen_speed{ -1.0f };
            static float hull_min{ -1.0f }, hull_max{ -1.0f }, hull_ducked{ -1.0f };

            static unsigned prediction_checks{};
            static float xy_sum{},z_sum{},z_signed_sum{},xy_peak{},z_peak{};
            static unsigned lag_checks{};
            static float lag0_sum{},lag1_sum{},lag_actual_sum{},lag_model_sum{};
            static unsigned search_samples{}, steered_samples{}, delayed_samples{}, key_switches{};
            static double candidates_sum{}, edges_sum{}, distance_sum{}, yaw_sum{};
            static unsigned distance_samples{};
            static int candidates_peak{}, edges_peak{}, horizon_peak{}, last_key{ -2 };
            static float yaw_peak{};
            static unsigned key_counts[ 9 ]{};
            static std::array<int, 12> recent_key{};
            static std::array<float, 12> recent_yaw{};
            static unsigned recent_count{};
            static unsigned turning_searches{}, turning_steered{};
            static double user_turn_sum{}, chosen_turn_sum{};
            static unsigned free_counts[ 4 ]{}, window_samples{}, spread_samples{};
            static unsigned approach_fail_sum[ 6 ]{};
            static double window_sum{}, spots_sum{};
            static float window_peak{};
            if ( !enabled ) return;
            if ( candidates >= 0 )
            {
                ++search_samples;
                if ( user_turn != 0.0f && std::isfinite( user_turn ) )
                {
                    ++turning_searches;
                    user_turn_sum += std::fabs( user_turn );
                }
                candidates_sum += candidates;
                for ( int i = 0; i < 6; ++i ) approach_fail_sum[ i ] += static_cast< unsigned >( std::max( approach_fails[ i ], 0 ) );
                candidates_peak = std::max( candidates_peak, candidates );
                edges_sum += std::max( approach_edges, 0 );
                edges_peak = std::max( edges_peak, approach_edges );
            }
            horizon_peak = std::max( horizon_peak, horizon );
            if ( steered )
            {
                ++steered_samples;
                delayed_samples += duck_delay > 0 ? 1 : 0;
                if ( chosen_turn != 0.0f && std::isfinite( chosen_turn ) )
                {
                    ++turning_steered;
                    chosen_turn_sum += std::fabs( chosen_turn );
                }
                if ( chosen_distance >= 0.0f ) { distance_sum += chosen_distance; ++distance_samples; }
                ++free_counts[ std::clamp( free_yaw, 0, 3 ) ];
                spread_samples += approach_spread > 0 ? 1u : 0u;
                spots_sum += spots;
                if ( window_units >= 0.0f && std::isfinite( window_units ) )
                {
                    ++window_samples;
                    window_sum += window_units;
                    window_peak = std::max( window_peak, window_units );
                }
                const float offset = std::isfinite( key_yaw ) ? key_yaw : 0.0f;
                yaw_sum += std::fabs( offset );
                yaw_peak = std::max( yaw_peak, std::fabs( offset ) );
                if ( last_key != -2 && last_key != key ) ++key_switches;
                last_key = key;
                ++key_counts[ std::clamp( key + 1, 0, 8 ) ];
                recent_key[ recent_count % recent_key.size( ) ] = key;
                recent_yaw[ recent_count % recent_yaw.size( ) ] = offset;
                ++recent_count;
            }
            else last_key = -2;
            static int logged_quantize{-1};
            if(quantize>=0 && quantize!=logged_quantize) {
                logged_quantize=quantize;
                diag::writef(diag::level::info,"[edgebug] sv_quantize_movement_input=%d",quantize);
            }
            if(lag_checked) {++lag_checks;lag0_sum+=lag0;lag1_sum+=lag1;lag_actual_sum+=lag_actual;lag_model_sum+=lag_model;}
            if(prediction_checked) {
                ++prediction_checks;xy_sum+=prediction_xy;z_sum+=std::fabs(prediction_z);z_signed_sum+=prediction_z;
                xy_peak=std::max(xy_peak,prediction_xy);z_peak=std::max(z_peak,std::fabs(prediction_z));
            }
            ++samples;
            scheduled_samples += scheduled ? 1 : 0;
            corner_samples += corner ? 1 : 0;
            duck_samples += ducked ? 1 : 0;
            slipped_samples += slipped ? 1 : 0;
            duck_refused_samples += duck_refused ? 1 : 0;
            chain_samples += chain_open ? 1 : 0;
            if ( slipped && !was_slipping ) ++slip_runs;
            was_slipping = slipped;
            airborne_samples += std::string_view( reason ) != "on-ground" ? 1 : 0;
            peak_traces = std::max( peak_traces, static_cast< unsigned >( slip_traces ) );
            if ( duck_speed >= 0.0f ) { seen_amount = duck_amount; seen_speed = duck_speed; }
            if ( hull_z > 0.0f )
            {
                hull_min = hull_min < 0.0f ? hull_z : std::min( hull_min, hull_z );
                hull_max = std::max( hull_max, hull_z );
                // Hull observed on a tick this feature was holding the duck.
                if ( ducked )
                    hull_ducked = hull_ducked < 0.0f ? hull_z : std::min( hull_ducked, hull_z );
            }

            auto recorded = false;
            for ( auto& e : reasons )
            {
                if ( !e.reason || std::string_view( e.reason ) == reason )
                {
                    e.reason = reason;
                    ++e.count;
                    recorded = true;
                    break;
                }
            }
            if ( !recorded ) ++overflow;

            if ( scheduled ) { last_sample = sample; have_sample = true; }
            if ( corner && slip_ticks >= 0 && ( nearest_slip < 0 || slip_ticks < nearest_slip ) )
            {
                nearest_slip = slip_ticks;
                slip_vz_seen = slip_vz;
            }
            if ( !scheduled && vz < -100.0f && speed_2d > fast_speed )
            {
                fast_reason = reason;
                fast_vz = vz;
                fast_speed = speed_2d;
            }

            const auto now = std::chrono::steady_clock::now( );
            if ( now < next_log ) return;
            next_log = now + std::chrono::seconds( 5 );

            char reason_text[ 1024 ]{};
            std::size_t used{};
            for ( const auto& e : reasons )
            {
                if ( !e.reason ) break;
                const auto written = _snprintf_s( reason_text + used, sizeof( reason_text ) - used, _TRUNCATE,
                    "%s%s:%u", used ? "," : "", e.reason, e.count );
                if ( written < 0 ) break;
                used += static_cast< std::size_t >( written );
            }
            diag::writef( diag::level::info,
                "[edgebug] reasons={%s} overflow=%u probe=%s samples=%u airborne=%u corners=%u scheduled=%u ducked=%u observed_arrests=%u runs=%u slip_ticks=%d slip_vz=%.3f peak_traces=%u fastest_miss=%s fast_speed=%.1f fast_vz=%.1f duck_amount=%.3f duck_speed=%.3f hull=%.1f..%.1f hull_on_duck=%.1f duck_refused=%u chain=%u",
                reason_text, overflow, probe_reason, samples, airborne_samples, corner_samples,
                scheduled_samples, duck_samples, slipped_samples, slip_runs,
                nearest_slip, slip_vz_seen, peak_traces, fast_reason, fast_speed, fast_vz,
                seen_amount, seen_speed, hull_min, hull_max, hull_ducked, duck_refused_samples, chain_samples );
            if ( have_sample )
            {
                const auto& s = last_sample;
                diag::writef( diag::level::info,
                    "[edgebug sample] origin=(%.4f,%.4f,%.4f) velocity=(%.4f,%.4f,%.4f) slip_vz=%.4f ticks=%.0f rise=%.1f",
                    s[ 0 ], s[ 1 ], s[ 2 ], s[ 3 ], s[ 4 ], s[ 5 ], s[ 6 ], s[ 7 ], s[ 8 ] );
            }

            if(prediction_checks) {
                diag::writef(diag::level::info,
                    "[edgebug prediction] checks=%u mean_xy=%.4f mean_abs_z=%.4f mean_signed_z=%.4f peak_xy=%.4f peak_abs_z=%.4f",
                    prediction_checks,xy_sum/prediction_checks,z_sum/prediction_checks,z_signed_sum/prediction_checks,xy_peak,z_peak);
            }
            if(lag_checks) {
                diag::writef(diag::level::info,
                    "[edgebug lag] checks=%u err_same_cmd=%.3f err_prev_cmd=%.3f mean_actual_dv=%.3f mean_model_dv=%.3f",
                    lag_checks,lag0_sum/lag_checks,lag1_sum/lag_checks,lag_actual_sum/lag_checks,lag_model_sum/lag_checks);
            }
            if ( search_samples || steered_samples )
            {
                // Keys: -=neutral W WA A SA S SD D WD (movement_wish_keys.hpp order).
                static constexpr const char* key_names[ 9 ]{ "-","W","WA","A","SA","S","SD","D","WD" };
                char recent_text[ 256 ]{};
                std::size_t at{};
                const unsigned shown = std::min<unsigned>( recent_count, static_cast< unsigned >( recent_key.size( ) ) );
                for ( unsigned i = 0; i < shown; ++i )
                {
                    const unsigned slot = ( recent_count - shown + i ) % recent_key.size( );
                    const auto written = _snprintf_s( recent_text + at, sizeof( recent_text ) - at, _TRUNCATE, "%s%s@%.1f",
                        i ? " " : "", key_names[ std::clamp( recent_key[ slot ] + 1, 0, 8 ) ], recent_yaw[ slot ] );
                    if ( written < 0 ) break;
                    at += static_cast< std::size_t >( written );
                }
                const unsigned steered_count = std::max( steered_samples, 1u );
                diag::writef( diag::level::info,
                    "[edgebug search] searches=%u candidates_avg=%.2f candidates_peak=%d approach_edges_avg=%.2f approach_edges_peak=%d"
                    " horizon=%d steered=%u chosen_dist_avg=%.2f delayed_duck=%u key_yaw_avg=%.2f key_yaw_peak=%.2f key_switches=%u"
                    " keys(-/W/WA/A/SA/S/SD/D/WD)=%u/%u/%u/%u/%u/%u/%u/%u/%u recent=[%s]"
                    " turn=(searches=%u,user_avg=%.2f,steered=%u,chosen_avg=%.2f)"
                    " free=(follow=%u,clamped=%u,switched=%u,window_avg=%.2f,window_peak=%.2f,spots_avg=%.2f)"
                    " approach=(spread=%u,precheck=%u,landed=%u,passed=%u,contact=%u,budget=%u)",
                    search_samples, search_samples ? candidates_sum / search_samples : 0.0, candidates_peak,
                    search_samples ? edges_sum / search_samples : 0.0, edges_peak, horizon_peak, steered_samples,
                    distance_samples ? distance_sum / distance_samples : -1.0, delayed_samples,
                    yaw_sum / steered_count, yaw_peak, key_switches,
                    key_counts[ 0 ], key_counts[ 1 ], key_counts[ 2 ], key_counts[ 3 ], key_counts[ 4 ],
                    key_counts[ 5 ], key_counts[ 6 ], key_counts[ 7 ], key_counts[ 8 ], recent_text,
                    turning_searches, turning_searches ? user_turn_sum / turning_searches : 0.0,
                    turning_steered, turning_steered ? chosen_turn_sum / turning_steered : 0.0,
                    free_counts[ 1 ], free_counts[ 2 ], free_counts[ 3 ],
                    window_samples ? window_sum / window_samples : -1.0, window_peak,
                    spots_sum / steered_count,
                    spread_samples, approach_fail_sum[ 1 ], approach_fail_sum[ 2 ], approach_fail_sum[ 3 ],
                    approach_fail_sum[ 4 ], approach_fail_sum[ 5 ] );
            }
            turning_searches = turning_steered = 0;
            for ( auto& c : free_counts ) c = 0;
            for ( auto& c : approach_fail_sum ) c = 0;
            spread_samples = 0;
            window_samples = 0; window_sum = spots_sum = 0.0; window_peak = 0.0f;
            user_turn_sum = chosen_turn_sum = 0.0;
            search_samples = steered_samples = delayed_samples = key_switches = distance_samples = recent_count = 0;
            candidates_sum = edges_sum = distance_sum = yaw_sum = 0.0;
            candidates_peak = edges_peak = horizon_peak = 0;
            yaw_peak = 0.0f;
            for ( auto& c : key_counts ) c = 0;
            lag_checks=0;lag0_sum=lag1_sum=lag_actual_sum=lag_model_sum=0.f;
            prediction_checks=0;xy_sum=z_sum=z_signed_sum=xy_peak=z_peak=0.f;
            have_sample = false;
            reasons = {};
            overflow = samples = scheduled_samples = corner_samples = 0;
            airborne_samples = duck_samples = peak_traces = 0;
            slipped_samples = slip_runs = 0;
            duck_refused_samples = chain_samples = 0;
            nearest_slip = -1;
            slip_vz_seen = 0.0f;
            fast_reason = "none";
            fast_vz = 0.0f;
            fast_speed = -1.0f;
            seen_amount = seen_speed = -1.0f;
            hull_min = hull_max = hull_ducked = -1.0f;
        }
    };
}
