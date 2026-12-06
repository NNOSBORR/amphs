#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace features::movement::detail {
    struct world_edge_segment { math::vector3 a{},b{},outward{}; };

    // Local surface contours, in world coordinates. Point traces avoid the
    // player's hull expanding every ledge by 16 units. Work is incremental;
    // no engine pointers or trace filters survive a command.
    class world_edge_scan {
        static constexpr int side=9, samples=side*side;
        static constexpr float spacing=32.f;
        struct surface {math::vector3 at{},normal{};bool known{},floor{};};
        struct crossing {
            int a{},b{},iterations{};
            math::vector3 inside{},outside{},point{},outward{};
            surface plane{};
            bool started{},valid{};
        };
        struct triangle {int a{},b{},c{};};
        std::array<surface,samples> heights{};
        std::vector<crossing> crossings;
        std::vector<triangle> triangles;
        std::vector<world_edge_segment> pending,visible;
        math::vector3 center{},eye{};
        int sample_cursor{},edge_cursor{},visibility_cursor{},stage{};
        std::uintptr_t identity{};
        std::intptr_t last_command{};
        bool initialized{};

        static float dot(math::vector3 a,math::vector3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
        static math::vector3 sub(math::vector3 a,math::vector3 b) {return a+b*(-1.f);}
        static bool finite(math::vector3 v) {return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
        static float plane_z(const surface& s,math::vector3 p) {
            return s.at.z-(s.normal.x*(p.x-s.at.x)+s.normal.y*(p.y-s.at.y))/s.normal.z;
        }
        template<class Trace> surface sample(math::vector3 xy,Trace& trace) const {
            const math::vector3 from{xy.x,xy.y,center.z+128.f},to{xy.x,xy.y,center.z-512.f};
            const auto hit=trace(from,to);
            surface out{};out.at=xy;
            if(hit.all_solid || !std::isfinite(hit.fraction) || hit.fraction<0 || hit.fraction>1) return out;
            out.known=true;
            if(hit.fraction==1.f) return out;
            if(!finite(hit.normal) || hit.normal.z<.7f) {out.known=false;return out;}
            out.floor=true;out.normal=hit.normal;out.at=from+sub(to,from)*hit.fraction;
            return out;
        }
        void start(math::vector3 origin) {
            center={std::floor(origin.x/spacing)*spacing,std::floor(origin.y/spacing)*spacing,origin.z};
            eye=origin+math::vector3{0,0,64};
            sample_cursor=edge_cursor=visibility_cursor=stage=0;
            heights={};crossings.clear();triangles.clear();pending.clear();visible.clear();
            std::array<int,side*(side-1)> horizontal{},vertical{};
            const auto add=[&](int a,int b) {crossings.push_back({a,b});return static_cast<int>(crossings.size()-1);};
            for(int y=0;y<side;++y) for(int x=0;x<side-1;++x)
                horizontal[y*(side-1)+x]=add(y*side+x,y*side+x+1);
            for(int y=0;y<side-1;++y) for(int x=0;x<side;++x)
                vertical[y*side+x]=add(y*side+x,(y+1)*side+x);
            for(int y=0;y<side-1;++y) for(int x=0;x<side-1;++x) {
                const int diagonal=add(y*side+x,(y+1)*side+x+1);
                triangles.push_back({horizontal[y*(side-1)+x],vertical[y*side+x+1],diagonal});
                triangles.push_back({vertical[y*side+x],horizontal[(y+1)*(side-1)+x],diagonal});
            }
            initialized=true;
        }
        void connect() {
            for(const auto& t:triangles) {
                const crossing* found[3]{};int n=0;
                for(int i:{t.a,t.b,t.c}) if(crossings[i].valid) found[n++]=&crossings[i];
                if(n!=2) continue;
                const auto& a=*found[0];const auto& b=*found[1];
                // Never bridge unrelated heights, ramps or a multi-level cell.
                if(dot(a.plane.normal,b.plane.normal)<.99f
                    || std::fabs(plane_z(a.plane,b.point)-b.point.z)>1.f) continue;
                if(dot(sub(a.point,b.point),sub(a.point,b.point))<.01f) continue;
                const auto push=[&](math::vector3 p,math::vector3 q,math::vector3 normal) {
                    pending.push_back({p+math::vector3{0,0,.25f},q+math::vector3{0,0,.25f},normal});
                };
                if(dot(a.outward,b.outward)>.99f) {push(a.point,b.point,a.outward);continue;}
                // At a box corner, intersect the two side planes instead of
                // drawing the grid triangle's diagonal across the platform.
                const float det=a.outward.x*b.outward.y-a.outward.y*b.outward.x;
                if(std::fabs(det)<.1f) continue;
                const float da=dot(a.outward,a.point),db=dot(b.outward,b.point);
                math::vector3 corner{(da*b.outward.y-db*a.outward.y)/det,
                    (a.outward.x*db-b.outward.x*da)/det,0};
                corner.z=plane_z(a.plane,corner);
                if(dot(sub(corner,a.point),sub(corner,a.point))>spacing*spacing*4.f
                    || dot(sub(corner,b.point),sub(corner,b.point))>spacing*spacing*4.f) continue;
                push(a.point,corner,a.outward);push(corner,b.point,b.outward);
            }
        }
    public:
        std::vector<world_edge_segment> segments;
        int last_traces{};
        void clear() {*this={};}
        template<class Trace>
        bool advance(std::uintptr_t pawn,std::intptr_t command,math::vector3 origin,Trace&& trace,int budget=32) {
            last_traces=0;
            if(!pawn || command<=0 || !finite(origin)) {clear();return false;}
            if(identity==pawn && command==last_command) return false;
            // Recentre on horizontal travel only: a fall must not wipe the edges
            // the next edgebug of a chain aims at (the grid spans +128..-512 in z).
            const auto moved=sub(origin,center);
            if(identity!=pawn || command!=last_command+1 || moved.x*moved.x+moved.y*moved.y>256.f*256.f
                || moved.z>128.f || moved.z<-384.f) clear();
            identity=pawn;last_command=command;
            if(!initialized) start(origin);
            budget=std::clamp(budget,0,64);
            while(last_traces<budget) {
                if(stage==0) {
                    const int x=sample_cursor%side,y=sample_cursor/side;
                    heights[sample_cursor]=sample(center+math::vector3{(x-side/2)*spacing,(y-side/2)*spacing,0},trace);
                    ++last_traces;
                    if(++sample_cursor==samples) stage=1;
                } else if(stage==1) {
                    if(edge_cursor==static_cast<int>(crossings.size())) {connect();stage=2;continue;}
                    auto& edge=crossings[edge_cursor];
                    if(!edge.started) {
                        edge.started=true;
                        auto high=heights[edge.a],low=heights[edge.b];
                        if(!high.known || !low.known || (!high.floor && !low.floor)) {++edge_cursor;continue;}
                        if(!high.floor || (low.floor && low.at.z>high.at.z)) std::swap(high,low);
                        // A smooth slope is not an exposed edge: compare to its
                        // own plane, not an absolute difference in Z.
                        if(low.floor && plane_z(high,low.at)-low.at.z<8.f) {++edge_cursor;continue;}
                        edge.plane=high;edge.inside=high.at;edge.outside=low.at;
                    }
                    if(edge.iterations==6) {
                        auto from=edge.outside,to=edge.inside;
                        const auto direction=sub(to,from);
                        const float length=std::hypot(direction.x,direction.y);
                        if(length<1e-6f) {++edge_cursor;continue;}
                        // The last supported sample may lie exactly on the
                        // side plane; extend slightly to obtain a real hit.
                        to=to+math::vector3{direction.x/length*.125f,direction.y/length*.125f,0};
                        from.z=plane_z(edge.plane,from)-.5f;
                        to.z=plane_z(edge.plane,to)-.5f;
                        const auto hit=trace(from,to);++last_traces;
                        if(!hit.all_solid && std::isfinite(hit.fraction) && hit.fraction>=0.f && hit.fraction<1.f
                            && finite(hit.normal) && std::fabs(hit.normal.z)<.1f
                            && std::hypot(hit.normal.x,hit.normal.y)>.9f) {
                            edge.point=from+sub(to,from)*hit.fraction;
                            edge.point.z=plane_z(edge.plane,edge.point);
                            edge.outward={hit.normal.x,hit.normal.y,0};edge.valid=true;
                        }
                        ++edge_cursor;continue;
                    }
                    const auto midpoint=(edge.inside+edge.outside)*.5f;
                    const auto hit=sample(midpoint,trace);++last_traces;
                    if(!hit.known) {++edge_cursor;continue;}
                    const float difference=hit.floor ? plane_z(edge.plane,hit.at)-hit.at.z : 512.f;
                    if(hit.floor && std::fabs(difference)<=1.f && dot(hit.normal,edge.plane.normal)>.99f) edge.inside=hit.at;
                    else if(!hit.floor || difference>=8.f) edge.outside=midpoint;
                    else {++edge_cursor;continue;}
                    ++edge.iterations;
                } else {
                    if(visibility_cursor==static_cast<int>(pending.size())) {
                        segments=std::move(visible);initialized=false;return true;
                    }
                    if(budget-last_traces<3) break;
                    const auto& segment=pending[visibility_cursor++];
                    bool seen=true;
                    for(const auto point:{segment.a,segment.b,(segment.a+segment.b)*.5f}) {
                        const auto hit=trace(eye,point+math::vector3{0,0,.5f});++last_traces;
                        seen &= !hit.all_solid && std::isfinite(hit.fraction) && hit.fraction>=.995f && hit.fraction<=1.f;
                    }
                    if(seen) visible.push_back(segment);
                }
            }
            return false;
        }
    };
}
