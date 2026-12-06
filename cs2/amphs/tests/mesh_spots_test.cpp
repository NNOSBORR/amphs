// Mesh spots (mesh_spot_classify.hpp): recessed micro-steps, thin strips and
// concave folds from collision-mesh triangles. Scenes follow the simulator
// (D:\ida_work\cs2_20261017\sim exp2_microstep / exp6_seamfloor / exp6_climb):
// lower face at the lip, upper face recessed by w, strip at the lip height.
// Pure math (the engine side is impl/mesh_spots.cpp).
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>
#include "../project/core/features/movement/mesh_spot_classify.hpp"
namespace d=features::movement::detail;

namespace {
    // Wall frame: outward normal n (horizontal unit), plane offset `face`
    // (dot2(p, n) = face), tangent t = (-n.y, n.x). off(z) moves the face out.
    struct frame {
        d::seam_vec n{1.f,0.f,0.f};
        float ox{}, oy{};             // world offset (precision scenes)
        bool flip{};                  // reversed winding
        d::seam_vec at(float face,float a,float z) const {
            const d::seam_vec t{-n.y,n.x,0.f};
            return {ox+n.x*face+t.x*a,oy+n.y*face+t.y*a,z};
        }
    };
    // Grid of quads on the face, rows zs, columns every 48 along a0..a1.
    // open_top/open_bottom: the row's outer horizontal edges have no wing.
    void grid(std::vector<d::seam_triangle>& out,const frame& f,float face,float a0,float a1,const std::vector<float>& zs,
        bool open_top,bool open_bottom,const std::function<float(float)>& off={}) {
        for(std::size_t r=0;r+1<zs.size();++r) for(float a=a0;a<a1-1.e-3f;a+=48.f) {
            const float b=std::min(a+48.f,a1),z0=zs[r],z1=zs[r+1];
            const auto o=[&](float z) { return off ? off(z) : 0.f; };
            const auto p00=f.at(face+o(z0),a,z0),p10=f.at(face+o(z0),b,z0),p01=f.at(face+o(z1),a,z1),p11=f.at(face+o(z1),b,z1);
            // A (p00,p10,p11): edge 0 bottom. B (p00,p11,p01): edge 1 top.
            d::seam_triangle A{{p00,p10,p11},0},B{{p00,p11,p01},0};
            if(open_bottom && r==0) A.open|=1;
            if(open_top && r+2==zs.size()) B.open|=2;
            if(f.flip) {std::swap(A.v[1],A.v[2]);std::swap(B.v[1],B.v[2]);
                // edge bits follow the vertex order: A bottom becomes edge 2, B top edge 1 stays (p00,p01,p11 -> e1 = p01-p11).
                A.open=static_cast<std::uint8_t>((A.open&1) ? 4 : 0);}
            out.push_back(A);out.push_back(B);
        }
    }
    // Horizontal strip at z between faces f0..f1 (along a0..a1, 48 per quad).
    void strip(std::vector<d::seam_triangle>& out,const frame& f,float f0,float f1,float a0,float a1,float z) {
        for(float a=a0;a<a1-1.e-3f;a+=48.f) {
            const float b=std::min(a+48.f,a1);
            const auto p00=f.at(f0,a,z),p10=f.at(f1,a,z),p11=f.at(f1,b,z),p01=f.at(f0,b,z);
            out.push_back({{p00,p10,p11},0});out.push_back({{p00,p11,p01},0});
        }
    }
    // The simulator's micro-step: lower face at 0 (z T-72..T), upper at -w (T..T+96).
    std::vector<d::seam_triangle> step(const frame& f,float w,bool with_strip,bool welded,float T=-144.f,float a0=-96.f,float a1=96.f) {
        std::vector<d::seam_triangle> t;
        grid(t,f,0.f,a0,a1,{T-72.f,T-48.f,T-24.f,T},!welded,false);
        grid(t,f,-w,a0,a1,{T,T+24.f,T+48.f,T+72.f,T+96.f},false,!welded);
        if(with_strip) strip(t,f,-w,0.f,a0,a1,T);
        return t;
    }
    const d::mesh_spot* find(const d::mesh_spot_list& l,d::mesh_spot_kind k) {
        for(int i=0;i<l.count;++i) if(l.items[i].kind==k) return &l.items[i];
        return nullptr;
    }
    int count(const d::mesh_spot_list& l,d::mesh_spot_kind k) {
        int n=0;
        for(int i=0;i<l.count;++i) n+=l.items[i].kind==k ? 1 : 0;
        return n;
    }
    bool near(float a,float b,float e) { return std::fabs(a-b)<=e; }
}

int main() {
    auto cls=std::make_unique<d::mesh_spot_classifier>();
    const frame f{};
    const d::seam_vec origin{16.05f,0.f,-144.f};   // standing in front of the wall
    // Floor in front (big triangles): never a strip.
    const auto with_floor=[&](std::vector<d::seam_triangle> t) {
        t.push_back({{d::seam_vec{0.f,-200.f,-216.f},{400.f,-200.f,-216.f},{400.f,200.f,-216.f}},0});
        return t;
    };

    // 1. Recessed w=0.05 + welded strip: one step along the whole wall,
    //    pixel + ground + climb (no step above: no chain).
    {
        const auto t=with_floor(step(f,.05f,true,true));
        const auto& l=cls->run(t,origin);
        assert(l.count==1);
        const auto& s=l.items[0];
        assert(s.kind==d::mesh_spot_kind::recessed_step);
        assert(near(s.w,.05f,1.e-4f) && near(s.z,-144.f,1.e-4f));
        assert(near(s.normal.x,1.f,1.e-5f) && near(s.normal.y,0.f,1.e-5f));
        assert(near(s.length,192.f,1.e-2f));
        assert(s.strip && s.welded);
        assert(s.caps==(d::mesh_cap_pixel|d::mesh_cap_ground|d::mesh_cap_climb));
        assert(near(s.distance,16.05f,1.e-3f));
        assert(s.next<0 && d::mesh_chain_length(l,0)==1);
        assert(l.recessed>0 && l.flipped==0);
        std::printf("1 step w=%.5f len=%.1f caps=%u pairs=%d\n",s.w,s.length,s.caps,l.pairs);
    }
    // 2. w=0.02 without a strip, open seam: a step, but below every bar.
    {
        const auto& l=cls->run(step(f,.02f,false,false),origin);
        const auto* s=find(l,d::mesh_spot_kind::recessed_step);
        assert(s && near(s->w,.02f,1.e-4f) && !s->strip && !s->welded && s->caps==0);
    }
    // 3. Thresholds: 0.0005 welded strip = pixel only; 0.033 no strip = ground;
    //    0.035 = ground + climb; 0.0003 = coplanar seam (nothing).
    {
        auto s=find(cls->run(step(f,.0005f,true,true),origin),d::mesh_spot_kind::recessed_step);
        assert(s && s->caps==d::mesh_cap_pixel);
        s=find(cls->run(step(f,.033f,false,true),origin),d::mesh_spot_kind::recessed_step);
        assert(s && s->caps==d::mesh_cap_ground);
        s=find(cls->run(step(f,.035f,false,true),origin),d::mesh_spot_kind::recessed_step);
        assert(s && s->caps==(d::mesh_cap_ground|d::mesh_cap_climb));
        const auto& l=cls->run(step(f,.0003f,false,true),origin);
        assert(l.count==0 && l.coplanar>0);
    }
    // 4. Flat walls (welded / open seam): nothing.
    {
        std::vector<d::seam_triangle> t;
        grid(t,f,0.f,-96.f,96.f,{-216.f,-192.f,-168.f,-144.f,-120.f,-96.f},false,false);
        auto l=cls->run(t,origin);
        assert(l.count==0 && l.coplanar>0);
        t.clear();
        grid(t,f,0.f,-96.f,96.f,{-216.f,-192.f,-168.f,-144.f},true,false);
        grid(t,f,0.f,-96.f,96.f,{-144.f,-120.f,-96.f},false,true);
        l=cls->run(t,origin);
        assert(l.count==0);
    }
    // 5. Folds: lower face tilted out by eps going down (concave) = ground at
    //    >= 0.07 deg; 0.05 logged without the cap; convex (-0.1) nothing.
    {
        const auto fold=[&](float eps_deg) {
            std::vector<d::seam_triangle> t;
            const float te=std::tan(eps_deg*std::numbers::pi_v<float>/180.f);
            grid(t,f,0.f,-96.f,96.f,{-216.f,-192.f,-168.f,-144.f},false,false,[&](float z) { return (-144.f-z)*te; });
            grid(t,f,0.f,-96.f,96.f,{-144.f,-120.f,-96.f,-72.f},false,false);
            return t;
        };
        auto s=find(cls->run(fold(.1f),origin),d::mesh_spot_kind::concave_crease);
        assert(s && near(s->crease_deg,.1f,.01f) && s->caps==d::mesh_cap_ground && near(s->z,-144.f,1.e-3f));
        std::printf("5 crease deg=%.4f\n",s->crease_deg);
        s=find(cls->run(fold(.05f),origin),d::mesh_spot_kind::concave_crease);
        assert(s && s->caps==0);
        const auto& l=cls->run(fold(-.1f),origin);
        assert(count(l,d::mesh_spot_kind::concave_crease)==0);
    }
    // 6. Advanced step / overhang (w < 0): never ground, no spot.
    {
        const auto& l=cls->run(step(f,-.5f,true,true),origin);
        assert(count(l,d::mesh_spot_kind::recessed_step)==0 && l.overhangs>0);
    }
    // 7. Climb chain: 4 steps w=0.05 every Hs. 48 -> chain of 4 without duck,
    //    60 -> duck, 70 -> no chain.
    {
        const auto stair=[&](float w,float hs) {
            std::vector<d::seam_triangle> t;
            for(int k=0;k<5;++k) {
                const float face=-w*static_cast<float>(k);
                const float z0=k==0 ? -216.f : -144.f+static_cast<float>(k-1)*hs,z1=-144.f+static_cast<float>(k)*hs;
                grid(t,f,face,-96.f,96.f,{z0,(z0+z1)*.5f,z1},false,false);
            }
            return t;
        };
        auto& l=cls->run(stair(.05f,48.f),origin);
        assert(count(l,d::mesh_spot_kind::recessed_step)==4);
        int bottom=-1;
        for(int i=0;i<l.count;++i) if(near(l.items[i].z,-144.f,1.e-3f)) bottom=i;
        assert(bottom>=0 && d::mesh_chain_length(l,bottom)==4 && !l.items[bottom].next_duck);
        std::printf("7 chain=%d\n",d::mesh_chain_length(l,bottom));
        auto& l60=cls->run(stair(.05f,60.f),origin);
        bottom=-1;
        for(int i=0;i<l60.count;++i) if(near(l60.items[i].z,-144.f,1.e-3f)) bottom=i;
        assert(bottom>=0 && d::mesh_chain_length(l60,bottom)==4 && l60.items[bottom].next_duck);
        auto& l70=cls->run(stair(.05f,70.f),origin);
        for(int i=0;i<l70.count;++i) assert(l70.items[i].next<0);
        // w=0.03 steps: under the climb bar, no chain.
        auto& l3=cls->run(stair(.03f,48.f),origin);
        for(int i=0;i<l3.count;++i) assert(!(l3.items[i].caps & d::mesh_cap_climb) && l3.items[i].next<0);
    }
    // 8. Thin strip with only the upper face read (lower face in another shape).
    {
        std::vector<d::seam_triangle> t;
        grid(t,f,-.25f,-96.f,96.f,{-144.f,-120.f,-96.f},false,false);
        strip(t,f,-.25f,0.f,-96.f,96.f,-144.f);
        const auto& l=cls->run(t,origin);
        const auto* s=find(l,d::mesh_spot_kind::thin_strip);
        assert(s && near(s->w,.25f,1.e-4f) && s->strip && s->welded && near(s->normal.x,1.f,1.e-5f));
        assert(s->caps==(d::mesh_cap_pixel|d::mesh_cap_ground|d::mesh_cap_climb));
        assert(near(s->a.x,0.f,1.e-3f) && near(s->z,-144.f,1.e-4f));
    }
    // 9. Precision: map-scale coordinates, wall rotated 30 deg, w=0.001
    //    welded strip; and the reversed winding gives the same spot.
    for(const bool flip:{false,true}) {
        frame g{};
        g.n={std::cos(.5236f),std::sin(.5236f),0.f};
        g.ox=-2310.37f;g.oy=1874.6f;g.flip=flip;
        const auto t=step(g,.001f,true,true,312.03125f,-1500.f,-1200.f);
        const d::seam_vec o{g.ox+g.n.x*16.05f-g.n.y*(-1350.f),g.oy+g.n.y*16.05f+g.n.x*(-1350.f),312.03125f};
        const auto& l=cls->run(t,o);
        const auto* s=find(l,d::mesh_spot_kind::recessed_step);
        assert(s);
        assert(near(s->w,.001f,1.5e-4f));
        assert(s->normal.x*g.n.x+s->normal.y*g.n.y>.9999f);
        assert(s->strip && s->caps==d::mesh_cap_pixel);
        assert(near(s->length,300.f,.05f) && near(s->distance,16.05f,.01f));
        assert(flip ? l.flipped>0 : l.flipped==0);
        std::printf("9 flip=%d w=%.6f len=%.2f\n",flip?1:0,s->w,s->length);
    }
    std::printf("mesh_spots_test: ok\n");
    return 0;
}
