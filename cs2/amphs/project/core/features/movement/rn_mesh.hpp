#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utilities/math/math.hpp>
#include <utilities/memory/memory.hpp>
#include "texture_seam.hpp"

// Collision RnMesh read through a trace result (layout from Solace.dll
// 0x1802091D0 / 0x180209360 / 0x180209770 / 0x180209AC0). Validated in game
// 2026-10-17 by the Texture Bug v33 (77 meshes, pose A, 0 failures).
// Shared by texture_seam.cpp and mesh_spots.cpp. Include after the pch.
namespace features::movement::detail::rn {
    // CGameTrace: +0x20 shape, +0x30/+0x40 body pose (pos + quat, order
    // checked at runtime like Solace), +0xB0 triangle index.
    inline constexpr std::size_t k_trace_shape=0x20, k_trace_pose=0x30, k_trace_triangle=0xB0;
    // Shape -> geometry (+8): type at +24 (3 = mesh), RnMesh at +0xC8,
    // optional scale at +184 (flag +209). RnMesh: nodes/verts/tris/wings as
    // {count, pointer} at +24/+48/+72/+96.
    inline constexpr std::uintptr_t k_geo=8, k_geo_type=24, k_geo_mesh=0xC8, k_geo_scale=184, k_geo_has_scale=209;
    inline constexpr int k_type_mesh=3;
    inline constexpr int k_node_stack=96, k_node_visits=30000;

    struct mesh_node { float min[3]; std::uint32_t flags; float max[3]; std::int32_t first; };
    static_assert(sizeof(mesh_node)==32);
    struct mesh_index3 { std::int32_t i[3]; };
    static_assert(sizeof(mesh_index3)==12);

    struct mesh_view {
        std::uintptr_t nodes{}, verts{}, tris{}, wings{};
        int node_count{}, vert_count{}, tri_count{};
        bool wings_ok{};
        seam_vec scale{1.f,1.f,1.f};
    };
    struct mesh_pose { seam_vec pos{}; float q[4]{0.f,0.f,0.f,1.f}; char kind{'I'}; };

    [[nodiscard]] inline seam_vec to_seam(const math::vector3& v) { return {v.x,v.y,v.z}; }
    [[nodiscard]] inline math::vector3 to_math(seam_vec v) { return {v.x,v.y,v.z}; }
    [[nodiscard]] inline bool finite3(seam_vec v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    [[nodiscard]] inline bool valid_ptr(std::uintptr_t p) { return p>=0x10000 && p<0x7FFFFFFF0000ull; }

    [[nodiscard]] inline seam_vec rotate(const float* q,seam_vec v,bool inverse=false) {
        const float qx=inverse ? -q[0] : q[0],qy=inverse ? -q[1] : q[1],qz=inverse ? -q[2] : q[2],qw=q[3];
        const seam_vec t{2.f*(qy*v.z-qz*v.y),2.f*(qz*v.x-qx*v.z),2.f*(qx*v.y-qy*v.x)};
        return {v.x+qw*t.x+(qy*t.z-qz*t.y),v.y+qw*t.y+(qz*t.x-qx*t.z),v.z+qw*t.z+(qx*t.y-qy*t.x)};
    }
    [[nodiscard]] inline seam_vec to_world(const mesh_pose& p,const mesh_view& m,seam_vec v) {
        const auto r=rotate(p.q,{v.x*m.scale.x,v.y*m.scale.y,v.z*m.scale.z});
        return {r.x+p.pos.x,r.y+p.pos.y,r.z+p.pos.z};
    }
    [[nodiscard]] inline seam_vec to_local(const mesh_pose& p,const mesh_view& m,seam_vec w) {
        const auto r=rotate(p.q,{w.x-p.pos.x,w.y-p.pos.y,w.z-p.pos.z},true);
        return {r.x/m.scale.x,r.y/m.scale.y,r.z/m.scale.z};
    }
    [[nodiscard]] inline seam_vec tri_normal(const std::array<seam_vec,3>& v) {
        const seam_vec a{v[1].x-v[0].x,v[1].y-v[0].y,v[1].z-v[0].z},b{v[2].x-v[0].x,v[2].y-v[0].y,v[2].z-v[0].z};
        seam_vec c{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
        const float l=std::sqrt(c.x*c.x+c.y*c.y+c.z*c.z);
        if(!(l>1.e-9f)) return {};
        return {c.x/l,c.y/l,c.z/l};
    }

    enum class mesh_fail : std::uint8_t { none, no_shape, not_mesh, bad_layout, no_pose };

    [[nodiscard]] mesh_fail open_mesh(std::uintptr_t shape,mesh_view& m);
    [[nodiscard]] bool read_vertex(const mesh_view& m,std::int32_t index,seam_vec& out);
    // Triangle in mesh space + open-edge bits (edge e = v[e]..v[(e+1)%3]
    // without a wing; 7 when the mesh has no wing table).
    [[nodiscard]] bool read_triangle(const mesh_view& m,int t,std::array<seam_vec,3>& v,std::uint8_t& open);

    // BVH walk (Solace 0x180209360): node.flags >= 0xC0000000 = leaf with
    // flags&0x3FFFFFFF triangles from node.first; inner = children idx+1
    // and idx+(flags&0x3FFFFFFF). on_triangle(t) returns false to stop.
    template<class Fn>
    int query_bvh(const mesh_view& m,seam_vec lo,seam_vec hi,Fn&& on_triangle) {
        std::array<int,k_node_stack> stack{};
        int top=0,visits=0;
        stack[top++]=0;
        while(top>0 && visits<k_node_visits) {
            const int idx=stack[--top];
            ++visits;
            if(idx<0 || idx>=m.node_count) continue;
            const auto n=memory::safe_read<mesh_node>(m.nodes+static_cast<std::uintptr_t>(idx)*32);
            if(!n) continue;
            if(lo.x>n->max[0] || lo.y>n->max[1] || lo.z>n->max[2] || n->min[0]>hi.x || n->min[1]>hi.y || n->min[2]>hi.z) continue;
            const std::uint32_t child=n->flags & 0x3FFFFFFFu;
            if(n->flags>=0xC0000000u) {
                const int count=static_cast<int>(std::min<std::uint32_t>(child,256u));
                for(int i=0;i<count;++i) if(!on_triangle(n->first+i)) return visits;
            } else if(child && top+2<=k_node_stack) {
                stack[top++]=idx+static_cast<int>(child);
                stack[top++]=idx+1;
            }
        }
        return visits;
    }
    // Local AABB of a world box under the pose.
    void local_box(const mesh_pose& p,const mesh_view& m,seam_vec lo,seam_vec hi,seam_vec& out_lo,seam_vec& out_hi);

    // A thin side-face hit and what the trace says about its collision shape.
    struct face_hit {
        seam_vec point{};               // thin box centre at the stop
        seam_vec normal{};
        std::uintptr_t shape{};
        std::int32_t triangle{-1};
        std::array<float,8> pose_raw{};
    };
    // Shape, triangle index and body pose fields of a raw CGameTrace.
    void read_hit_fields(const void* trace_result,face_hit& h);
    // The pose under which the hit triangle lies on the hit face. plane_d =
    // plane offset along the outward horizontal face normal.
    [[nodiscard]] std::optional<mesh_pose> find_pose(const mesh_view& m,const face_hit& h,float& plane_d);
}
