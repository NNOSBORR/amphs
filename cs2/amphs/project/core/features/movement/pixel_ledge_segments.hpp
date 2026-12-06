#pragma once
#include <span>
#include "world_edge_indicator.hpp"

namespace features::movement::detail {
    // The contour scanner splits a continuous ledge at grid triangles. Those
    // rendering fragments must not become artificial endpoints for steering.
    // Merge only overlapping/touching segments on the same horizontal line;
    // keep real gaps, different heights, opposite faces and corners separate.
    inline int merge_pixel_ledge_segments(std::span<const world_edge_segment> input,
        std::span<world_edge_segment> output)
    {
        const auto dot=[](math::vector3 a,math::vector3 b){return a.x*b.x+a.y*b.y+a.z*b.z;};
        const auto sub=[](math::vector3 a,math::vector3 b){return a+b*-1.f;};
        const auto finite=[](math::vector3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);};
        int count=0;
        for(const auto& edge:input) {
            if(count==static_cast<int>(output.size())) break;
            if(!finite(edge.a)||!finite(edge.b)||!finite(edge.outward)
                ||std::fabs(edge.a.z-edge.b.z)>.01f
                ||std::fabs(edge.outward.z)>.01f||std::fabs(dot(edge.outward,edge.outward)-1.f)>.001f
                ||dot(sub(edge.b,edge.a),sub(edge.b,edge.a))<.0001f) continue;
            output[count++]=edge;
        }
        for(int i=0;i<count;++i) {
            bool changed;
            do {
                changed=false;
                auto& a=output[i];
                const auto delta=sub(a.b,a.a);
                const float length=std::hypot(delta.x,delta.y);
                if(length<.01f) break;
                const math::vector3 tangent{delta.x/length,delta.y/length,0};
                const math::vector3 normal{-tangent.y,tangent.x,0};
                for(int j=i+1;j<count;++j) {
                    const auto b=output[j];
                    if(dot(a.outward,b.outward)<.99999f
                        ||std::fabs(a.a.z-b.a.z)>.01f||std::fabs(a.a.z-b.b.z)>.01f
                        ||std::fabs(dot(sub(b.a,a.a),normal))>.01f
                        ||std::fabs(dot(sub(b.b,a.a),normal))>.01f) continue;
                    const float x=dot(sub(b.a,a.a),tangent),y=dot(sub(b.b,a.a),tangent);
                    const float lo=std::min(x,y),hi=std::max(x,y);
                    if(lo>length+.001f||hi<-.001f) continue;
                    const auto origin=a.a;
                    a.a=origin+tangent*std::min(0.f,lo);
                    a.b=origin+tangent*std::max(length,hi);
                    for(int k=j+1;k<count;++k) output[k-1]=output[k];
                    --count;changed=true;break;
                }
            } while(changed);
        }
        return count;
    }
}
