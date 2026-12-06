#include <pch/pch.hpp>
#include <cstring>
#include <utilities/memory/memory.hpp>
#include "../rn_mesh.hpp"

namespace features::movement::detail::rn {

    mesh_fail open_mesh(std::uintptr_t shape,mesh_view& m) {
        if(!valid_ptr(shape)) return mesh_fail::no_shape;
        const auto geo=memory::safe_read<std::uintptr_t>(shape+k_geo);
        if(!geo || !valid_ptr(*geo)) return mesh_fail::not_mesh;
        const auto type=memory::safe_read<std::int32_t>(*geo+k_geo_type);
        if(!type || *type!=k_type_mesh) return mesh_fail::not_mesh;
        const auto mesh=memory::safe_read<std::uintptr_t>(*geo+k_geo_mesh);
        if(!mesh || !valid_ptr(*mesh)) return mesh_fail::bad_layout;
        const auto vec=[&](std::uintptr_t off,int& count,std::uintptr_t& ptr) {
            const auto c=memory::safe_read<std::int32_t>(*mesh+off);
            const auto p=memory::safe_read<std::uintptr_t>(*mesh+off+8);
            if(!c || !p || *c<=0 || *c>0xFFFFFF || !valid_ptr(*p)) return false;
            count=*c;ptr=*p;return true;
        };
        int wing_count{};
        if(!vec(24,m.node_count,m.nodes) || !vec(48,m.vert_count,m.verts) || !vec(72,m.tri_count,m.tris)) return mesh_fail::bad_layout;
        if(m.vert_count<3) return mesh_fail::bad_layout;
        m.wings_ok=vec(96,wing_count,m.wings) && wing_count==m.tri_count;
        m.scale={1.f,1.f,1.f};
        if(const auto has=memory::safe_read<std::uint8_t>(*geo+k_geo_has_scale); has && *has) {
            const auto s=memory::safe_read<seam_vec>(*geo+k_geo_scale);
            if(s && finite3(*s) && s->x>0.f && s->y>0.f && s->z>0.f) m.scale=*s;
        }
        return mesh_fail::none;
    }

    bool read_vertex(const mesh_view& m,std::int32_t index,seam_vec& out) {
        if(index<0 || index>=m.vert_count) return false;
        const auto v=memory::safe_read<seam_vec>(m.verts+static_cast<std::uintptr_t>(index)*12);
        if(!v || !finite3(*v)) return false;
        out=*v;
        return true;
    }

    bool read_triangle(const mesh_view& m,int t,std::array<seam_vec,3>& v,std::uint8_t& open) {
        if(t<0 || t>=m.tri_count) return false;
        const auto idx=memory::safe_read<mesh_index3>(m.tris+static_cast<std::uintptr_t>(t)*12);
        if(!idx) return false;
        for(int k=0;k<3;++k) if(!read_vertex(m,idx->i[k],v[k])) return false;
        open=7;
        if(m.wings_ok) if(const auto w=memory::safe_read<mesh_index3>(m.wings+static_cast<std::uintptr_t>(t)*12)) {
            open=0;
            for(int e=0;e<3;++e) if(w->i[e]<0 || w->i[e]>=m.vert_count) open|=static_cast<std::uint8_t>(1u<<e);
        }
        return true;
    }

    void local_box(const mesh_pose& p,const mesh_view& m,seam_vec lo,seam_vec hi,seam_vec& out_lo,seam_vec& out_hi) {
        out_lo={1.e30f,1.e30f,1.e30f};out_hi={-1.e30f,-1.e30f,-1.e30f};
        for(int c=0;c<8;++c) {
            const auto l=to_local(p,m,{c&1 ? hi.x : lo.x,c&2 ? hi.y : lo.y,c&4 ? hi.z : lo.z});
            out_lo={std::min(out_lo.x,l.x),std::min(out_lo.y,l.y),std::min(out_lo.z,l.z)};
            out_hi={std::max(out_hi.x,l.x),std::max(out_hi.y,l.y),std::max(out_hi.z,l.z)};
        }
    }

    void read_hit_fields(const void* trace_result,face_hit& h) {
        const auto* raw=static_cast<const std::byte*>(trace_result);
        std::memcpy(&h.shape,raw+k_trace_shape,sizeof(h.shape));
        std::memcpy(&h.triangle,raw+k_trace_triangle,sizeof(h.triangle));
        std::memcpy(h.pose_raw.data(),raw+k_trace_pose,sizeof(float)*8);
    }

    std::optional<mesh_pose> find_pose(const mesh_view& m,const face_hit& h,float& plane_d) {
        std::array<mesh_pose,3> poses{};
        int count=0;
        const auto unit=[](const float* q) {
            const float l=q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3];
            return std::isfinite(l) && std::fabs(l-1.f)<.01f;
        };
        const auto sane=[](seam_vec p) { return finite3(p) && std::fabs(p.x)<1.e5f && std::fabs(p.y)<1.e5f && std::fabs(p.z)<1.e5f; };
        const auto& r=h.pose_raw;
        if(unit(&r[4]) && sane({r[0],r[1],r[2]})) {auto& p=poses[count++];p.pos={r[0],r[1],r[2]};std::copy(&r[4],&r[4]+4,p.q);p.kind='A';}
        if(unit(&r[0]) && sane({r[4],r[5],r[6]})) {auto& p=poses[count++];p.pos={r[4],r[5],r[6]};std::copy(&r[0],&r[0]+4,p.q);p.kind='B';}
        poses[count++]=mesh_pose{};
        const auto check=[&](const mesh_pose& p,int t,float& d)->bool {
            std::array<seam_vec,3> v{};std::uint8_t open{};
            if(!read_triangle(m,t,v,open)) return false;
            for(auto& x:v) x=to_world(p,m,x);
            const auto n=tri_normal(v);
            if(std::fabs(n.x*h.normal.x+n.y*h.normal.y+n.z*h.normal.z)<.95f) return false;
            const float dist=(h.point.x-v[0].x)*n.x+(h.point.y-v[0].y)*n.y+(h.point.z-v[0].z)*n.z;
            if(std::fabs(dist)>.6f) return false;
            // Plane offset along the outward horizontal face normal.
            const float flat=std::hypot(h.normal.x,h.normal.y);
            if(!(flat>.5f)) return false;
            d=(v[0].x*h.normal.x+v[0].y*h.normal.y)/flat;
            return true;
        };
        for(int i=0;i<count;++i) {
            float d{};
            if(h.triangle>=0 && check(poses[i],h.triangle,d)) {plane_d=d;return poses[i];}
        }
        // Triangle field unusable: any triangle of the face around the hit.
        for(int i=0;i<count;++i) {
            seam_vec lo{},hi{};
            local_box(poses[i],m,{h.point.x-1.f,h.point.y-1.f,h.point.z-1.f},{h.point.x+1.f,h.point.y+1.f,h.point.z+1.f},lo,hi);
            bool ok=false;float d{};
            query_bvh(m,lo,hi,[&](int t) { ok=check(poses[i],t,d); return !ok; });
            if(ok) {plane_d=d;return poses[i];}
        }
        return std::nullopt;
    }
}
