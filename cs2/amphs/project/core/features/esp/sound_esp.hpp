#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>
#include <array>
#include <unordered_map>
#include <external/xdraw/xdraw.hpp>
#include "world_geometry.hpp"
#include "ground_fx.hpp"

namespace features::esp::sound_detail {
    using clock = std::chrono::steady_clock;
    struct point { float x{}, y{}, z{}; };
    inline bool finite(point p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
    constexpr float lifetime = 1.25f; // default "duration" of the sound esp
    constexpr std::size_t capacity = 256;
    // step = footstep (native/event/movement estimate); jump/land = FL_ONGROUND
    // transitions from jump_tracker (ex "jump / land effects").
    enum class kind : std::uint8_t { step, jump, land };
    struct mark {
        std::uintptr_t source{}; // identity only; never dereferenced by the renderer
        point origin{}, normal{0,0,1};
        clock::time_point born{};
        bool estimated{};
        kind type{kind::step};
        float scale{1.0f};  // radius multiplier (landings grow with fall speed)
        float speed{};      // horizontal speed at emission (color by speed)
        float seed{};       // fixed particle layout per mark (styled render)
    };
    inline float duration(float value) { return std::isfinite(value)?std::clamp(value,0.2f,4.0f):lifetime; }
    inline mark ground_mark(mark m, point hit, point normal, float fraction, bool solid) {
        if(!solid && std::isfinite(fraction) && fraction>=0 && fraction<1 && finite(hit) && finite(normal) && normal.z>=.25f) {
            m.origin={hit.x+normal.x,hit.y+normal.y,hit.z+normal.z};m.normal=normal;
        } else { m.origin.z+=1.0f;m.normal={0,0,1}; }
        return m;
    }
    inline float age(const mark& m, clock::time_point now) { return std::chrono::duration<float>(now-m.born).count(); }
    inline float opacity(const mark& m, clock::time_point now, float life=lifetime) {
        return std::clamp(1.0f-age(m,now)/life,0.0f,1.0f);
    }
    // Compatibility fallback for maps/bots with no footstep events. These are
    // movement estimates, not evidence that the sound engine emitted audio.
    class motion_steps {
    public:
        struct state { point origin{}; clock::time_point sampled{},pulse{},heard{},moved{}; float distance{}; bool emitted{}; };
        std::unordered_map<std::uintptr_t,state> entries;
        void clear() {entries.clear();observer=0;team=0;}
        void sync(std::uintptr_t view,int view_team) {
            if(view!=observer || view_team!=team) {clear();observer=view;team=view_team;}
        }
        void prune(clock::time_point now) {
            std::erase_if(entries,[&](const auto& e){return now-e.second.sampled>std::chrono::seconds(1);});
        }
        void heard(std::uintptr_t source,clock::time_point now) {
            if(auto it=entries.find(source);it!=entries.end()) {it->second.heard=now;it->second.distance=0;}
        }
        bool sample(std::uintptr_t source,point position,bool grounded,bool silent,clock::time_point now) {
            if(!source || !finite(position)) {entries.erase(source);return false;}
            auto it=entries.find(source);
            if(it==entries.end()) {
                if(entries.size()>=64) return false;
                entries.emplace(source,state{position,now,{},{},now});return false;
            }
            auto& s=it->second;
            const float dt=std::chrono::duration<float>(now-s.sampled).count();
            const float distance=std::hypot(position.x-s.origin.x,position.y-s.origin.y);
            const float dz=std::abs(position.z-s.origin.z);
            s.origin=position;s.sampled=now;
            if(!grounded || silent || dt<=0 || dt>.25f || distance>96 || dz>32) {s.distance=0;s.emitted=false;return false;}
            if(distance<.05f) {if(now-s.moved>std::chrono::milliseconds(150)) s.distance=0;return false;}
            s.moved=now;
            if(distance/dt<70) {s.distance=0;return false;}
            if(now-s.heard<std::chrono::milliseconds(350)) {s.distance=0;return false;}
            s.distance+=distance;
            if(s.distance<(s.emitted?55.0f:16.0f) || (s.emitted && now-s.pulse<std::chrono::milliseconds(180))) return false;
            s.distance=0;s.pulse=now;s.emitted=true;return true;
        }
    private:
        std::uintptr_t observer{};int team{};
    };
    class history {
    public:
        void clear() { marks.clear(); observer=0; team=0; }
        void sync(std::uintptr_t view, int view_team) {
            if(view!=observer || view_team!=team) { clear(); observer=view; team=view_team; }
        }
        void erase(std::uintptr_t source) { std::erase_if(marks,[&](const mark& m){return m.source==source;}); }
        void prune(clock::time_point now, bool trail, float life=lifetime) {
            std::erase_if(marks,[&](const mark& m){const float t=age(m,now);return t<0 || t>=life;});
            if(!trail) {
                for(std::size_t i=0;i<marks.size();) {
                    const auto duplicate=std::find_if(marks.begin()+i+1,marks.end(),[&](const mark& m){return m.source==marks[i].source;});
                    if(duplicate!=marks.end()) marks.erase(marks.begin()+i); else ++i;
                }
            }
        }
        void push(mark m, bool trail, float life=lifetime) {
            if(!m.source || !finite(m.origin) || !finite(m.normal)) return;
            prune(m.born,trail,life);
            // Suppress duplicate event dispatch without suppressing normal footsteps.
            // Jump/land are never swallowed: a landing also fires a footstep in
            // the same tick and the bigger landing mark must win.
            if(m.type==kind::step) for(auto it=marks.rbegin();it!=marks.rend();++it) {
                if(it->source!=m.source) continue;
                if(age(*it,m.born)<0.05f) return;
                break;
            }
            if(!trail) erase(m.source);
            if(marks.size()>=capacity) marks.erase(marks.begin());
            marks.push_back(m);
        }
        std::vector<mark> marks{};
    private:
        std::uintptr_t observer{};
        int team{};
    };
    inline float radius(float value) { return std::isfinite(value)?std::clamp(value,4.0f,100.0f):24.0f; }
    inline point ring_point(const mark& m, float r, float phase) {
        auto n=m.normal;
        const float length=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
        if(!finite(n) || length<0.001f || n.z<0.25f) n={0,0,1};
        else {n.x/=length;n.y/=length;n.z/=length;}
        const float tangent_length=std::hypot(n.x,n.z);
        const point u{n.z/tangent_length,0,-n.x/tangent_length};
        const point v{n.y*u.z,n.z*u.x-n.x*u.z,-n.y*u.x};
        const float a=std::cos(phase)*r,b=std::sin(phase)*r;
        return {m.origin.x+u.x*a+v.x*b,m.origin.y+u.y*a+v.y*b,m.origin.z+u.z*a+v.z*b};
    }
    template<class Matrix>
    void draw_ring(xdraw::draw_list& list, xdraw::draw_list* glow, const mark& m,
        const Matrix& matrix, int width, int height, float size, xdraw::color color, clock::time_point now, float life=lifetime) {
        if(width<=0 || height<=0 || !finite(m.origin)) return;
        color.a=static_cast<std::uint8_t>(color.a*opacity(m,now,life));
        if(!color.a) return;
        const float r=radius(size)*(std::isfinite(m.scale)?std::clamp(m.scale,0.25f,4.0f):1.0f);
        const auto project=[&](point p) -> world_geometry::clip_point {
            return {matrix[0][0]*p.x+matrix[0][1]*p.y+matrix[0][2]*p.z+matrix[0][3],
                matrix[1][0]*p.x+matrix[1][1]*p.y+matrix[1][2]*p.z+matrix[1][3],
                matrix[3][0]*p.x+matrix[3][1]*p.y+matrix[3][2]*p.z+matrix[3][3]};
        };
        constexpr int segments=64;
        auto previous=project(ring_point(m,r,0));
        for(int i=1;i<=segments;++i) {
            auto current=project(ring_point(m,r,6.28318530718f*i/segments));
            auto a=previous,b=current; previous=current;
            if(!world_geometry::finite(a) || !world_geometry::finite(b) || (a.w<0.1f && b.w<0.1f)) continue;
            if(a.w<0.1f) a=world_geometry::mix(a,b,(0.1f-a.w)/(b.w-a.w));
            if(b.w<0.1f) b=world_geometry::mix(b,a,(0.1f-b.w)/(a.w-b.w));
            const std::array<float,4> points{width*.5f*(1+a.x/a.w),height*.5f*(1-a.y/a.w),
                width*.5f*(1+b.x/b.w),height*.5f*(1-b.y/b.w)};
            if(glow) glow->polyline(points,color,false,3.5f);
            list.polyline(points,color,false,1.6f);
        }
    }
    // Render of one mark in the configured sound esp style: 0 = classic thin
    // ring (draw_ring), 1.. = animated ground_fx styles (shockwave, double ring,
    // dust, sparks). Same lifetime for both; styled ones animate over it.
    template<class Matrix>
    void draw_mark(xdraw::draw_list& list, xdraw::draw_list* glow, const mark& m, const Matrix& matrix, int width, int height,
        int style, float size, xdraw::color color, clock::time_point now, float life=lifetime) {
        if(style<=0) { draw_ring(list,glow,m,matrix,width,height,size,color,now,life); return; }
        if(width<=0 || height<=0 || !finite(m.origin) || life<=0) return;
        const float t=age(m,now)/life;
        if(!(t>=0 && t<1)) return;
        const float r=radius(size)*(std::isfinite(m.scale)?std::clamp(m.scale,0.25f,4.0f):1.0f);
        ground_fx::draw(list,glow,0.6f,matrix,static_cast<float>(width),static_cast<float>(height),style-1,
            {m.origin.x,m.origin.y,m.origin.z},{m.normal.x,m.normal.y,m.normal.z},r,t,m.seed,color,color.a/255.0f);
    }

    // Jump / land detection (ex "jump / land effects", now a sound esp event
    // source). Pure logic over values the game thread already sampled: per pawn
    // FL_ONGROUND transitions + the biggest fall speed seen in the air.
    struct jump_event { kind type{kind::land}; point at{}; float scale{1.0f}; float speed{}; };
    class jump_tracker {
    public:
        // Thresholds (units/s). A CS2 jump leaves with ~+300 vz; stepping off
        // stairs/ramps stays under ~100, so 100 separates "jumped" from "fell
        // off a ledge". A minimum fall of 140 filters stair/step noise (dropping
        // a 32u ledge already gives ~226).
        static constexpr float jump_vz=100.0f, min_fall=140.0f, max_fall=3500.0f, debounce=0.1f;
        static constexpr std::size_t max_walkers=64;
        struct walker {
            point at{};
            float vz{}, fall{};
            clock::time_point sampled{}, last_jump{}, last_land{}, left_at{};
            point left{};
            bool grounded{}, pending_jump{}, primed{}, seen{};
        };
        std::unordered_map<std::uintptr_t,walker> walkers;
        void clear() {walkers.clear();}
        void begin() {for(auto& e:walkers) e.second.seen=false;}
        // Whoever was not sampled since begin() (died, filtered, left) loses state.
        void end() {std::erase_if(walkers,[](const auto& e){return !e.second.seen;});}
        // tap bhop (~300) = 1.4x, ~550 fall = 1.9x, high drops up to 2.5x the radius
        static float land_scale(float fall) {return 0.9f+std::clamp(0.5f+(fall-300.0f)/500.0f,0.5f,1.6f);}
        // velocity = nullptr when unavailable (falls back to position deltas).
        // Returns how many events were written to out (0..2).
        int sample(std::uintptr_t pawn, point pos, bool ground, const point* velocity, clock::time_point now, std::array<jump_event,2>& out) {
            if(!pawn || !finite(pos)) return 0;
            const bool has_velocity=velocity && finite(*velocity) && std::fabs(velocity->x)<1e5f && std::fabs(velocity->y)<1e5f && std::fabs(velocity->z)<1e5f;
            auto it=walkers.find(pawn);
            if(it==walkers.end()) {
                if(walkers.size()>=max_walkers) return 0;
                it=walkers.emplace(pawn,walker{}).first;
            }
            auto& w=it->second;
            w.seen=true;
            const auto seconds=[](clock::duration d){return std::chrono::duration<float>(d).count();};
            const auto anchor=[&] {
                w.at=pos;w.vz=has_velocity?velocity->z:0.0f;w.fall=0;w.grounded=ground;
                w.pending_jump=false;w.sampled=now;w.primed=true;
            };
            if(!w.primed) {anchor();return 0;}
            const float dt=seconds(now-w.sampled);
            const float dxy=std::hypot(pos.x-w.at.x,pos.y-w.at.y);
            const float dz=pos.z-w.at.z;
            // teleport/respawn/long pause: re-anchor only, no event
            if(dt>0.5f || dxy>200.0f || std::fabs(dz)>96.0f) {anchor();return 0;}

            const float delta_vz=dt>0.0005f?dz/dt:0.0f;
            const float vz=has_velocity?velocity->z:delta_vz;
            float hspeed=has_velocity?std::hypot(velocity->x,velocity->y):0.0f;
            if(hspeed<0.5f && dt>0.0005f) hspeed=dxy/dt;
            hspeed=std::clamp(std::isfinite(hspeed)?hspeed:0.0f,0.0f,3500.0f);

            if(!ground) {
                const float falling=std::max(-vz,-delta_vz);
                if(std::isfinite(falling)) w.fall=std::clamp(std::max(w.fall,falling),0.0f,max_fall);
            }
            int count=0;
            const auto fire_land=[&](point at,float fall) {
                if(fall<min_fall || seconds(now-w.last_land)<debounce || count>=2) return;
                w.last_land=now;
                out[count++]={kind::land,at,land_scale(fall),hspeed};
            };
            const auto fire_jump=[&](point at) {
                if(seconds(now-w.last_jump)<debounce || count>=2) return;
                w.last_jump=now;
                out[count++]={kind::jump,at,1.25f,hspeed};
            };
            if(w.grounded && !ground) {
                // left the ground: a jump if vz confirms it (now or within ~120 ms)
                w.pending_jump=true;w.left_at=now;w.left=w.at;w.fall=0;
            } else if(!w.grounded && ground) {
                fire_land(pos,w.fall);
                w.fall=0;w.pending_jump=false;
            } else if(!w.grounded && !ground && has_velocity && dt<0.1f) {
                // Bhop whose ground tick fell between two samples: vz flipped
                // from falling to rising without FL_ONGROUND ever being seen.
                if(w.vz<-jump_vz && vz>150.0f && vz-w.vz>250.0f) {
                    fire_land(w.at,std::max(w.fall,-w.vz));
                    w.fall=0;w.pending_jump=true;w.left_at=now;w.left=w.at;
                }
            }
            if(w.pending_jump && !ground) {
                if(vz>jump_vz) {fire_jump(w.left);w.pending_jump=false;}
                else if(seconds(now-w.left_at)>0.12f) w.pending_jump=false;
            }
            w.at=pos;w.vz=vz;w.grounded=ground;w.sampled=now;
            return count;
        }
    };
}
