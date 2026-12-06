#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include "texture_seam.hpp"

// Mesh spots (2026-10-17): places of the collision mesh where the legs catch
// on a wall that looks flat to hull traces. Pure geometry over world-space
// triangles (the RnMesh read is mesh_spots.cpp / rn_mesh.hpp).
//
// Simulator (D:\ida_work\cs2_20261017\sim\REPORT.md §2, §6; lower face at the
// lip, upper face recessed by w into the wall, horizontal strip of width w at
// the lip height):
//   * recessed micro-step + WELDED strip: the pixel hold works from w=0.0005.
//   * recessed step, hull at -w < g <= 0 (w > 1/32 in practice): GROUND - you
//     walk along it and jump from it (strip or not).
//   * recessed steps w >= 0.035 stacked every <= 56 u (<= 64 with a duck at
//     the apex): jump with -2 u/s into the wall -> land on the next step.
//   * concave fold >= ~0.07 deg (the lower triangle's foot sticks out, n.z
//     0.001-0.03): ground while standing / slow (vt <= 50).
//   * overhang / advanced step (w < 0): never ground (ordinary lip).
//   * flat seams (welded or open): never ground.
namespace features::movement::detail {
    enum class mesh_spot_kind : std::uint8_t { recessed_step, thin_strip, concave_crease };

    inline constexpr std::uint8_t mesh_cap_pixel=1, mesh_cap_ground=2, mesh_cap_climb=4;

    // Classification bars (simulator) and tolerances.
    inline constexpr float mesh_pixel_min_w=.0005f;     // welded strip holds from here
    inline constexpr float mesh_ground_min_w=1.f/32.f;  // practical floor (-w < g <= 0)
    inline constexpr float mesh_climb_min_w=.035f;      // w <= 0.03 never climbed
    inline constexpr float mesh_climb_step=56.f;        // per jump, plain
    inline constexpr float mesh_climb_step_duck=64.f;   // with a duck at the apex
    inline constexpr float mesh_crease_ground_deg=.07f; // concave fold that stands
    inline constexpr float mesh_crease_report_deg=.03f; // logged below the bar
    inline constexpr float mesh_crease_max_deg=10.f;    // more is a real ledge/ramp
    inline constexpr float mesh_min_w=.0004f;           // smaller = coplanar seam
    inline constexpr float mesh_max_w=2.f;              // bigger = ordinary ledge
    inline constexpr float mesh_coplanar=.002f;         // |w| of a crease line
    inline constexpr float mesh_wall_max_nz=.08f;       // side faces (folds <= ~4.5 deg)
    inline constexpr float mesh_strip_min_nz=.98f;      // horizontal strip triangles
    inline constexpr float mesh_level_dz=.02f;          // |dz| of a level edge
    inline constexpr float mesh_pair_dz=.02f;           // lower top vs upper bottom
    inline constexpr float mesh_parallel=.999f;         // horizontal normals
    inline constexpr float mesh_min_edge=.5f;
    inline constexpr float mesh_min_overlap=.5f;
    inline constexpr float mesh_strip_max_w=2.f;
    inline constexpr float mesh_merge_gap=.5f;          // along the wall

    struct mesh_spot {
        mesh_spot_kind kind{};
        seam_vec a{}, b{};      // the lip (top edge of the lower face), world
        seam_vec normal{};      // horizontal unit, out of the wall
        float z{};              // lip height
        float w{};              // upper face recessed by w (0 for folds)
        float crease_deg{};     // concave fold (lower face tilted out)
        float length{};         // along the wall
        float distance{};       // 2D from the query origin to a-b
        float plane{};          // lower face offset along normal (dot2)
        bool strip{};           // horizontal strip triangle at the lip
        bool welded{};          // lip edge has a wing (strip/upper welded)
        std::uint8_t caps{};
        int next{-1};           // climb: the recessed step above (index)
        bool next_duck{};       // ... needs the apex duck (56 < dz <= 64)
    };

    inline constexpr int mesh_spot_capacity=32;
    struct mesh_spot_list {
        std::array<mesh_spot,mesh_spot_capacity> items{};
        int count{};
        // Counters for the log.
        // flipped = wall triangles whose winding normal pointed away from the
        // player (oriented toward him: the player is outside the wall).
        int triangles{}, walls{}, flipped{}, strips{}, edges_lower{}, edges_upper{}, pairs{}, recessed{}, thin{}, creases{}, overhangs{}, coplanar{}, dropped{};
        float min_w{}, max_w{};
    };

    [[nodiscard]] inline const char* mesh_spot_name(mesh_spot_kind k) {
        switch(k) {
            case mesh_spot_kind::recessed_step: return "step";
            case mesh_spot_kind::thin_strip: return "strip";
            default: return "crease";
        }
    }

    // Capabilities from the simulator bars (climb also needs a step above,
    // or the floor below within one jump: set by the chain pass / controller).
    [[nodiscard]] inline std::uint8_t mesh_spot_caps(const mesh_spot& s) {
        std::uint8_t c=0;
        if(s.kind==mesh_spot_kind::concave_crease) {
            if(s.crease_deg>=mesh_crease_ground_deg) c|=mesh_cap_ground;
            return c;
        }
        if(s.strip && s.welded && s.w>=mesh_pixel_min_w) c|=mesh_cap_pixel;
        if(s.w>mesh_ground_min_w) c|=mesh_cap_ground;
        if(s.w>=mesh_climb_min_w) c|=mesh_cap_climb;
        return c;
    }

    // Working storage lives in the object (thousands of edges): keep one
    // instance around instead of a stack frame per command.
    class mesh_spot_classifier {
    public:
        static constexpr int max_edges=2048, max_strips=256, max_raw=512;

        // tris: world-space triangles; origin: query point (feet).
        template<class Range>
        const mesh_spot_list& run(const Range& tris,seam_vec origin) {
            m_out=mesh_spot_list{};
            m_lower_count=m_upper_count=m_strip_count=m_raw_count=0;
            m_origin=origin;
            for(const seam_triangle& t:tris) add_triangle(t);
            sort_edges();
            pair_edges();
            attach_strips();
            merge_and_publish(origin);
            link_chains();
            return m_out;
        }
        [[nodiscard]] const mesh_spot_list& result() const { return m_out; }

    private:
        struct edge {
            float z{}, d{}, t0{}, t1{}, nz{};
            seam_vec n{};           // horizontal unit
            seam_vec p{}, q{};      // endpoints
            bool open{};
            // Point of the edge line at tangent coordinate a (frame t).
            [[nodiscard]] seam_vec at(seam_vec t,float a) const {
                const float pa=p.x*t.x+p.y*t.y,qa=q.x*t.x+q.y*t.y;
                const float f=std::fabs(qa-pa)>1.e-6f ? (a-pa)/(qa-pa) : 0.f;
                return {p.x+(q.x-p.x)*f,p.y+(q.y-p.y)*f,p.z+(q.z-p.z)*f};
            }
        };
        struct strip {
            float z{}, t0{}, t1{};
            seam_vec axis{};        // across (horizontal unit)
            std::array<seam_vec,3> v{};
            bool used{};
            // Extent across a line through o with normal n (offsets of the
            // vertices: a strip at a recessed lip spans [-w, 0]).
            void offsets(seam_vec o,seam_vec n,float& lo,float& hi) const {
                lo=1.e30f;hi=-1.e30f;
                for(const auto& x:v) {const float d=(x.x-o.x)*n.x+(x.y-o.y)*n.y;lo=std::min(lo,d);hi=std::max(hi,d);}
            }
        };
        std::array<edge,max_edges> m_lower{}, m_upper{};
        int m_lower_count{}, m_upper_count{};
        std::array<strip,max_strips> m_strips{};
        int m_strip_count{};
        std::array<mesh_spot,max_raw> m_raw{};
        int m_raw_count{};
        mesh_spot_list m_out{};
        seam_vec m_origin{};

        static bool finite(seam_vec v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
        static float dot2(seam_vec a,seam_vec b) { return a.x*b.x+a.y*b.y; }
        static seam_vec tangent(seam_vec n) { return {-n.y,n.x,0.f}; }

        void add_triangle(const seam_triangle& tri) {
            ++m_out.triangles;
            for(const auto& v:tri.v) if(!finite(v)) return;
            const auto& v=tri.v;
            const seam_vec e0{v[1].x-v[0].x,v[1].y-v[0].y,v[1].z-v[0].z},e1{v[2].x-v[0].x,v[2].y-v[0].y,v[2].z-v[0].z};
            seam_vec c{e0.y*e1.z-e0.z*e1.y,e0.z*e1.x-e0.x*e1.z,e0.x*e1.y-e0.y*e1.x};
            const float len=std::sqrt(c.x*c.x+c.y*c.y+c.z*c.z);
            if(!(len>1.e-7f)) return;
            c={c.x/len,c.y/len,c.z/len};
            if(std::fabs(c.z)<=mesh_wall_max_nz) {
                // Winding is not trusted: the face looks at the player.
                if((m_origin.x-v[0].x)*c.x+(m_origin.y-v[0].y)*c.y<0.f) {c={-c.x,-c.y,-c.z};++m_out.flipped;}
                add_wall(tri,c);
            }
            else if(c.z>=mesh_strip_min_nz) add_strip(tri);
        }
        void add_wall(const seam_triangle& tri,seam_vec nrm) {
            ++m_out.walls;
            const float flat=std::hypot(nrm.x,nrm.y);
            const seam_vec n{nrm.x/flat,nrm.y/flat,0.f};
            const seam_vec t=tangent(n);
            for(int e=0;e<3;++e) {
                const auto& p=tri.v[e];
                const auto& q=tri.v[(e+1)%3];
                const auto& r=tri.v[(e+2)%3];
                if(std::fabs(p.z-q.z)>mesh_level_dz) continue;
                if(std::hypot(q.x-p.x,q.y-p.y)<mesh_min_edge) continue;
                const float z=(p.z+q.z)*.5f;
                edge ed{};
                ed.z=z;ed.n=n;ed.nz=nrm.z;
                ed.d=(dot2(p,n)+dot2(q,n))*.5f;
                ed.p=p;ed.q=q;
                const float a=dot2(p,t),b=dot2(q,t);
                ed.t0=std::min(a,b);ed.t1=std::max(a,b);
                ed.open=(tri.open>>e & 1u)!=0;
                if(r.z<z-.25f) {
                    if(m_lower_count<max_edges) m_lower[m_lower_count++]=ed; else ++m_out.dropped;
                } else if(r.z>z+.25f) {
                    if(m_upper_count<max_edges) m_upper[m_upper_count++]=ed; else ++m_out.dropped;
                }
            }
        }
        void add_strip(const seam_triangle& tri) {
            // Across axis = perpendicular to the longest edge; width = extent
            // across (a strip quad's halves are ~w wide, the floor is not).
            int longest=0;float best=-1.f;
            for(int e=0;e<3;++e) {
                const auto& p=tri.v[e];
                const auto& q=tri.v[(e+1)%3];
                const float l=std::hypot(q.x-p.x,q.y-p.y);
                if(l>best) {best=l;longest=e;}
            }
            if(!(best>=1.f)) return;
            const auto& p=tri.v[longest];
            const auto& q=tri.v[(longest+1)%3];
            const seam_vec along{(q.x-p.x)/best,(q.y-p.y)/best,0.f};
            const seam_vec axis{along.y,-along.x,0.f};
            strip s{};
            s.axis=axis;s.v=tri.v;
            s.t0=1.e30f;s.t1=-1.e30f;
            float z=0.f;
            for(const auto& v:tri.v) {
                const float a=dot2(v,along);
                s.t0=std::min(s.t0,a);s.t1=std::max(s.t1,a);
                z+=v.z;
            }
            float c0{},c1{};
            s.offsets(p,axis,c0,c1);
            if(c1-c0>mesh_strip_max_w) return;
            s.z=z/3.f;
            ++m_out.strips;
            if(m_strip_count<max_strips) m_strips[m_strip_count++]=s; else ++m_out.dropped;
        }
        void sort_edges() {
            const auto by_z=[](const edge& a,const edge& b) { return a.z<b.z; };
            std::sort(m_lower.begin(),m_lower.begin()+m_lower_count,by_z);
            std::sort(m_upper.begin(),m_upper.begin()+m_upper_count,by_z);
            m_out.edges_lower=m_lower_count;m_out.edges_upper=m_upper_count;
        }
        void push_raw(const mesh_spot& s) {
            if(m_raw_count<max_raw) m_raw[m_raw_count++]=s; else ++m_out.dropped;
        }
        // The top edge of a lower face against the bottom edges of the upper
        // faces at the same height.
        void pair_edges() {
            int first=0;
            for(int i=0;i<m_lower_count;++i) {
                const auto& lo=m_lower[i];
                while(first<m_upper_count && m_upper[first].z<lo.z-mesh_pair_dz) ++first;
                const seam_vec t=tangent(lo.n);
                for(int j=first;j<m_upper_count && m_upper[j].z<=lo.z+mesh_pair_dz;++j) {
                    const auto& up=m_upper[j];
                    if(dot2(lo.n,up.n)<mesh_parallel) continue;
                    // Upper edge in the lower face frame (same tangent sign).
                    const seam_vec ut=tangent(up.n);
                    const float sgn=dot2(t,ut)>=0.f ? 1.f : -1.f;
                    const float u0=std::min(up.t0*sgn,up.t1*sgn),u1=std::max(up.t0*sgn,up.t1*sgn);
                    const float a0=std::max(lo.t0,u0),a1=std::min(lo.t1,u1);
                    if(a1-a0<mesh_min_overlap) continue;
                    ++m_out.pairs;
                    // Recess measured at the overlap midpoint, point to point
                    // (plane offsets of near-parallel normals differ by ~|p|*(1-cos)).
                    const float mid=(a0+a1)*.5f;
                    const auto lp=lo.at(t,mid),upt=up.at(t,mid);
                    const float w=(lp.x-upt.x)*lo.n.x+(lp.y-upt.y)*lo.n.y;
                    mesh_spot s{};
                    s.normal=lo.n;s.z=lo.z;
                    s.a=lo.at(t,a0);s.b=lo.at(t,a1);
                    s.a.z=s.b.z=lo.z;
                    s.plane=dot2(s.a,lo.n);
                    s.welded=!lo.open;
                    if(w>=mesh_min_w && w<=mesh_max_w) {
                        s.kind=mesh_spot_kind::recessed_step;s.w=w;
                        ++m_out.recessed;
                        push_raw(s);
                    } else if(std::fabs(w)<=mesh_coplanar) {
                        const float deg=(std::asin(std::clamp(lo.nz,-1.f,1.f))-std::asin(std::clamp(up.nz,-1.f,1.f)))*(180.f/std::numbers::pi_v<float>);
                        if(deg>=mesh_crease_report_deg && deg<=mesh_crease_max_deg) {
                            s.kind=mesh_spot_kind::concave_crease;s.crease_deg=deg;
                            ++m_out.creases;
                            push_raw(s);
                        } else ++m_out.coplanar;
                    } else if(w<0.f) ++m_out.overhangs;
                }
            }
        }
        // Strips at a recessed lip (strip = true), or a thin strip with only
        // its upper face found (the lower face in a shape we did not read).
        void attach_strips() {
            for(int k=0;k<m_strip_count;++k) {
                auto& s=m_strips[k];
                for(int i=0;i<m_raw_count;++i) {
                    auto& r=m_raw[i];
                    if(r.kind!=mesh_spot_kind::recessed_step || std::fabs(r.z-s.z)>mesh_pair_dz) continue;
                    if(std::fabs(dot2(r.normal,s.axis))<mesh_parallel) continue;
                    // Strip across the lip line: [-w, 0].
                    float c0{},c1{};
                    s.offsets(r.a,r.normal,c0,c1);
                    if(std::fabs(c1)>.01f || std::fabs(c0+r.w)>.01f) continue;
                    const seam_vec t=tangent(r.normal);
                    const seam_vec along{-s.axis.y,s.axis.x,0.f};
                    const float sg=dot2(t,along)>=0.f ? 1.f : -1.f;
                    const float s0=std::min(s.t0*sg,s.t1*sg),s1=std::max(s.t0*sg,s.t1*sg);
                    const float r0=std::min(dot2(r.a,t),dot2(r.b,t)),r1=std::max(dot2(r.a,t),dot2(r.b,t));
                    if(std::min(s1,r1)-std::max(s0,r0)<=0.f) continue;
                    r.strip=true;s.used=true;
                }
                if(s.used) continue;
                // Upper face only: its bottom edge on the inner side of the strip.
                for(int j=0;j<m_upper_count;++j) {
                    const auto& up=m_upper[j];
                    if(std::fabs(up.z-s.z)>mesh_pair_dz) continue;
                    if(std::fabs(dot2(up.n,s.axis))<mesh_parallel) continue;
                    // Strip in front of the upper face: [0, w] from its plane.
                    float c0{},c1{};
                    s.offsets(up.p,up.n,c0,c1);
                    if(std::fabs(c0)>.01f) continue;
                    const float w=c1-c0;
                    if(w<mesh_min_w || w>mesh_strip_max_w) continue;
                    const seam_vec t=tangent(up.n);
                    const seam_vec along{-s.axis.y,s.axis.x,0.f};
                    const float sg=dot2(t,along)>=0.f ? 1.f : -1.f;
                    const float a0=std::max(up.t0,std::min(s.t0*sg,s.t1*sg)),a1=std::min(up.t1,std::max(s.t0*sg,s.t1*sg));
                    if(a1-a0<mesh_min_overlap) continue;
                    mesh_spot r{};
                    const float lip=dot2(up.p,up.n)+c1;
                    r.kind=mesh_spot_kind::thin_strip;r.normal=up.n;r.z=s.z;r.w=w;r.plane=lip;r.strip=true;
                    // Welded strip: the upper face's bottom edge has a wing.
                    r.welded=!up.open;
                    r.a={up.n.x*lip+t.x*a0,up.n.y*lip+t.y*a0,s.z};
                    r.b={up.n.x*lip+t.x*a1,up.n.y*lip+t.y*a1,s.z};
                    ++m_out.thin;
                    push_raw(r);
                    s.used=true;
                    break;
                }
            }
        }
        // Same kind / height / plane / w, touching along the wall: one spot.
        void merge_and_publish(seam_vec origin) {
            std::array<bool,max_raw> gone{};
            std::array<mesh_spot,max_raw> merged{};
            int merged_count=0;
            for(int i=0;i<m_raw_count;++i) {
                if(gone[i]) continue;
                mesh_spot s=m_raw[i];
                const seam_vec t=tangent(s.normal);
                float a0=std::min(dot2(s.a,t),dot2(s.b,t)),a1=std::max(dot2(s.a,t),dot2(s.b,t));
                bool grew=true;
                while(grew) {
                    grew=false;
                    for(int j=i+1;j<m_raw_count;++j) {
                        if(gone[j]) continue;
                        const auto& o=m_raw[j];
                        if(o.kind!=s.kind || std::fabs(o.z-s.z)>mesh_pair_dz || dot2(o.normal,s.normal)<mesh_parallel
                            || std::fabs((o.a.x-s.a.x)*s.normal.x+(o.a.y-s.a.y)*s.normal.y)>.01f
                            || std::fabs(o.w-s.w)>std::max(.002f,s.w*.1f)) continue;
                        const float b0=std::min(dot2(o.a,t),dot2(o.b,t)),b1=std::max(dot2(o.a,t),dot2(o.b,t));
                        if(b0>a1+mesh_merge_gap || b1<a0-mesh_merge_gap) continue;
                        a0=std::min(a0,b0);a1=std::max(a1,b1);
                        s.strip=s.strip || o.strip;
                        s.welded=s.welded && o.welded;
                        s.crease_deg=std::min(s.crease_deg,o.crease_deg);
                        gone[j]=true;grew=true;
                    }
                }
                s.a={s.normal.x*s.plane+t.x*a0,s.normal.y*s.plane+t.y*a0,s.z};
                s.b={s.normal.x*s.plane+t.x*a1,s.normal.y*s.plane+t.y*a1,s.z};
                s.length=a1-a0;
                // 2D distance from the origin to the lip segment.
                const float ot=std::clamp(dot2(origin,t),a0,a1);
                const float px=s.normal.x*s.plane+t.x*ot,py=s.normal.y*s.plane+t.y*ot;
                s.distance=std::hypot(origin.x-px,origin.y-py);
                s.caps=mesh_spot_caps(s);
                merged[merged_count++]=s;
            }
            std::sort(merged.begin(),merged.begin()+merged_count,[](const mesh_spot& a,const mesh_spot& b) { return a.distance<b.distance; });
            m_out.count=std::min(merged_count,mesh_spot_capacity);
            if(merged_count>mesh_spot_capacity) m_out.dropped+=merged_count-mesh_spot_capacity;
            std::copy_n(merged.begin(),m_out.count,m_out.items.begin());
            m_out.min_w=1.e30f;m_out.max_w=0.f;
            for(int i=0;i<m_out.count;++i) if(m_out.items[i].kind!=mesh_spot_kind::concave_crease) {
                m_out.min_w=std::min(m_out.min_w,m_out.items[i].w);m_out.max_w=std::max(m_out.max_w,m_out.items[i].w);
            }
            if(m_out.min_w>m_out.max_w) m_out.min_w=m_out.max_w=0.f;
        }
        // Climb chains: step j above step i when j's lower face is i's upper
        // face (plane - w), the rise fits one jump and they overlap along.
        void link_chains() {
            for(int i=0;i<m_out.count;++i) {
                auto& s=m_out.items[i];
                if(!(s.caps & mesh_cap_climb)) continue;
                const seam_vec t=tangent(s.normal);
                const float a0=std::min(dot2(s.a,t),dot2(s.b,t)),a1=std::max(dot2(s.a,t),dot2(s.b,t));
                float best=1.e30f;
                for(int j=0;j<m_out.count;++j) {
                    const auto& o=m_out.items[j];
                    if(j==i || !(o.caps & mesh_cap_climb) || dot2(o.normal,s.normal)<mesh_parallel) continue;
                    const float rise=o.z-s.z;
                    if(rise<8.f || rise>mesh_climb_step_duck) continue;
                    // o's lower face = s's upper face: -w behind s's lip line.
                    if(std::fabs((o.a.x-s.a.x)*s.normal.x+(o.a.y-s.a.y)*s.normal.y+s.w)>.05f) continue;
                    const float b0=std::min(dot2(o.a,t),dot2(o.b,t)),b1=std::max(dot2(o.a,t),dot2(o.b,t));
                    if(std::min(a1,b1)-std::max(a0,b0)<mesh_min_overlap) continue;
                    if(rise<best) {best=rise;s.next=j;s.next_duck=rise>mesh_climb_step;}
                }
            }
        }
    };

    // Climb chain from spot `first` upward: count of steps (first included).
    [[nodiscard]] inline int mesh_chain_length(const mesh_spot_list& list,int first) {
        int n=0;
        for(int i=first;i>=0 && i<list.count && n<list.count;i=list.items[i].next) ++n;
        return n;
    }
}
