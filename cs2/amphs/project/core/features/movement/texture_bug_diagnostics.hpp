#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <utilities/diag.hpp>
#include "texture_bug_seam.hpp"

// `[tb v2]` telemetry: one aggregate line every 5 s, `[tb v2 event]` on
// transitions (engage-seam/-wedge/-overlap / entered-inside / failed / frozen /
// duck / lost-wall / left-wall) and one `[tb v2 push]` line per push tick
// (wish vs normal, displacement into the wall, raw overlap probe), both capped
// per window. Create-move thread only; plain statics, no engine pointers.
namespace features::movement::detail {
    inline constexpr int tb_events_per_window=32;
    inline constexpr int tb_push_lines_per_window=160;

    struct tb_report {
        bool enabled{},grounded{},active{};
        tb_mode mode{tb_mode::none};
        const char* const* reason{};
        bool live_wall{},overlap{},has_depth{},duck{},frozen{};
        tb_seam seam{};
        float depth{},yaw_offset{},seam_offset{};
        int key{-1},traces{},scan_traces{},scan_filled{};
        std::intptr_t command{};
        math::vector3 origin{},velocity{},normal{};
        const char* event{};
        // v2
        int push_tick{},push_limit{};
        tb_push_kind push_kind{};
        float step_in{},along_speed{},bias{},wish_yaw{},travel{1.f};
        bool cooling{};
        tb_overlap_probe probe{};

        ~tb_report() {
            static auto next_log=std::chrono::steady_clock::time_point{};
            static unsigned samples{},ground{},air{},active_samples{};
            static std::array<unsigned,tb_mode_names.size()> modes{};
            static std::array<unsigned,tb_seam_kind_names.size()> kinds{};
            static unsigned seam_samples{},overlap_samples{},duck_samples{},frozen_samples{},live_samples{};
            static double seam_ahead_sum{},speed_sum{},traces_sum{},yaw_sum{};
            static float seam_ahead_min{},depth_max{},depth_last{};
            static bool have_depth{};
            static unsigned peak_traces{},scan_peak{},filled_peak{};
            static unsigned key_counts[9]{};
            static std::array<int,12> recent_key{};
            static std::array<float,12> recent_offset{};
            static unsigned recent_count{};
            static unsigned engaged{},inside{},failed{},frozen_events{},ducks{},lost{},left{};
            static int events_left{tb_events_per_window};
            static unsigned events_dropped{};
            static int push_lines_left{tb_push_lines_per_window};
            static unsigned push_lines_dropped{},push_samples{},wedge_samples{},recover_samples{},cooling_samples{};
            static double step_in_sum{};
            static float step_in_max{};
            static unsigned probe_ran{},probe_overlap{},probe_zero_hit{},probe_solid{},probe_out_blocked{};
            static float probe_out_min{2.f};
            static int start_byte_min{256},start_byte_max{-1};
            static unsigned engaged_wedge{},engaged_overlap{};
            static const char* last_reason{"none"};
            if(!enabled) return;
            const auto now=std::chrono::steady_clock::now();
            ++samples;
            ground+=grounded ? 1u : 0u;air+=grounded ? 0u : 1u;
            active_samples+=active ? 1u : 0u;
            ++modes[std::min<std::size_t>(static_cast<std::size_t>(mode),modes.size()-1)];
            live_samples+=live_wall ? 1u : 0u;
            if(seam.found) {
                ++seam_samples;++kinds[std::min<std::size_t>(static_cast<std::size_t>(seam.kind),kinds.size()-1)];
                seam_ahead_sum+=seam.ahead;
                seam_ahead_min=seam_samples==1 ? seam.ahead : std::min(seam_ahead_min,seam.ahead);
            }
            overlap_samples+=overlap ? 1u : 0u;
            duck_samples+=duck ? 1u : 0u;
            frozen_samples+=frozen ? 1u : 0u;
            if(has_depth && std::isfinite(depth)) {
                depth_max=have_depth ? std::max(depth_max,depth) : depth;depth_last=depth;have_depth=true;
            }
            speed_sum+=std::isfinite(velocity.x) && std::isfinite(velocity.y) ? std::hypot(velocity.x,velocity.y) : 0.;
            traces_sum+=traces;
            peak_traces=std::max(peak_traces,static_cast<unsigned>(std::max(traces,0)));
            scan_peak=std::max(scan_peak,static_cast<unsigned>(std::max(scan_traces,0)));
            filled_peak=std::max(filled_peak,static_cast<unsigned>(std::max(scan_filled,0)));
            if(active) {
                ++key_counts[std::clamp(key+1,0,8)];
                yaw_sum+=std::fabs(std::isfinite(yaw_offset) ? yaw_offset : 0.f);
                recent_key[recent_count%recent_key.size()]=key;
                recent_offset[recent_count%recent_offset.size()]=yaw_offset;
                ++recent_count;
            }
            if(reason && *reason) last_reason=*reason;
            if(mode==tb_mode::push) {
                ++push_samples;wedge_samples+=push_kind==tb_push_kind::wedge ? 1u : 0u;
                if(std::isfinite(step_in)) { step_in_sum+=step_in;step_in_max=push_samples==1 ? step_in : std::max(step_in_max,step_in); }
            }
            if((mode==tb_mode::approach || mode==tb_mode::seam) && bias<=0.f) ++recover_samples;
            cooling_samples+=cooling ? 1u : 0u;
            if(probe.ran) {
                ++probe_ran;probe_overlap+=probe.overlap ? 1u : 0u;
                probe_zero_hit+=probe.zero_hit==1 ? 1u : 0u;
                probe_solid+=(probe.zero_solid==1 || probe.in_solid==1 || probe.out_solid==1) ? 1u : 0u;
                probe_out_blocked+=std::isfinite(probe.out_fraction) && probe.out_fraction<1.e-3f ? 1u : 0u;
                if(std::isfinite(probe.out_fraction)) probe_out_min=std::min(probe_out_min,probe.out_fraction);
                start_byte_min=std::min(start_byte_min,probe.start_byte);start_byte_max=std::max(start_byte_max,probe.start_byte);
            }
            static constexpr const char* push_key_names[9]{"-","W","WA","A","SA","S","SD","D","WD"};
            if(mode==tb_mode::push) {
                if(push_lines_left>0) {
                    --push_lines_left;
                    constexpr float radians=3.14159265f/180.f;
                    const float wx=std::cos(wish_yaw*radians),wy=std::sin(wish_yaw*radians);
                    // Angle between the wish and -normal (0 = straight into the wall).
                    const float into=-(wx*normal.x+wy*normal.y);
                    const float off=std::atan2(wx*normal.y-wy*normal.x,into)*(180.f/3.14159265f);
                    diag::writef(diag::level::info,
                        "[tb v2 push] cmd=%lld tick=%d/%d kind=%s wish=(%.3f,%.3f) yaw=%.1f normal=(%.3f,%.3f) wish_vs_in=%.1f dot_in=%.3f"
                        " step_in=%.4f depth=%.4f origin=(%.3f,%.3f,%.3f) velocity=(%.2f,%.2f,%.2f) key=%s@%.1f seam_offset=%.2f"
                        " probe=(ran=%d,overlap=%d,zero=%.4f/%d/%d,in=%.4f/%d,out=%.4f/%d,b7=%d) duck=%d frozen=%d",
                        static_cast<long long>(command),push_tick,push_limit,tb_push_kind_names[std::min<std::size_t>(static_cast<std::size_t>(push_kind),2)],
                        wx,wy,wish_yaw,normal.x,normal.y,off,into,step_in,has_depth ? depth : 0.f,
                        origin.x,origin.y,origin.z,velocity.x,velocity.y,velocity.z,
                        push_key_names[std::clamp(key+1,0,8)],yaw_offset,seam_offset,
                        probe.ran ? 1 : 0,probe.overlap ? 1 : 0,probe.zero_fraction,probe.zero_solid,probe.zero_hit,
                        probe.in_fraction,probe.in_solid,probe.out_fraction,probe.out_solid,probe.start_byte,
                        duck ? 1 : 0,frozen ? 1 : 0);
                } else ++push_lines_dropped;
            }
            if(event) {
                const std::string_view e{event};
                if(e=="engage-wedge") ++engaged_wedge;
                if(e=="engage-overlap") ++engaged_overlap;
                if(e.starts_with("engage")) ++engaged;
                else if(e=="entered-inside") ++inside;
                else if(e=="failed") ++failed;
                else if(e=="frozen") ++frozen_events;
                else if(e=="duck") ++ducks;
                else if(e=="lost-wall") ++lost;
                else if(e=="left-wall") ++left;
                if(events_left>0) {
                    --events_left;
                    static constexpr const char* key_names[9]{"-","W","WA","A","SA","S","SD","D","WD"};
                    diag::writef(diag::level::info,
                        "[tb v2 event] cmd=%lld event=%s mode=%s ground=%d origin=(%.3f,%.3f,%.3f) velocity=(%.2f,%.2f,%.2f) normal=(%.3f,%.3f) depth=%.3f overlap=%d seam=(%s,ahead=%.2f,offset=%.2f) key=%s@%.1f duck=%d frozen=%d traces=%d"
                        " along=%.1f travel=%.0f push=%d/%d kind=%s cooling=%d probe=(zero=%.4f/%d/%d,in=%.4f/%d,out=%.4f/%d,b7=%d)",
                        static_cast<long long>(command),event,tb_mode_name(mode),grounded ? 1 : 0,
                        origin.x,origin.y,origin.z,velocity.x,velocity.y,velocity.z,normal.x,normal.y,
                        has_depth ? depth : 0.f,overlap ? 1 : 0,seam.found ? tb_seam_kind_name(seam.kind) : "none",
                        seam.found ? seam.ahead : 0.f,seam_offset,key_names[std::clamp(key+1,0,8)],yaw_offset,
                        duck ? 1 : 0,frozen ? 1 : 0,traces,
                        along_speed,travel,push_tick,push_limit,tb_push_kind_names[std::min<std::size_t>(static_cast<std::size_t>(push_kind),2)],
                        cooling ? 1 : 0,probe.zero_fraction,probe.zero_solid,probe.zero_hit,
                        probe.in_fraction,probe.in_solid,probe.out_fraction,probe.out_solid,probe.start_byte);
                } else ++events_dropped;
            }
            if(now<next_log) return;
            next_log=now+std::chrono::seconds(5);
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
            const unsigned active_count=std::max(active_samples,1u);
            diag::writef(diag::level::info,
                "[tb v2] samples=%u ground=%u air=%u active=%u live_wall=%u last_reason=%s"
                " modes(none/approach/seam/push/inside/released/air)=%u/%u/%u/%u/%u/%u/%u"
                " seam=(ticks=%u,ahead_avg=%.2f,ahead_min=%.2f,step=%u,angle=%u,corner=%u,gap=%u,solid=%u)"
                " overlap=%u depth=(max=%.3f,last=%.3f) speed_avg=%.1f duck=%u frozen=%u"
                " transitions=(engaged=%u,inside=%u,failed=%u,frozen=%u,duck=%u,lost=%u,left=%u,dropped_events=%u)"
                " traces=(avg=%.1f,peak=%u,scan_peak=%u,filled_peak=%u)"
                " keys(-/W/WA/A/SA/S/SD/D/WD)=%u/%u/%u/%u/%u/%u/%u/%u/%u yaw_avg=%.2f recent=[%s]"
                " push=(ticks=%u,wedge=%u,step_in_sum=%.3f,step_in_max=%.4f,engaged_wedge=%u,engaged_overlap=%u,lines_dropped=%u)"
                " recover=%u cooling=%u probe=(ran=%u,overlap=%u,solid=%u,out_blocked=%u,out_min=%.4f,zero_hit=%u,b7=%d..%d)",
                samples,ground,air,active_samples,live_samples,last_reason,
                modes[0],modes[1],modes[2],modes[3],modes[4],modes[5],modes[6],
                seam_samples,seam_samples ? seam_ahead_sum/seam_samples : 0.,seam_samples ? seam_ahead_min : 0.f,
                kinds[1],kinds[2],kinds[3],kinds[4],kinds[5],
                overlap_samples,have_depth ? depth_max : 0.f,have_depth ? depth_last : 0.f,
                samples ? speed_sum/samples : 0.,duck_samples,frozen_samples,
                engaged,inside,failed,frozen_events,ducks,lost,left,events_dropped,
                samples ? traces_sum/samples : 0.,peak_traces,scan_peak,filled_peak,
                key_counts[0],key_counts[1],key_counts[2],key_counts[3],key_counts[4],key_counts[5],
                key_counts[6],key_counts[7],key_counts[8],yaw_sum/active_count,recent_text,
                push_samples,wedge_samples,step_in_sum,push_samples ? step_in_max : 0.f,engaged_wedge,engaged_overlap,push_lines_dropped,
                recover_samples,cooling_samples,probe_ran,probe_overlap,probe_solid,probe_out_blocked,
                probe_ran ? probe_out_min : -1.f,probe_zero_hit,probe_ran ? start_byte_min : -1,probe_ran ? start_byte_max : -1);
            samples=ground=air=active_samples=0;modes={};kinds={};
            seam_samples=overlap_samples=duck_samples=frozen_samples=live_samples=0;
            seam_ahead_sum=speed_sum=traces_sum=yaw_sum=0.;seam_ahead_min=depth_max=depth_last=0.f;have_depth=false;
            peak_traces=scan_peak=filled_peak=0;
            for(auto& c:key_counts) c=0;
            recent_count=0;
            engaged=inside=failed=frozen_events=ducks=lost=left=0;
            events_left=tb_events_per_window;events_dropped=0;
            push_lines_left=tb_push_lines_per_window;push_lines_dropped=push_samples=wedge_samples=recover_samples=cooling_samples=0;
            step_in_sum=0.;step_in_max=0.f;
            probe_ran=probe_overlap=probe_zero_hit=probe_solid=probe_out_blocked=0;probe_out_min=2.f;
            start_byte_min=256;start_byte_max=-1;engaged_wedge=engaged_overlap=0;
            last_reason="none";
        }
    };
}
