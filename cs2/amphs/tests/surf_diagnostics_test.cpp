#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <string>
#include "../project/core/features/movement/pixel_surf_diagnostics.hpp"
#include "../project/core/features/movement/edgebug_diagnostics.hpp"
int main() {
    _set_error_mode(_OUT_TO_STDERR);_set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    using features::movement::detail::surf_diagnostics;
    const auto sample=[](const char* mode,bool active,float magic) {
        surf_diagnostics s;s.enabled=true;s.mode=mode;s.active=s.found_wall=active;
        s.reason=active?"wall-alignment":"ground-or-invalid-state";s.sample[13]=magic;
    };
    sample("pixel",true,29.933001f);assert(diag::records.size()==2);
    sample("pixel",true,99.f);assert(diag::records.size()==2);
    sample("texture",false,0.f);assert(diag::records.size()==3);
    assert(diag::records.back().find("mode=texture")!=std::string::npos);
    assert(diag::records.back().find("samples=1 walls=0")!=std::string::npos);
    sample("texture",true,27.866333f);assert(diag::records.size()==3);
    sample("pixel",true,30.006001f);assert(diag::records.size()==5);
    assert(diag::records.back().find("sample] mode=pixel")!=std::string::npos);
    assert(diag::records.back().find("magic=30.006001")!=std::string::npos);
    for(const auto& s:diag::records)assert(s.find("magic=99.")==std::string::npos);
    // v19 search fields: entry candidates/distance/horizon/strategy.
    {
        const auto before=diag::records.size();
        surf_diagnostics s;s.enabled=true;s.mode="texture";s.active=s.found_wall=s.entry=true;
        s.reason="auto-entry";s.entry_candidates=3;s.distance=42.f;s.entry_horizon=64;s.entry_turning=true;
        s.entry_spot=true;s.encoding=1;s.yaw_change=-7.5f;
        (void)before;
    }
    bool entry_line=false;
    for(const auto& r:diag::records) if(r.find("[surf v24] mode=texture")!=std::string::npos) {
        entry_line=r.find("candidates_avg=3.00")!=std::string::npos && r.find("distance_avg=42.00")!=std::string::npos
            && r.find("horizon=64")!=std::string::npos && r.find("turning=1")!=std::string::npos
            && r.find("from_spot=1")!=std::string::npos && r.find("WA@-7.5")!=std::string::npos;
    }
    assert(entry_line);
    // v21 Pixel entry/hold: aggregate + one event line per entry start, hold
    // start (after an entry or not) and hold end/loss (buffered, written with
    // the 5 s window). The first sample after a mode switch opens a window.
    {
        const auto before=diag::records.size();
        { surf_diagnostics s;s.enabled=true;s.mode="texture";s.reason="tb-approach"; }
        { surf_diagnostics s;s.enabled=true;s.mode="pixel";s.active=s.entry=s.entry_searched=s.entry_arrival=s.found_wall=true;
          s.reason="auto-entry";s.entry_ticks=9;s.entry_routed=2;s.entry_candidates=3;s.vz=-40.f;
          s.hold_ended=s.hold_lost=true;s.hold_length=42;s.hold_slip_ticks=40; }
        bool line=false;int starts=0,lost=0;
        for(std::size_t i=before;i<diag::records.size();++i) {
            const auto& r=diag::records[i];
            if(r.find("[surf v24] mode=pixel")!=std::string::npos)
                line=r.find("pixel_entry=(searches=1,planned=1,starts=1,arrived=0,budget=0,routed_avg=2.00,from_edge=0,to_range=1,displaced=0)")!=std::string::npos
                    && r.find("pixel_hold=(ticks=0,direct=0,slip=0,episodes=0,from_entry=0,ended=1,lost=1,len_avg=42.0,len_max=42,len30=1)")!=std::string::npos;
            if(r.find("[surf v24 event] mode=pixel kind=entry-start entry_ticks=9")!=std::string::npos) ++starts;
            if(r.find("[surf v24 event] mode=pixel kind=hold-lost entry_ticks=9 hold_len=42 slip=40")!=std::string::npos) ++lost;
        }
        assert(line && starts==1 && lost==1);
        // Consecutive entry commands are one approach; a hold right after it is an arrival.
        const auto mid=diag::records.size();
        { surf_diagnostics s;s.enabled=true;s.mode="texture";s.reason="tb-approach"; }
        { surf_diagnostics s;s.enabled=true;s.mode="pixel";s.active=s.hold_engaged=s.hold_direct=s.hold_started=s.hold_after_entry=s.hold_slip=true;
          s.reason="wall-alignment"; }
        bool arrived=false;
        for(std::size_t i=mid;i<diag::records.size();++i) {
            const auto& r=diag::records[i];
            if(r.find("[surf v24] mode=pixel")!=std::string::npos)
                arrived=r.find("arrived=1")!=std::string::npos && r.find("pixel_hold=(ticks=1,direct=1,slip=1,episodes=1,from_entry=1")!=std::string::npos;
            assert(r.find("kind=entry-start")==std::string::npos);
        }
        assert(arrived);
    }
    // v22: why no route (one count per failed search), cache / handover /
    // raw-face counters and the predicted contact of planned commands.
    {
        const auto before=diag::records.size();
        { surf_diagnostics s;s.enabled=true;s.mode="texture";s.reason="tb-approach"; }
        { surf_diagnostics s;s.enabled=true;s.mode="pixel";s.entry_searched=true;s.entry_fail=4;s.reason="entry-past-apex";s.entry_edges=0; }
        bool line=false;
        for(std::size_t i=before;i<diag::records.size();++i) {
            const auto& r=diag::records[i];
            if(r.find("[surf v24] mode=pixel")!=std::string::npos)
                line=r.find("no_route=(no_wall=0,filtered=0,reach=0,past_apex=1,late=0,")!=std::string::npos
                    && r.find("entry_v22=(cached=0,finishing=0,from_face=0,edges_peak=0,")!=std::string::npos;
        }
        assert(line);
        const auto mid=diag::records.size();
        { surf_diagnostics s;s.enabled=true;s.mode="texture";s.reason="tb-approach"; }
        { surf_diagnostics s;s.enabled=true;s.mode="pixel";s.active=s.entry=s.entry_searched=s.found_wall=true;s.entry_fail=0;
          s.entry_cached=s.entry_finishing=s.entry_from_face=true;s.entry_contact_vz=36.5f;s.entry_contact_in=9.5f;s.reason="auto-entry"; }
        bool planned=false;
        for(std::size_t i=mid;i<diag::records.size();++i) {
            const auto& r=diag::records[i];
            if(r.find("[surf v24] mode=pixel")!=std::string::npos)
                planned=r.find("entry_v22=(cached=1,finishing=1,from_face=1,edges_peak=-1,filtered_avg=0.00,contact_vz_avg=36.5,contact_in_avg=9.5)")!=std::string::npos
                    && r.find("no_route=(no_wall=0,filtered=0,reach=0,past_apex=0,")!=std::string::npos;
        }
        assert(planned);
    }
    // v23: wall jump assist counters (own line) and hold episodes split by
    // the vz of their first command, with slip counts; entry-low-vz tally.
    // A window is logged on the first sample after a mode switch, so every
    // case is one texture sample + one pixel sample.
    {
        struct window_out {std::string wall,main,events;};
        const auto window=[](auto&& setup) {
            const auto before=diag::records.size();
            { surf_diagnostics s;s.enabled=true;s.mode="texture";s.reason="tb-approach"; }
            { surf_diagnostics s;s.enabled=true;s.mode="pixel";setup(s); }
            std::string wall,main,events;
            for(std::size_t i=before;i<diag::records.size();++i) {
                const auto& r=diag::records[i];
                if(r.find("[surf v24 wall_jump] mode=pixel")!=std::string::npos) wall=r;
                if(r.find("[surf v24] mode=pixel")!=std::string::npos) main=r;
                if(r.find("[surf v24 event] mode=pixel")!=std::string::npos) events+=r+"|";
            }
            return window_out{wall,main,events};
        };
        const auto has=[](const std::string& line,const char* text) {
            const bool ok=line.find(text)!=std::string::npos;
            if(!ok) std::cout<<"missing "<<text<<" in "<<line<<std::endl;
            return ok;
        };
        // New arm, jump held back this command.
        auto w=window([](surf_diagnostics& s){s.wj_checked=s.wj_new_arm=s.wj_steered=s.wj_delayed=true;s.wj_gap=12.f;s.active=true;s.reason="wall-jump-delay";});
        assert(has(w.wall,"wall_jump=(checks=1,arms=1,steered=1,delayed=1,released=0,contact_on_jump=0,gave_up=0,exit_release=0,unsupported=0,far=0,no_wall=0,short_face=0,gap_avg=12.00,"));
        // Released on contact after 3 held commands (event hold_len = delay).
        w=window([](surf_diagnostics& s){s.wj_checked=s.wj_steered=s.wj_released=s.wj_ready=true;s.wj_delay_count=3;s.active=true;s.reason="wall-jump-contact";});
        assert(has(w.wall,"released=1,contact_on_jump=1,gave_up=0,exit_release=0,") && has(w.wall,"delay_avg=3.00,delay_max=3,"));
        assert(has(w.events,"kind=wall-jump-contact entry_ticks=-1 hold_len=3"));
        // Gave up at the max delay; owed jump released by the exit guard; far wall.
        w=window([](surf_diagnostics& s){s.wj_checked=s.wj_steered=s.wj_released=s.wj_gave_up=true;s.wj_delay_count=16;s.active=true;s.reason="wall-jump-gave-up";});
        assert(has(w.wall,"released=1,contact_on_jump=0,gave_up=1,") && has(w.wall,"delay_max=16,") && has(w.events,"kind=wall-jump-gave-up entry_ticks=-1 hold_len=16"));
        w=window([](surf_diagnostics& s){s.wj_released=s.wj_exit_release=true;s.wj_delay_count=2;s.reason="shift-release";});
        assert(has(w.wall,"exit_release=1,") && has(w.events,"kind=wall-jump-exit entry_ticks=-1 hold_len=2"));
        w=window([](surf_diagnostics& s){s.wj_checked=s.wj_far=true;s.reason="wall-jump-far";});
        assert(has(w.wall,",far=1,no_wall=0,short_face=0,"));
        // First airborne command after the assisted jump: the hold engages.
        w=window([](surf_diagnostics& s){s.wj_handover=s.wj_handover_contact=s.hold_engaged=s.hold_started=s.active=true;s.vz=286.766f;s.reason="wall-alignment";});
        assert(has(w.wall,"handover=1,handover_contact=1,handover_hold=1)") && has(w.events,"kind=hold-after-wall-jump"));
        // Hold episodes by start vz: len/slip averages and the wall-jump count.
        w=window([](surf_diagnostics& s){s.hold_ended=true;s.hold_length=120;s.hold_slip_ticks=80;s.hold_start_vz=286.766f;s.hold_from_wall_jump=true;s.reason="ground-or-invalid-state";});
        assert(has(w.wall,"holds_by_vz=(ge250=1/1/120.0/80.0/1,v150_250=0/0/0.0/0.0/0,lt150=0/0/0.0/0.0/0)"));
        w=window([](surf_diagnostics& s){s.hold_ended=true;s.hold_length=30;s.hold_start_vz=180.f;s.reason="ground-or-invalid-state";});
        assert(has(w.wall,"v150_250=1/0/30.0/0.0/0,"));
        w=window([](surf_diagnostics& s){s.hold_ended=true;s.hold_length=27;s.hold_start_vz=122.f;s.reason="ground-or-invalid-state";});
        assert(has(w.wall,"lt150=1/0/27.0/0.0/0)"));
        // Mid-air entry refused below the contact vz threshold.
        w=window([](surf_diagnostics& s){s.entry_searched=true;s.entry_fail=13;s.reason="entry-low-vz";});
        assert(has(w.main,"budget=0,low_vz=1)") && has(w.main,"entry-low-vz:1") && w.wall.empty());
        // v24: abort reasons split (filtered / tilted / lost / unreachable),
        // crouched arms, bhop landings (defer event with the gap), the
        // deferred arm's release and handover, first-hold vz and hold source.
        w=window([](surf_diagnostics& s){s.wj_checked=s.wj_filtered=true;s.reason="wall-jump-filtered";});
        assert(has(w.wall,"abort=(no_wall=0,filtered=1,tilted=0,short_face=0,far=0,unsupported=0,unreachable=0,lost=0,gave_up=0,exit=0) ducked=0"));
        w=window([](surf_diagnostics& s){s.wj_checked=s.wj_tilted=s.wj_lost=true;s.reason="wall-jump-tilted";});
        assert(has(w.wall,"tilted=1,") && has(w.wall,"lost=1,"));
        w=window([](surf_diagnostics& s){s.wj_checked=s.wj_steered=s.wj_released=s.wj_gave_up=s.wj_unreachable=s.wj_ducked=s.active=true;
            s.wj_delay_count=4;s.reason="wall-jump-gave-up";});
        assert(has(w.wall,"unreachable=1,lost=0,gave_up=1,exit=0) ducked=1"));
        w=window([](surf_diagnostics& s){s.hop_checked=s.hop_defer=true;s.wj_gap=12.5f;s.reason="entry-past-apex";});
        assert(has(w.wall,"bhop=(landings=1,deferred=1,touching_hop=0,far_hop=0,no_wall_hop=0,defer_arms=0,") && has(w.events,"kind=bhop-hop-deferred")
            && has(w.events,"gap=12.500"));
        w=window([](surf_diagnostics& s){s.hop_checked=s.hop_touching=true;s.reason="entry-past-apex";});
        assert(has(w.wall,"landings=1,deferred=0,touching_hop=1,"));
        w=window([](surf_diagnostics& s){s.wj_checked=s.wj_new_arm=s.wj_steered=s.wj_released=s.wj_ready=s.wj_from_defer=s.active=true;
            s.wj_delay_count=0;s.reason="wall-jump-contact";});
        assert(has(w.wall,"defer_arms=1,defer_released=1,defer_contact=1,"));
        w=window([](surf_diagnostics& s){s.wj_handover=s.wj_handover_defer=s.wj_handover_contact=s.hold_engaged=s.hold_started=s.active=true;
            s.hold_first_vz=289.493f;s.vz=289.493f;s.reason="wall-alignment";});
        assert(has(w.wall,"defer_handover=1,defer_handover_hold=1,defer_holds=0)") && has(w.wall,"first_vz=(n=1,avg=289.493,min=289.493,max=289.493)")
            && has(w.events,"kind=hold-after-wall-jump") && has(w.events,"start_vz=289.493 src=d"));
        w=window([](surf_diagnostics& s){s.hold_ended=true;s.hold_length=120;s.hold_slip_ticks=70;s.hold_start_vz=289.493f;
            s.hold_from_wall_jump=s.hold_from_defer=true;s.reason="ground-or-invalid-state";});
        assert(has(w.wall,"defer_holds=1)") && has(w.events,"kind=hold-end entry_ticks=-1 hold_len=120 slip=70") && has(w.events,"start_vz=289.493 src=d"));
    }
    // Edge Bug search line: candidates, chosen distance, horizon, key combo + yaw offset.
    {
        using features::movement::detail::edgebug_diagnostics;
        { edgebug_diagnostics e;e.enabled=true;e.reason="slip-steered";e.candidates=4;e.approach_edges=2;e.horizon=48;
          e.steered=true;e.key=7;e.key_yaw=-12.5f;e.chosen_distance=33.f;e.duck_delay=3; }
        bool search_line=false;
        for(const auto& r:diag::records) if(r.find("[edgebug search]")!=std::string::npos)
            search_line=r.find("candidates_avg=4.00")!=std::string::npos && r.find("horizon=48")!=std::string::npos
                && r.find("chosen_dist_avg=33.00")!=std::string::npos && r.find("delayed_duck=1")!=std::string::npos
                && r.find("D@-12.5")!=std::string::npos && r.find("approach_edges_avg=2.00")!=std::string::npos;
        assert(search_line);
    }
    // Forecast routes must expose intentional neutral input and distinguish
    // a finite ledge plan from the constant/self shortcut. No fake arrival.
    {
        {surf_diagnostics s;s.enabled=true;s.mode="texture";}
        const auto before=diag::records.size();
        {surf_diagnostics s;s.enabled=true;s.mode="pixel";s.active=s.entry=s.route_emitted=true;
         s.route_kind=2;s.route_locked=s.coasting=s.route_touching=true;
         s.route_target={8.f,12.f,16.f};s.entry_ticks=20;s.route_contact_nz=1.f;s.route_support_fraction=1.f;}
        bool route=false;
        for(std::size_t i=before;i<diag::records.size();++i) {
            const auto& r=diag::records[i];
            if(r.find("[surf route]")!=std::string::npos)
                route=r.find("constant=0 wall=0 ledge=1 neutral=1 revalidated=1 touching=1 confirmed=0")!=std::string::npos
                    && r.find("target=(8.000,12.000,16.000) eta=20")!=std::string::npos;
        }
        assert(route);
    }
    std::cout<<"PASS: production surf telemetry does not mix modes or stale parameter samples\n";
}
