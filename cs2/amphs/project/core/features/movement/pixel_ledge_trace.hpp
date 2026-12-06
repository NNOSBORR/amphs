#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include "pixel_ledge.hpp"

// Pixel Surf v32 per-attempt trace (2026-10-15): one block per attempt (the
// consecutive falling commands the ledge solver worked on one ledge), one line
// per command - real state, the decision and the controller, and what the
// engine predicted for the next tick; the next line carries the error of that
// prediction. Written when the attempt ends. Include after diag.
namespace features::movement::detail {
    struct ledge_trace_row {
        std::intptr_t command{};
        float dz{}, gap{}, vn{}, vz{}, along{};
        char decision{'-'};                 // see ledge_trace_legend
        bool final_approach{}, hanging{};
        // Chosen controller (policy decisions).
        float policy_gap{}, policy_bias{}; bool policy_fast{};
        float push{};                       // p sent (push map)
        // Engine prediction for the next tick.
        bool predicted{};
        ledge_status status{};
        int first_catch{-1}, streak{};
        float pred_gap{}, pred_vz{}, pred_dz{};
        int runs{};                         // engine runs this command
        int key{-1};                        // W/A/S/D combination sent (wish_key_names index-1)
        // Corner runs this command: how many, and the best one (longest streak
        // on the next lip, else the closest crossing of its top band).
        int corner_runs{}, corner_streak{}, corner_first{-1};
        ledge_status corner_status{};
        float corner_gap{};
        // Vertex ahead (curve): angle (-1 = none), convex, ticks of the contact
        // corner to it, plans run, and the committed step of the winning plan
        // (B brake/lead, 1 = k1 pulse, 2 = k2 pulse + switch).
        float vertex_angle{-1.f}, vertex_ticks{};
        bool vertex_convex{};
        int vertex_plans{}, vertex_lead{-1}, vertex_brake{}, vertex_k1{}, vertex_k2{};
        char vertex_step{'-'};
    };
    // Decision codes.
    inline constexpr const char* ledge_trace_legend=
        "P=controller catch (g=-1 coast, g=-2 v24 hold, g=-3 nudge b=+out/-in add, g=-5 user steer b=+-1, g=-6 speed gain, g=-7 lean b=+-1) H=hold fallback T=corner transfer B=concave corner brake (key=slices) R=stay (v24 hold, nothing holds) C=closest controller S=P steer K=constant-push catch"
        " U=stuck pulse E=too early V=yield to v24 X=no command"
        " Y=vertex plan (brake/lead/k1 pulse) Z=vertex switch (k2 pulse, lock -> next segment)";

    struct ledge_trace {
        static constexpr int capacity=512;   // hangs of 128+ ticks were cut
        std::array<ledge_trace_row,capacity> rows{};
        int count{}, dropped{};
        std::uintptr_t pawn{};
        std::intptr_t last_command{};
        unsigned id{};
        ledge_target ledge{};
        float start_height{}, start_vz{}, start_speed{};
        bool active{};
        // Vertex episodes in this attempt (one per vertex point).
        int vertex_seen{}, vertex_crossed{}, vertex_lost{};
        float vertex_angle_sum{};

        // The current command's row (valid until the next begin()).
        ledge_trace_row* current{};

        void begin(std::uintptr_t who,std::intptr_t command,const ledge_target& l,const math::vector3& origin,
            const math::vector3& velocity,float ext_x,float ext_y)
        {
            if(active && (who!=pawn || command-last_command!=1 || !ledge_same(l,ledge))) flush("broken");
            if(!active) {
                *this=ledge_trace{.id=id+1};
                active=true;pawn=who;ledge=l;
                start_height=origin.z-l.top;start_vz=velocity.z;start_speed=std::hypot(velocity.x,velocity.y);
            }
            last_command=command;
            current=nullptr;
            if(count>=capacity) {++dropped;return;}
            auto& r=rows[count++];
            r=ledge_trace_row{};
            r.command=command;
            r.dz=origin.z-l.top;
            r.gap=ledge_gap_at(l,origin,ext_x,ext_y);
            r.vn=velocity.x*l.normal.x+velocity.y*l.normal.y;
            r.vz=velocity.z;
            const float vn=r.vn;
            r.along=std::hypot(velocity.x-l.normal.x*vn,velocity.y-l.normal.y*vn);
            current=&r;
        }
        // The lock moved to the next segment of the same lip (vertex switch):
        // the attempt goes on with it.
        void relock(const ledge_target& l) { if(active && l.valid) ledge=l; }
        void vertex_seen_event(float angle) { ++vertex_seen;vertex_angle_sum+=angle; }
        void vertex_outcome(bool crossed) { ++(crossed ? vertex_crossed : vertex_lost); }

        // The command after the attempt had no ledge work (rising, landed,
        // lost the ledge, pawn change): the attempt ends.
        void end(const char* why) { if(active) flush(why); }

        void predict(const ledge_tick& first,float ext_x,float ext_y) {
            if(!current) return;
            current->predicted=true;
            current->pred_gap=ledge_gap_at(ledge,first.origin,ext_x,ext_y);
            current->pred_vz=first.velocity.z;
            current->pred_dz=first.origin.z-ledge.top;
        }

        struct small_text { char c[96]{}; };
        static small_text corner_text(const ledge_trace_row& r) {
            small_text t{};
            if(r.corner_runs>0) {
                const char* st=r.corner_status==ledge_status::catched ? "catch" : r.corner_status==ledge_status::off ? "off"
                    : r.corner_status==ledge_status::over ? "over" : "none";
                std::snprintf(t.c,sizeof(t.c)," corner=(runs=%d best=%s streak=%d first=%d gapB=%.5f)",
                    r.corner_runs,st,r.corner_streak,r.corner_first,r.corner_gap);
            }
            return t;
        }
        static small_text vertex_text(const ledge_trace_row& r) {
            small_text t{};
            if(r.vertex_angle>=0.f)
                std::snprintf(t.c,sizeof(t.c)," vertex=(a=%.2f %s tau=%.2f plans=%d lead=%d brake=%d k=%d/%d step=%c)",
                    r.vertex_angle,r.vertex_convex ? "cvx" : "ccv",r.vertex_ticks,r.vertex_plans,r.vertex_lead,r.vertex_brake,
                    r.vertex_k1,r.vertex_k2,r.vertex_step);
            return t;
        }
        void flush(const char* why) {
            if(!active) return;
            active=false;
            if(count<=0) return;
            int hang=0,best_run=0,run=0,catches=0;
            for(int i=0;i<count;++i) {
                const auto& r=rows[i];
                const bool h=r.vz>=-7.f && r.vz<=-6.f;
                hang+=h ? 1 : 0;run=h ? run+1 : 0;best_run=std::max(best_run,run);
                catches+=(r.decision=='P' || r.decision=='H' || r.decision=='K' || r.decision=='U' || r.decision=='Y' || r.decision=='Z') ? 1 : 0;
            }
            diag::writef(diag::level::info,
                "[pixel attempt %u] end=%s rows=%d dropped=%d hang_ticks=%d best_hang=%d catch_cmds=%d"
                " ledge=(n=%.3f,%.3f top=%.3f face=%.3f,%.3f) start=(height=%.2f vz=%.1f speed=%.1f)"
                " vertex=(seen=%d,crossed=%d,lost=%d,angle_avg=%.2f) legend={%s}",
                id,why,count,dropped,hang,best_run,catches,ledge.normal.x,ledge.normal.y,ledge.top,ledge.face.x,ledge.face.y,
                start_height,start_vz,start_speed,vertex_seen,vertex_crossed,vertex_lost,
                vertex_seen ? vertex_angle_sum/static_cast<float>(vertex_seen) : 0.f,ledge_trace_legend);
            for(int i=0;i<count;++i) {
                const auto& r=rows[i];
                // Error of the previous row's prediction against this row.
                float err_gap=std::numeric_limits<float>::quiet_NaN(),err_vz=err_gap;
                if(i>0 && rows[i-1].predicted && r.command-rows[i-1].command==1) {
                    err_gap=r.gap-rows[i-1].pred_gap;err_vz=r.vz-rows[i-1].pred_vz;
                }
                const char* status=!r.predicted ? "-" : r.status==ledge_status::catched ? "catch"
                    : r.status==ledge_status::off ? "off" : r.status==ledge_status::over ? "over" : "none";
                diag::writef(diag::level::info,
                    "[pixel attempt %u] #%d cmd=%lld dz=%.4f gap=%.5f vn=%.3f vz=%.3f along=%.1f %c%s%s"
                    " ctl=(g=%.3f b=%.3f %s) p=%.4f runs=%d pred=(%s first=%d streak=%d gap=%.5f vz=%.3f dz=%.4f)"
                    " err_prev=(gap=%.5f vz=%.3f) key=%d%s%s",
                    id,i,static_cast<long long>(r.command),r.dz,r.gap,r.vn,r.vz,r.along,r.decision,
                    r.final_approach ? " final" : "",r.hanging ? " hanging" : "",
                    r.policy_gap,r.policy_bias,r.policy_fast ? "fast" : "slow",r.push,r.runs,status,
                    r.first_catch,r.streak,r.pred_gap,r.pred_vz,r.pred_dz,err_gap,err_vz,r.key,corner_text(r).c,vertex_text(r).c);
            }
            count=0;
        }
    };
}
