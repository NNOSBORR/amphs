#pragma once
#include <chrono>
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utilities/diag.hpp>

namespace features::movement::detail {
    struct surf_reason_counts
    {
        struct entry { const char* reason{}; unsigned count{}; };
        std::array<entry, 20> entries{};
        unsigned overflow{};
        void record( const char* reason )
        {
            for ( auto& e : entries )
            {
                if ( !e.reason || std::string_view( e.reason ) == reason )
                {
                    e.reason = reason;
                    ++e.count;
                    return;
                }
            }
            ++overflow;
        }
    };

    struct surf_diagnostics
    {
        const char* mode{"pixel"};
        bool enabled{}, active{}, found_wall{}, found_edge{};
        bool confirmed{}, budget_exhausted{};
        int forecasts{}, valid_forecasts{};
        // Selected predictive routes, separate from the old wall controller.
        bool route_emitted{},route_locked{},route_touching{},route_error_valid{};
        float route_error_xy{},route_error_z{};
        int route_kind{}; // constant / wall approach / finite ledge approach
        std::array<float,3> route_target{};
        float route_contact_nz{},route_support_fraction{},route_support_nz{};
        int traces{}, quantized{ -1 };
        float vz{}, distance{ -1.0f };
        float floor_fraction{ -1.0f }, floor_normal_z{};
        bool floor_solid{};
        // Entry/turn telemetry (v18): approach plan and command yaw rotation.
        bool entry{}, side_held{}, lean_fixed{}, coasting{};
        int entry_ticks{ -1 }, encoding{ -1 };
        float entry_gain{}, yaw_change{};
        // v19 entry search: reachable walls ranked, horizon, strategy/source.
        bool entry_turning{}, entry_spot{};
        int entry_candidates{ -1 }, entry_horizon{};
        // v21 Pixel: entry search (ran / walls verified / target kind / ends
        // in the hold range), the wall source of the hold (scan at the pawn vs
        // displaced probe), and hold episodes (start, end, length, lost in the
        // air, led by an entry, slip ticks = vz in the pixel range).
        bool entry_searched{}, entry_from_edge{}, entry_arrival{}, displaced_wall{};
        int entry_routed{ -1 };
        bool hold_direct{}, hold_engaged{}, hold_slip{}, hold_started{}, hold_after_entry{}, hold_ended{}, hold_lost{};
        int hold_length{}, hold_slip_ticks{};
        // v22 Pixel entry: why no route (pixel_entry_fail index), far faces
        // dropped by the heading rule, answered by the cached route, entry
        // finishing a new hold that was not touching yet, target from a raw
        // scanner face, Edge Bug world edges available, predicted contact.
        int entry_fail{ -1 }, entry_filtered{}, entry_edges{ -1 };
        bool entry_cached{}, entry_finishing{}, entry_from_face{};
        float entry_contact_vz{}, entry_contact_in{};
        // v23 wall jump assist (ground): searched / new arm / steered / jump
        // held back / released (contact = touching on the jump command, gave
        // up = max delay reached, exit = released by the guard on a command
        // that left the assist) / why not armed; first airborne command after
        // an assisted jump (handover). Hold episodes carry the vz of their
        // first command (contact vz bucket) and whether a wall jump led in.
        bool wj_checked{}, wj_new_arm{}, wj_steered{}, wj_delayed{}, wj_ready{}, wj_released{}, wj_gave_up{};
        bool wj_far{}, wj_no_wall{}, wj_short_face{}, wj_unsupported{}, wj_exit_release{};
        bool wj_handover{}, wj_handover_contact{};
        int wj_delay_count{ -1 }, wj_eta{ -1 };
        float wj_gap{ -1.0f };
        float hold_start_vz{};
        bool hold_from_wall_jump{};
        // v24: why an arm did not happen / ended early (filtered = far face
        // not faced/ahead, tilted = only leaning faces, lost = the wall of a
        // live arm vanished, unreachable = contact no longer fits the delay),
        // crouched plan; bhop chain landings (checked = landing within this
        // airborne command with jump held, defer = hop moved to the ground
        // assist, touching = hop kept because it already touches, far / no
        // wall = plain hop); the arm / release / first air command coming
        // from a deferred hop; vz of a new hold's first command; hold source.
        bool wj_filtered{}, wj_tilted{}, wj_lost{}, wj_unreachable{}, wj_ducked{}, wj_from_defer{}, wj_handover_defer{};
        bool hop_checked{}, hop_defer{}, hop_touching{}, hop_far{}, hop_no_wall{};
        bool hold_from_defer{};
        float hold_first_vz{};
        const char* reason{ "invalid-command" };
        const char* probe_reason{ "not-run" };
        std::array<float,18> sample{};
        std::chrono::steady_clock::time_point started{ std::chrono::steady_clock::now( ) };

        ~surf_diagnostics( )
        {
            // Create-move owns these counters. No engine pointers, TLS or
            // per-frame formatting/file I/O: aggregate at most once per 5 s.
            static auto next_log = std::chrono::steady_clock::time_point{};
            static unsigned samples{}, active_samples{}, wall_samples{}, edge_samples{};
            static unsigned observed_samples{}, budget_samples{}, forecast_samples{}, peak_traces{};
            static unsigned valid_forecast_samples{};
            static std::array<unsigned,3> route_kinds{};
            static unsigned route_neutral{},route_locked_n{},route_touch_n{},route_confirmed{};
            static std::array<float,7> route_last{};
            static unsigned route_errors{};
            static double route_xy_sum{},route_z_sum{};
            static float route_xy_max{},route_z_max{};
            static double peak_us{};
            static surf_reason_counts reasons{};
            static std::array<float,18> last_sample{};
            static bool have_sample{};
            // Preserve an actual rejected wall event, rather than replacing it
            // with a grounded sample just because that sample ends the window.
            static const char* rejected_wall_reason = "none";
            static float rejected_vz{}, rejected_distance{ -1.0f }, rejected_floor{ -1.0f }, rejected_normal{};
            static bool rejected_solid{};
            // Turn quality: command yaw rotation away from the camera, and
            // flips (>90 deg change of that rotation between consecutive
            // active commands) - what showed up as "weird turns" in game.
            static unsigned entry_samples{}, side_held_samples{}, lean_fixed_samples{}, flips{};
            static unsigned encoding_counts[ 9 ]{};
            static unsigned key_switches{}, coast_samples{};
            static int last_key{ -2 };
            // Last commands of the window: key combo @ signed yaw offset from
            // the camera, so tick-to-tick jitter is visible without per-tick I/O.
            static std::array<int,12> recent_key{};
            static std::array<float,12> recent_offset{};
            static unsigned recent_count{};
            static double entry_ticks_sum{}, entry_gain_sum{}, yaw_sum{};
            static double entry_candidates_sum{}, entry_distance_sum{};
            static unsigned entry_turning_samples{}, entry_spot_samples{};
            static int entry_horizon_seen{}, entry_candidates_peak{};
            // v21 entry/hold aggregate + per-event lines (buffered, written
            // with the window: no per-tick I/O).
            static unsigned entry_searches{}, entry_planned{}, entry_budget{}, entry_routed_sum{}, entry_edge_n{}, entry_arrival_n{};
            static unsigned entry_displaced{}, entry_starts{}, entry_arrived{};
            static unsigned hold_ticks{}, hold_direct_ticks{}, hold_slip_n{}, hold_episodes{}, hold_from_entry{};
            static unsigned hold_ends{}, hold_losses{}, hold_long{}, hold_len_max{};
            static double hold_len_sum{};
            static bool entry_was_active{};
            // v22: no-route breakdown (pixel_entry_fail order) + cache/handover.
            static std::array<unsigned,14> fail_counts{};
            // v23 wall jump + hold buckets by start vz (>=250, 150-250, <150).
            static unsigned wj_checks{}, wj_arms{}, wj_steered_n{}, wj_delayed_n{}, wj_released_n{}, wj_contact_n{};
            static unsigned wj_gave_up_n{}, wj_exit_n{}, wj_unsupported_n{}, wj_far_n{}, wj_no_wall_n{}, wj_short_n{};
            static unsigned wj_delay_sum{}, wj_delay_max{}, wj_handover_n{}, wj_handover_hold{}, wj_handover_contact_n{};
            static double wj_gap_sum{};
            static std::array<unsigned,3> bucket_n{}, bucket_slipped{}, bucket_wj{};
            static std::array<double,3> bucket_len{}, bucket_slip{};
            static unsigned entry_cached_n{}, entry_finishing_n{}, entry_face_n{}, entry_filtered_sum{}, contact_n{};
            static int entry_edges_peak{ -1 };
            static double contact_vz_sum{}, contact_in_sum{};
            struct pixel_event { char kind{}; int ticks{}, length{}, slip{}; float vz{}, x{}, y{}, z{}; float start_vz{}, gap{}; char source{'-'}; };
            static std::array<pixel_event,16> events{};
            // v24 abort reasons / bhop landings / first hold vz.
            static unsigned wj_filtered_n{}, wj_tilted_n{}, wj_lost_n{}, wj_unreachable_n{}, wj_ducked_n{};
            static unsigned hop_checked_n{}, hop_defer_n{}, hop_touching_n{}, hop_far_n{}, hop_no_wall_n{};
            static unsigned defer_arms{}, defer_released{}, defer_contact{}, defer_handover{}, defer_handover_hold{};
            static unsigned first_vz_n{}, holds_from_defer{};
            static double first_vz_sum{};
            static float first_vz_min{}, first_vz_max{};
            static unsigned event_count{};
            static float yaw_peak{}, last_yaw{};
            static bool have_last_yaw{};
            if ( !enabled ) return;
            static std::string_view last_mode{};
            if(last_mode!=mode) {
                // Do not label the previous Pixel sample as Texture when the
                // mode changes at the end of an aggregate window.
                last_mode=mode;next_log={};have_sample=false;
                samples=active_samples=wall_samples=edge_samples=0;
                observed_samples=budget_samples=forecast_samples=peak_traces=valid_forecast_samples=0;
                peak_us=0.;reasons={};rejected_wall_reason="none";
                route_kinds={};route_neutral=route_locked_n=route_touch_n=route_confirmed=0;route_last={};
                route_errors=0;route_xy_sum=route_z_sum=0.;route_xy_max=route_z_max=0.f;
                entry_samples=side_held_samples=lean_fixed_samples=flips=0;
                for(auto& c:encoding_counts) c=0;
                key_switches=coast_samples=recent_count=0;last_key=-2;
                entry_ticks_sum=entry_gain_sum=yaw_sum=0.;yaw_peak=last_yaw=0.f;have_last_yaw=false;
                entry_candidates_sum=entry_distance_sum=0.;entry_turning_samples=entry_spot_samples=0;
                entry_horizon_seen=entry_candidates_peak=0;
                rejected_vz=rejected_normal=0.f;rejected_distance=rejected_floor=-1.f;rejected_solid=false;
                entry_searches=entry_planned=entry_budget=entry_routed_sum=entry_edge_n=entry_arrival_n=0;
                entry_displaced=entry_starts=entry_arrived=0;entry_was_active=false;
                hold_ticks=hold_direct_ticks=hold_slip_n=hold_episodes=hold_from_entry=0;
                hold_ends=hold_losses=hold_long=hold_len_max=event_count=0;hold_len_sum=0.;
                fail_counts={};entry_cached_n=entry_finishing_n=entry_face_n=entry_filtered_sum=contact_n=0;
                entry_edges_peak=-1;contact_vz_sum=contact_in_sum=0.;
                wj_checks=wj_arms=wj_steered_n=wj_delayed_n=wj_released_n=wj_contact_n=0;
                wj_gave_up_n=wj_exit_n=wj_unsupported_n=wj_far_n=wj_no_wall_n=wj_short_n=0;
                wj_delay_sum=wj_delay_max=wj_handover_n=wj_handover_hold=wj_handover_contact_n=0;wj_gap_sum=0.;
                bucket_n={};bucket_slipped={};bucket_wj={};bucket_len={};bucket_slip={};
                wj_filtered_n=wj_tilted_n=wj_lost_n=wj_unreachable_n=wj_ducked_n=0;
                hop_checked_n=hop_defer_n=hop_touching_n=hop_far_n=hop_no_wall_n=0;
                defer_arms=defer_released=defer_contact=defer_handover=defer_handover_hold=0;
                first_vz_n=holds_from_defer=0;first_vz_sum=0.;first_vz_min=first_vz_max=0.f;
            }
            const auto now = std::chrono::steady_clock::now( );
            ++samples;
            active_samples += active ? 1 : 0;
            wall_samples += found_wall ? 1 : 0;
            observed_samples += confirmed ? 1 : 0;
            edge_samples += found_edge ? 1 : 0;
            budget_samples += budget_exhausted ? 1 : 0;
            forecast_samples += forecasts;
            valid_forecast_samples += valid_forecasts;
            peak_traces=std::max(peak_traces,static_cast<unsigned>(traces));
            reasons.record( reason );
            if(route_error_valid && std::isfinite(route_error_xy) && std::isfinite(route_error_z)) {
                ++route_errors;route_xy_sum+=route_error_xy;route_z_sum+=std::fabs(route_error_z);
                route_xy_max=std::max(route_xy_max,route_error_xy);route_z_max=std::max(route_z_max,std::fabs(route_error_z));
            }
            if(route_emitted) {
                ++route_kinds[std::clamp(route_kind,0,2)];
                route_neutral+=coasting;route_locked_n+=route_locked;
                route_touch_n+=route_touching;route_confirmed+=confirmed;
                route_last={route_target[0],route_target[1],route_target[2],static_cast<float>(entry_ticks),
                    route_contact_nz,route_support_fraction,route_support_nz};
            }
            if (active) {last_sample=sample;have_sample=true;}
            if (active) {
                // yaw_change is signed (command yaw - camera yaw).
                const float rotation=std::isfinite(yaw_change) ? yaw_change : 0.f;
                yaw_sum+=std::fabs(rotation);yaw_peak=std::max(yaw_peak,std::fabs(rotation));
                if (have_last_yaw && std::fabs(std::remainder(rotation-last_yaw,360.f))>90.f) ++flips;
                if (have_last_yaw && last_key!=encoding) ++key_switches;
                last_yaw=rotation;have_last_yaw=true;last_key=encoding;
                side_held_samples+=side_held ? 1 : 0;
                lean_fixed_samples+=lean_fixed ? 1 : 0;
                coast_samples+=coasting ? 1 : 0;
                ++encoding_counts[std::clamp(encoding+1,0,8)];
                recent_key[recent_count%recent_key.size()]=encoding;
                recent_offset[recent_count%recent_offset.size()]=rotation;
                ++recent_count;
                if (entry) {
                    ++entry_samples;entry_ticks_sum+=entry_ticks;entry_gain_sum+=entry_gain;
                    entry_candidates_sum+=std::max(entry_candidates,0);entry_distance_sum+=distance;
                    entry_candidates_peak=std::max(entry_candidates_peak,entry_candidates);
                    entry_horizon_seen=std::max(entry_horizon_seen,entry_horizon);
                    entry_turning_samples+=entry_turning ? 1 : 0;entry_spot_samples+=entry_spot ? 1 : 0;
                }
            } else {have_last_yaw=false;last_key=-2;}
            {
                const auto event=[&](char kind,int length,int slip,float start=0.f,char source='-') {
                    if(event_count<events.size())
                        events[event_count]={kind,entry_ticks,length,slip,vz,sample[0],sample[1],sample[2],start,wj_gap,source};
                    ++event_count;
                };
                if(entry_searched) {
                    ++entry_searches;entry_budget+=budget_exhausted ? 1 : 0;
                    entry_routed_sum+=static_cast<unsigned>(std::max(entry_routed,0));
                    entry_displaced+=displaced_wall ? 1 : 0;
                    entry_filtered_sum+=static_cast<unsigned>(std::max(entry_filtered,0));
                    entry_edges_peak=std::max(entry_edges_peak,entry_edges);
                    entry_finishing_n+=entry_finishing ? 1 : 0;
                    if(!(active && entry) && entry_fail>0 && entry_fail<static_cast<int>(fail_counts.size())) ++fail_counts[static_cast<std::size_t>(entry_fail)];
                }
                const bool entry_now=active && entry;
                if(entry_now) {
                    ++entry_planned;entry_edge_n+=entry_from_edge ? 1 : 0;entry_arrival_n+=entry_arrival ? 1 : 0;
                    entry_cached_n+=entry_cached ? 1 : 0;entry_face_n+=entry_from_face ? 1 : 0;
                    ++contact_n;contact_vz_sum+=entry_contact_vz;contact_in_sum+=entry_contact_in;
                    if(!entry_was_active) {++entry_starts;event('e',0,0);} // a new approach (not every command)
                }
                entry_was_active=entry_now;
                if(hold_engaged) {
                    ++hold_ticks;hold_direct_ticks+=hold_direct ? 1 : 0;hold_slip_n+=hold_slip ? 1 : 0;
                }
                if(hold_ended) {
                    ++hold_ends;hold_losses+=hold_lost ? 1 : 0;hold_len_sum+=hold_length;
                    hold_len_max=std::max(hold_len_max,static_cast<unsigned>(std::max(hold_length,0)));
                    hold_long+=hold_length>=30 ? 1 : 0;
                    event(hold_lost ? 'l' : 'x',hold_length,hold_slip_ticks,hold_start_vz,
                        hold_from_defer ? 'd' : hold_from_wall_jump ? 'w' : '-');
                }
                if(hold_started) {
                    ++hold_episodes;hold_from_entry+=hold_after_entry ? 1 : 0;entry_arrived+=hold_after_entry ? 1 : 0;
                    event(hold_after_entry ? 'a' : wj_handover ? 'w' : 'h',0,0,hold_first_vz,
                        wj_handover_defer ? 'd' : wj_handover ? 'w' : hold_after_entry ? 'e' : '-');
                    // v24: vz of the first command of every new hold.
                    first_vz_min=first_vz_n ? std::min(first_vz_min,hold_first_vz) : hold_first_vz;
                    first_vz_max=first_vz_n ? std::max(first_vz_max,hold_first_vz) : hold_first_vz;
                    ++first_vz_n;first_vz_sum+=hold_first_vz;
                }
                if(hold_ended) {
                    const std::size_t b=hold_start_vz>=250.f ? 0 : hold_start_vz>=150.f ? 1 : 2;
                    ++bucket_n[b];bucket_slipped[b]+=hold_slip_ticks>0 ? 1 : 0;bucket_wj[b]+=hold_from_wall_jump ? 1 : 0;
                    bucket_len[b]+=std::max(hold_length,0);bucket_slip[b]+=std::max(hold_slip_ticks,0);
                }
                wj_checks+=wj_checked ? 1 : 0;
                wj_arms+=wj_steered && wj_new_arm ? 1 : 0;
                wj_steered_n+=wj_steered ? 1 : 0;wj_delayed_n+=wj_delayed ? 1 : 0;
                wj_far_n+=wj_far ? 1 : 0;wj_no_wall_n+=wj_no_wall ? 1 : 0;wj_short_n+=wj_short_face ? 1 : 0;
                wj_unsupported_n+=wj_unsupported ? 1 : 0;
                if(wj_steered && wj_new_arm && wj_gap>=0.f) wj_gap_sum+=wj_gap;
                if(wj_released) {
                    ++wj_released_n;wj_contact_n+=wj_ready ? 1 : 0;wj_gave_up_n+=wj_gave_up ? 1 : 0;wj_exit_n+=wj_exit_release ? 1 : 0;
                    const unsigned d=static_cast<unsigned>(std::max(wj_delay_count,0));
                    wj_delay_sum+=d;wj_delay_max=std::max(wj_delay_max,d);
                    event(wj_ready ? 'c' : wj_exit_release ? 'q' : 'g',static_cast<int>(d),0);
                }
                if(wj_handover) {
                    ++wj_handover_n;wj_handover_hold+=hold_engaged ? 1 : 0;wj_handover_contact_n+=wj_handover_contact ? 1 : 0;
                    if(wj_handover_defer) {++defer_handover;defer_handover_hold+=hold_engaged ? 1 : 0;}
                }
                wj_filtered_n+=wj_filtered ? 1 : 0;wj_tilted_n+=wj_tilted ? 1 : 0;wj_lost_n+=wj_lost ? 1 : 0;
                wj_unreachable_n+=wj_unreachable ? 1 : 0;wj_ducked_n+=wj_checked && wj_steered && wj_ducked ? 1 : 0;
                if(wj_steered && wj_new_arm && wj_from_defer) ++defer_arms;
                if(wj_released && wj_from_defer) {++defer_released;defer_contact+=wj_ready ? 1 : 0;}
                if(hold_ended && hold_from_defer) ++holds_from_defer;
                if(hop_checked) {
                    ++hop_checked_n;hop_defer_n+=hop_defer ? 1 : 0;hop_touching_n+=hop_touching ? 1 : 0;
                    hop_far_n+=hop_far ? 1 : 0;hop_no_wall_n+=hop_no_wall ? 1 : 0;
                    if(hop_defer) event('d',0,0);
                }
            }
            if ( found_wall && !active )
            {
                rejected_wall_reason = reason;
                rejected_vz = vz;
                rejected_distance = distance;
                rejected_floor = floor_fraction;
                rejected_normal = floor_normal_z;
                rejected_solid = floor_solid;
            }
            peak_us = std::max( peak_us, std::chrono::duration<double, std::micro>( now - started ).count( ) );
            if ( now < next_log ) return;
            next_log = now + std::chrono::seconds( 5 );
            char reason_text[ 1024 ]{};
            std::size_t used{};
            for ( const auto& e : reasons.entries )
            {
                if ( !e.reason ) break;
                const auto written = _snprintf_s( reason_text + used, sizeof( reason_text ) - used, _TRUNCATE,
                    "%s%s:%u", used ? "," : "", e.reason, e.count );
                if ( written < 0 ) break;
                used += static_cast<std::size_t>( written );
            }
            const unsigned active_count=std::max(active_samples,1u);
            // Keys: -=released W WA A SA S SD D WD
            static constexpr const char* key_names[9]{"-","W","WA","A","SA","S","SD","D","WD"};
            char recent_text[256]{};
            {
                std::size_t at{};
                const unsigned shown=std::min<unsigned>(recent_count,static_cast<unsigned>(recent_key.size()));
                for(unsigned i=0;i<shown;++i) {
                    const unsigned slot=(recent_count-shown+i)%recent_key.size();
                    const auto written=_snprintf_s(recent_text+at,sizeof(recent_text)-at,_TRUNCATE,"%s%s@%.1f",
                        i ? " " : "",key_names[std::clamp(recent_key[slot]+1,0,8)],recent_offset[slot]);
                    if(written<0) break;
                    at+=static_cast<std::size_t>(written);
                }
            }
            diag::writef( diag::level::info,
                "[surf v24] mode=%s reasons={%s} overflow=%u probe=%s samples=%u walls=%u edges=%u active=%u work_peak_us=%.1f rejected_wall=%s vz=%.3f distance=%.4f floor_fraction=%.4f floor_nz=%.3f solid=%d observed=%u forecasts=%u valid_forecasts=%u budget=%u peak_traces=%u"
                " turn=(yaw_avg=%.2f,yaw_peak=%.2f,flips=%u,key_switches=%u,side_held=%u,lean_fixed=%u,coast=%u)"
                " keys(-/W/WA/A/SA/S/SD/D/WD)=%u/%u/%u/%u/%u/%u/%u/%u/%u recent=[%s] entry=(n=%u,ticks_avg=%.2f,gain_avg=%.3f"
                ",candidates_avg=%.2f,candidates_peak=%d,distance_avg=%.2f,horizon=%d,turning=%u,from_spot=%u)"
                " pixel_entry=(searches=%u,planned=%u,starts=%u,arrived=%u,budget=%u,routed_avg=%.2f,from_edge=%u,to_range=%u,displaced=%u)"
                " pixel_hold=(ticks=%u,direct=%u,slip=%u,episodes=%u,from_entry=%u,ended=%u,lost=%u,len_avg=%.1f,len_max=%u,len30=%u)"
                " entry_v22=(cached=%u,finishing=%u,from_face=%u,edges_peak=%d,filtered_avg=%.2f,contact_vz_avg=%.1f,contact_in_avg=%.1f)"
                " no_route=(no_wall=%u,filtered=%u,reach=%u,past_apex=%u,late=%u,blocked=%u,lands=%u,below=%u,above=%u,hidden=%u,brake=%u,budget=%u,low_vz=%u)",
                mode, reason_text, reasons.overflow, probe_reason, samples, wall_samples, edge_samples, active_samples, peak_us,
                rejected_wall_reason, rejected_vz, rejected_distance, rejected_floor, rejected_normal, rejected_solid ? 1 : 0,
                observed_samples,forecast_samples,valid_forecast_samples,budget_samples,peak_traces,
                yaw_sum/active_count,yaw_peak,flips,key_switches,side_held_samples,lean_fixed_samples,coast_samples,
                encoding_counts[0],encoding_counts[1],encoding_counts[2],encoding_counts[3],encoding_counts[4],
                encoding_counts[5],encoding_counts[6],encoding_counts[7],encoding_counts[8],recent_text,
                entry_samples,entry_samples ? entry_ticks_sum/entry_samples : 0.,entry_samples ? entry_gain_sum/entry_samples : 0.,
                entry_samples ? entry_candidates_sum/entry_samples : 0.,entry_candidates_peak,
                entry_samples ? entry_distance_sum/entry_samples : 0.,entry_horizon_seen,
                entry_turning_samples,entry_spot_samples,
                entry_searches,entry_planned,entry_starts,entry_arrived,entry_budget,
                entry_searches ? static_cast<double>(entry_routed_sum)/entry_searches : 0.,entry_edge_n,entry_arrival_n,entry_displaced,
                hold_ticks,hold_direct_ticks,hold_slip_n,hold_episodes,hold_from_entry,hold_ends,hold_losses,
                hold_ends ? hold_len_sum/hold_ends : 0.,hold_len_max,hold_long,
                entry_cached_n,entry_finishing_n,entry_face_n,entry_edges_peak,
                entry_searches ? static_cast<double>(entry_filtered_sum)/entry_searches : 0.,
                contact_n ? contact_vz_sum/contact_n : 0.,contact_n ? contact_in_sum/contact_n : 0.,
                fail_counts[1],fail_counts[2],fail_counts[3],fail_counts[4],fail_counts[5],fail_counts[6],
                fail_counts[7],fail_counts[8],fail_counts[9],fail_counts[10],fail_counts[11],fail_counts[12],fail_counts[13]);
            if(route_kinds[0]+route_kinds[1]+route_kinds[2]>0 || route_errors>0)
                diag::writef(diag::level::info,
                    "[surf route] mode=%s constant=%u wall=%u ledge=%u neutral=%u revalidated=%u touching=%u confirmed=%u target=(%.3f,%.3f,%.3f) eta=%.0f contact_nz=%.3f support=(fraction=%.4f,nz=%.3f) prediction=(n=%u,xy_avg=%.4f,xy_max=%.4f,z_abs_avg=%.4f,z_abs_max=%.4f)",
                    mode,route_kinds[0],route_kinds[1],route_kinds[2],route_neutral,route_locked_n,route_touch_n,route_confirmed,
                    route_last[0],route_last[1],route_last[2],route_last[3],route_last[4],route_last[5],route_last[6],route_errors,
                    route_errors ? route_xy_sum/route_errors : 0.,route_xy_max,route_errors ? route_z_sum/route_errors : 0.,route_z_max);
            route_kinds={};route_neutral=route_locked_n=route_touch_n=route_confirmed=0;route_last={};
            route_errors=0;route_xy_sum=route_z_sum=0.;route_xy_max=route_z_max=0.f;
            // v23: separate line (the main one is near the 2 KiB writef buffer),
            // only for windows with ground assist work or finished holds.
            if(wj_checks || wj_released_n || wj_handover_n || bucket_n[0] || bucket_n[1] || bucket_n[2] || hop_checked_n)
            diag::writef( diag::level::info,
                "[surf v24 wall_jump] mode=%s wall_jump=(checks=%u,arms=%u,steered=%u,delayed=%u,released=%u,contact_on_jump=%u,gave_up=%u,exit_release=%u,unsupported=%u"
                ",far=%u,no_wall=%u,short_face=%u,gap_avg=%.2f,delay_avg=%.2f,delay_max=%u,handover=%u,handover_contact=%u,handover_hold=%u)"
                " holds_by_vz=(ge250=%u/%u/%.1f/%.1f/%u,v150_250=%u/%u/%.1f/%.1f/%u,lt150=%u/%u/%.1f/%.1f/%u)"
                " abort=(no_wall=%u,filtered=%u,tilted=%u,short_face=%u,far=%u,unsupported=%u,unreachable=%u,lost=%u,gave_up=%u,exit=%u) ducked=%u"
                " bhop=(landings=%u,deferred=%u,touching_hop=%u,far_hop=%u,no_wall_hop=%u,defer_arms=%u,defer_released=%u,defer_contact=%u"
                ",defer_handover=%u,defer_handover_hold=%u,defer_holds=%u)"
                " first_vz=(n=%u,avg=%.3f,min=%.3f,max=%.3f)",
                mode,wj_checks,wj_arms,wj_steered_n,wj_delayed_n,wj_released_n,wj_contact_n,wj_gave_up_n,wj_exit_n,wj_unsupported_n,
                wj_far_n,wj_no_wall_n,wj_short_n,wj_arms ? wj_gap_sum/wj_arms : 0.,
                wj_released_n ? static_cast<double>(wj_delay_sum)/wj_released_n : 0.,wj_delay_max,
                wj_handover_n,wj_handover_contact_n,wj_handover_hold,
                bucket_n[0],bucket_slipped[0],bucket_n[0] ? bucket_len[0]/bucket_n[0] : 0.,bucket_n[0] ? bucket_slip[0]/bucket_n[0] : 0.,bucket_wj[0],
                bucket_n[1],bucket_slipped[1],bucket_n[1] ? bucket_len[1]/bucket_n[1] : 0.,bucket_n[1] ? bucket_slip[1]/bucket_n[1] : 0.,bucket_wj[1],
                bucket_n[2],bucket_slipped[2],bucket_n[2] ? bucket_len[2]/bucket_n[2] : 0.,bucket_n[2] ? bucket_slip[2]/bucket_n[2] : 0.,bucket_wj[2],
                wj_no_wall_n,wj_filtered_n,wj_tilted_n,wj_short_n,wj_far_n,wj_unsupported_n,wj_unreachable_n,wj_lost_n,wj_gave_up_n,wj_exit_n,wj_ducked_n,
                hop_checked_n,hop_defer_n,hop_touching_n,hop_far_n,hop_no_wall_n,defer_arms,defer_released,defer_contact,
                defer_handover,defer_handover_hold,holds_from_defer,
                first_vz_n,first_vz_n ? first_vz_sum/first_vz_n : 0.,static_cast<double>(first_vz_min),static_cast<double>(first_vz_max));
            for(unsigned i=0;i<std::min<unsigned>(event_count,static_cast<unsigned>(events.size()));++i) {
                const auto& e=events[i];
                // v24: hold events carry start_vz (first hold command) and
                // src (w = wall jump, d = deferred bhop hop, e = entry);
                // wall-jump/defer events carry the gap to the face.
                diag::writef(diag::level::info,
                    "[surf v24 event] mode=%s kind=%s entry_ticks=%d hold_len=%d slip=%d vz=%.3f origin=(%.2f,%.2f,%.2f) start_vz=%.3f src=%c gap=%.3f",
                    mode,e.kind=='e' ? "entry-start" : e.kind=='a' ? "hold-after-entry" : e.kind=='h' ? "hold-start"
                        : e.kind=='w' ? "hold-after-wall-jump" : e.kind=='c' ? "wall-jump-contact"
                        : e.kind=='g' ? "wall-jump-gave-up" : e.kind=='q' ? "wall-jump-exit"
                        : e.kind=='d' ? "bhop-hop-deferred"
                        : e.kind=='l' ? "hold-lost" : "hold-end",e.ticks,e.length,e.slip,e.vz,e.x,e.y,e.z,
                    e.start_vz,e.source,e.gap);
            }
            if (have_sample) {
                const auto& s=last_sample;
                diag::writef(diag::level::info,
                    "[surf v24 sample] mode=%s origin=(%.4f,%.4f,%.4f) velocity=(%.4f,%.4f,%.4f) normal=(%.4f,%.4f,%.4f) axes=(%.5f,%.5f) target_yaw=%.4f entry_ticks=%.0f parameters=(magic=%.6f,range=%.2f,gap=%.4f) current_vz=%.4f gravity=%.3f",
                    mode,s[0],s[1],s[2],s[3],s[4],s[5],s[6],s[7],s[8],s[9],s[10],s[11],s[12],s[13],s[14],s[15],s[16],s[17]);
            }
            have_sample=false;
            entry_samples=side_held_samples=lean_fixed_samples=flips=0;
            for(auto& c:encoding_counts) c=0;
            key_switches=coast_samples=recent_count=0;
            entry_ticks_sum=entry_gain_sum=yaw_sum=0.;yaw_peak=0.f;
            entry_candidates_sum=entry_distance_sum=0.;entry_turning_samples=entry_spot_samples=0;
            entry_horizon_seen=entry_candidates_peak=0;
            entry_searches=entry_planned=entry_budget=entry_routed_sum=entry_edge_n=entry_arrival_n=0;
            entry_displaced=entry_starts=entry_arrived=0;
            hold_ticks=hold_direct_ticks=hold_slip_n=hold_episodes=hold_from_entry=0;
            hold_ends=hold_losses=hold_long=hold_len_max=event_count=0;hold_len_sum=0.;
            fail_counts={};entry_cached_n=entry_finishing_n=entry_face_n=entry_filtered_sum=contact_n=0;
            entry_edges_peak=-1;contact_vz_sum=contact_in_sum=0.;
            wj_checks=wj_arms=wj_steered_n=wj_delayed_n=wj_released_n=wj_contact_n=0;
            wj_gave_up_n=wj_exit_n=wj_unsupported_n=wj_far_n=wj_no_wall_n=wj_short_n=0;
            wj_delay_sum=wj_delay_max=wj_handover_n=wj_handover_hold=wj_handover_contact_n=0;wj_gap_sum=0.;
            bucket_n={};bucket_slipped={};bucket_wj={};bucket_len={};bucket_slip={};
            wj_filtered_n=wj_tilted_n=wj_lost_n=wj_unreachable_n=wj_ducked_n=0;
            hop_checked_n=hop_defer_n=hop_touching_n=hop_far_n=hop_no_wall_n=0;
            defer_arms=defer_released=defer_contact=defer_handover=defer_handover_hold=0;
            first_vz_n=holds_from_defer=0;first_vz_sum=0.;first_vz_min=first_vz_max=0.f;
            valid_forecast_samples=0;
            observed_samples=budget_samples=forecast_samples=peak_traces=0;
            samples = active_samples = wall_samples = edge_samples = 0;
            peak_us = 0.0;
            reasons = {};
            rejected_wall_reason = "none";
            rejected_vz = rejected_normal = 0.0f;
            rejected_distance = rejected_floor = -1.0f;
            rejected_solid = false;
        }
    };
}
