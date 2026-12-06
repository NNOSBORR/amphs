// Texture Bug v33 (texture_seam.hpp): seam rows from collision-mesh
// triangles, row pick, crossing time, approach law, pulses, tracker.
// Pure math (the engine side is impl/texture_seam.cpp).
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <vector>
#include "../project/core/features/movement/texture_seam.hpp"
namespace d=features::movement::detail;

// Quad on the plane x=wall facing -x, split by a diagonal. open_top / open_bottom
// mark the horizontal edges without a welded neighbour.
static void quad(std::vector<d::seam_triangle>& out,float wall,float y0,float y1,float z0,float z1,bool open_top,bool open_bottom) {
    const d::seam_vec p00{wall,y0,z0},p10{wall,y1,z0},p01{wall,y0,z1},p11{wall,y1,z1};
    // lo: p00,p01,p10 -> edges (p00,p01) side, (p01,p10) diagonal, (p10,p00) bottom
    d::seam_triangle lo{{p00,p01,p10},0};
    if(open_bottom) lo.open|=4;
    // hi: p10,p01,p11 -> edges (p10,p01) diagonal, (p01,p11) top, (p11,p10) side
    d::seam_triangle hi{{p10,p01,p11},0};
    if(open_top) hi.open|=2;
    out.push_back(lo);out.push_back(hi);
}

int main() {
    const d::seam_vec n{-1.f,0.f,0.f},p{100.f,0.f,0.f};
    // Lower mesh z 0..24 (its top edges open), upper mesh 24..48 and 48..72
    // welded to each other (row 48 welded), bottom of the upper mesh open.
    std::vector<d::seam_triangle> tris;
    for(float y=-96.f;y<96.f;y+=48.f) {
        quad(tris,100.f,y,y+48.f,0.f,24.f,true,false);
        quad(tris,100.f,y,y+48.f,24.f,48.f,false,true);
        quad(tris,100.f,y,y+48.f,48.f,72.f,false,false);
    }
    // Off-plane (1 u behind) and a floor triangle: ignored.
    tris.push_back({{d::seam_vec{101.f,0.f,10.f},{101.f,0.f,20.f},{101.f,10.f,10.f}},7});
    tris.push_back({{d::seam_vec{0.f,0.f,0.f},{10.f,0.f,0.f},{0.f,10.f,0.f}},7});
    {
        const auto rows=d::collect_seam_rows(tris,n,p);
        assert(rows.triangles==static_cast<int>(tris.size()));
        assert(rows.on_wall==24);
        int open24=-1,row48=-1,row72=-1;
        for(int r=0;r<rows.count;++r) {
            if(std::fabs(rows.rows[r].z-24.f)<.01f) open24=r;
            if(std::fabs(rows.rows[r].z-48.f)<.01f) row48=r;
            if(std::fabs(rows.rows[r].z-72.f)<.01f) row72=r;
        }
        assert(open24>=0 && row48>=0 && row72>=0);
        assert(rows.rows[open24].open==4 && rows.rows[open24].welded==0);
        // Neighbouring edges merge into one span (tangent of n=(-1,0) is (0,-1)).
        assert(rows.rows[open24].span_count==1);
        assert(std::fabs(rows.rows[open24].spans[0].a0+96.f)<1.e-3f && std::fabs(rows.rows[open24].spans[0].a1-96.f)<1.e-3f);
        assert(rows.rows[row48].open==0 && rows.rows[row48].welded==4);
        // Top row of the wall is open here (nothing above): a row like any other.
        const auto pick=d::pick_seam_row(rows,40.f,0.f,16.f);
        assert(pick && std::fabs(pick->z-24.f)<.01f && pick->overlap>=31.f);
        // Feet at 60: the welded row 48 is skipped, 24 is the open one.
        const auto pick60=d::pick_seam_row(rows,60.f,0.f,16.f);
        assert(pick60 && std::fabs(pick60->z-24.f)<.01f);
        // Feet below every open row in reach: none (row 24 above the feet).
        assert(!d::pick_seam_row(rows,20.f,0.f,16.f));
        // Hull past the end of the open span (along 200): none.
        assert(!d::pick_seam_row(rows,40.f,-200.f,16.f));
        // Feet resting at seam + 1/32 (air stuck): still the same row.
        const auto rest=d::pick_seam_row(rows,24.f+1.f/32.f,0.f,16.f);
        assert(rest && std::fabs(rest->z-24.f)<.01f);
    }
    // Welded wall (one mesh): no open row at all.
    {
        std::vector<d::seam_triangle> welded;
        for(float y=-96.f;y<96.f;y+=48.f) {quad(welded,100.f,y,y+48.f,0.f,24.f,false,false);quad(welded,100.f,y,y+48.f,24.f,48.f,false,false);}
        auto rows=d::collect_seam_rows(welded,n,p);
        assert(!d::pick_seam_row(rows,40.f,0.f,16.f));
        // The hull radar confirms the welded row at 24: picked (in game every
        // row was welded, 2026-10-16 08:25).
        d::add_radar_row(rows,24.f,0.f,16.f);
        const auto radar=d::pick_seam_row(rows,40.f,0.f,16.f);
        assert(radar && std::fabs(radar->z-24.f)<.01f);
        // A radar stop between rows becomes its own row.
        d::add_radar_row(rows,31.5f,0.f,16.f);
        const auto between=d::pick_seam_row(rows,40.f,0.f,16.f);
        assert(between && std::fabs(between->z-31.5f)<.01f);
    }
    // Crossing time = brute force of the same integrator.
    for(const float vz:{-30.f,-150.f,-300.f}) for(const float dz:{.5f,3.f,12.f,40.f}) {
        const int t=d::seam_ticks_to_cross(dz,vz,800.f);
        assert(t>=0);
        float z=dz,v=vz;int k=0;
        for(;k<64;++k) {v-=6.25f;z=std::round((z+v/64.f)*64.f)/64.f;v-=6.25f;if(z<d::seam_catch_band) break;}
        assert(k==t);
    }
    assert(d::seam_ticks_to_cross(.01f,-10.f,800.f)==0);
    // Approach law model: a pulse at the END of the tick sets the new speed
    // for 1/64 of it. With exact pulses the gap at the start of the crossing
    // tick is g_pre and the crossing speed is v_cross.
    for(const float g0:{.06f,.035f,.2f}) for(const float g_pre:{.0277f,.029f}) for(const float v_cross:{.05f,.09f}) {
        float g=g0,vn=0.f;
        for(int t=8;t>=1;--t) {
            const float target=d::seam_inward_target(t,g,vn,g_pre,v_cross);
            g-=vn*63.f/4096.f+target/4096.f;
            vn=target;
        }
        assert(std::fabs(g-g_pre)<2.e-5f);
        assert(std::fabs(vn-v_cross)<1.e-6f);
        assert(d::seam_inward_target(0,g,vn,g_pre,v_cross)==vn);
    }
    // Pulses: one slice reaches a small inward speed with the rest along.
    {
        constexpr float slice=46.875f/64.f;
        const auto a=d::seam_pulse_for(0.f,0.f,.08f,0.f,slice);
        assert(a.slices==1 && std::fabs(a.into*slice-.08f)<1.e-5f && std::fabs(a.into*a.into+a.along*a.along-1.f)<1.e-4f);
        // Braking 100 u/s along: the whole tick, mostly backwards.
        const auto b=d::seam_pulse_for(0.f,100.f,0.f,0.f,slice);
        assert(b.slices==64 && b.along<-.99f);
        // Leftover along speed is braked, not added to.
        const auto c=d::seam_pulse_for(.0f,.4f,.05f,0.f,slice);
        assert(c.slices==1 && c.along<0.f);
        // Nothing to do.
        assert(d::seam_pulse_for(.08f,0.f,.08f,0.f,slice).slices==0);
        // Into the face = -normal.
        const auto w=d::seam_world_dir(n,d::seam_input{1,1.f,0.f,false});
        assert(std::fabs(w.x-1.f)<1.e-6f && std::fabs(w.y)<1.e-6f);
    }
    // Hold options: start-of-tick single slices first, nothing last.
    {
        std::array<d::seam_hold_option,96> o{};
        const int count=d::seam_hold_options(o);
        assert(count==2*2*static_cast<int>(d::seam_hold_psis.size())*2+1);
        assert(o[0].first && o[0].slices==1 && o[0].psi==1.f);
        assert(o[count-1].slices==0);
        const auto in=d::seam_hold_input(o[2]);   // psi 90, side +1
        assert(in.slices==1 && std::fabs(in.into-1.f)<1.e-6f && in.first);
    }
    // Slide hold: full-tick key with v.w = cap - add, on the chosen side.
    {
        const d::seam_vec v{0.f,139.f,-6.2f};
        const auto in=d::seam_slide_input(n,v,30.f,.1f,-1.f);
        assert(in && in->slices==64 && in->into>0.f);
        // World dir back from the wall frame: v.w = 29.9.
        const auto w=d::seam_world_dir(n,*in);
        assert(std::fabs(w.x*v.x+w.y*v.y-29.9f)<1.e-3f);
        const auto out=d::seam_slide_input(n,v,30.f,.1f,1.f);
        assert(out && out->into<0.f);
        // Too slow to slide (inside the cap): no slide input.
        assert(!d::seam_slide_input(n,d::seam_vec{0.f,20.f,0.f},30.f,.1f,-1.f));
    }
    // Tracker: falling, catch at seam + 1/32, held, then fall-through ends it.
    {
        d::seam_tracker tr{24.f,-120.f};
        assert(tr.feed(0,{0,0,26.f},{0,0,-126.f},false));
        assert(tr.feed(1,{0,0,24.f+1.f/32.f},{0,0,-6.25f},false));
        assert(tr.catch_tick==1 && tr.status==d::seam_status::catched);
        assert(tr.feed(2,{0,0,24.f+1.f/32.f},{.2f,0,-6.15f},false));
        assert(tr.held==2 && tr.stuck_signature);
        assert(!tr.feed(3,{0,0,23.8f},{0,0,-12.5f},false));
        d::seam_tracker miss{24.f,-120.f};
        assert(miss.feed(0,{0,0,25.f},{0,0,-130.f},false));
        assert(!miss.feed(1,{0,0,22.f},{0,0,-136.f},false) && miss.status==d::seam_status::missed);
        d::seam_tracker land{24.f,-120.f};
        assert(!land.feed(0,{0,0,0.f},{0,0,0.f},true) && land.status==d::seam_status::landed);
    }
    std::cout<<"PASS: texture seam rows, pick, crossing, approach law, pulses, hold options, tracker\n";
    return 0;
}
