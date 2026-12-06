#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <external/xdraw/xdraw.hpp>
#include "world_geometry.hpp"

// Pegadas: marca no chao a cada passo do inimigo, alternando pe esquerdo e
// direito, orientada pela direcao do movimento e sumindo com o tempo. Diferente
// do sound esp (que e evento de som), aqui a fonte e so a posicao do pawn.
namespace features::esp::footprint_detail {
    using clock = std::chrono::steady_clock;
    struct point { float x{}, y{}, z{}; };
    inline bool finite(point p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
    constexpr std::size_t capacity = 768;

    struct print {
        std::uintptr_t source{}; // so identidade; nunca deref no render
        point origin{}, normal{0,0,1};
        float yaw{};             // radianos, direcao do passo
        bool left{};
        clock::time_point born{};
    };

    // Estado por inimigo: onde foi a ultima pegada e qual pe vem agora.
    struct walker {
        point last{};
        clock::time_point sampled{};
        bool left{};
        bool primed{};
    };

    inline float age(const print& p, clock::time_point now) { return std::chrono::duration<float>(now-p.born).count(); }
    inline float opacity(const print& p, clock::time_point now, float lifetime) {
        const float t=age(p,now);
        if(t<0 || lifetime<=0) return 0.0f;
        // some devagar, cai rapido no ultimo quarto
        const float u=std::clamp(t/lifetime,0.0f,1.0f);
        return u<0.75f ? 1.0f : std::clamp((1.0f-u)/0.25f,0.0f,1.0f);
    }

    class tracker {
    public:
        void clear() { walkers.clear(); prints.clear(); observer=0; team=0; }
        void sync(std::uintptr_t view, int view_team) {
            if(view!=observer || view_team!=team) { clear(); observer=view; team=view_team; }
        }
        void erase(std::uintptr_t source) {
            walkers.erase(source);
            std::erase_if(prints,[&](const print& p){return p.source==source;});
        }
        void prune(clock::time_point now, float lifetime) {
            std::erase_if(prints,[&](const print& p){const float t=age(p,now);return t<0 || t>=lifetime;});
        }
        // Devolve true (e preenche out) quando andou o suficiente desde a
        // ultima pegada. Teleporte/respawn (salto grande) so re-ancora.
        bool sample(std::uintptr_t source, point position, bool grounded, float spacing, clock::time_point now, print& out) {
            if(!source || !finite(position)) { walkers.erase(source); return false; }
            auto it=walkers.find(source);
            if(it==walkers.end()) {
                if(walkers.size()>=64) return false;
                walkers.emplace(source,walker{position,now,false,true});
                return false;
            }
            auto& w=it->second;
            const float dt=std::chrono::duration<float>(now-w.sampled).count();
            const float dx=position.x-w.last.x, dy=position.y-w.last.y;
            const float distance=std::hypot(dx,dy);
            const float dz=std::abs(position.z-w.last.z);
            w.sampled=now;
            if(dt>0.5f || distance>160.0f || dz>64.0f) { w.last=position; return false; }
            if(!grounded || distance<spacing) return false;
            w.last=position;
            w.left=!w.left;
            out=print{source,position,{0,0,1},std::atan2(dy,dx),w.left,now};
            return true;
        }
        void push(print p) {
            if(!p.source || !finite(p.origin) || !finite(p.normal)) return;
            if(prints.size()>=capacity) prints.erase(prints.begin());
            prints.push_back(p);
        }
        std::unordered_map<std::uintptr_t,walker> walkers{};
        std::vector<print> prints{};
    private:
        std::uintptr_t observer{};
        int team{};
    };

    // Base ortonormal no plano do chao: u = direcao do passo, v = lateral.
    inline void frame(const print& p, point& u, point& v) {
        auto n=p.normal;
        const float len=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
        if(!finite(n) || len<0.001f || n.z<0.25f) n={0,0,1}; else { n.x/=len; n.y/=len; n.z/=len; }
        // direcao horizontal do passo projetada no plano
        point d{std::cos(p.yaw),std::sin(p.yaw),0};
        const float dn=d.x*n.x+d.y*n.y+d.z*n.z;
        d={d.x-n.x*dn,d.y-n.y*dn,d.z-n.z*dn};
        const float dl=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
        if(dl<0.001f) d={1,0,0}; else { d.x/=dl; d.y/=dl; d.z/=dl; }
        u=d;
        v={n.y*d.z-n.z*d.y,n.z*d.x-n.x*d.z,n.x*d.y-n.y*d.x};
    }

    // Contorno de bota em duas pecas convexas (frente + calcanhar, com o vao
    // do arco no meio). Espaco local: a = ao longo do passo, b = lateral com
    // b>0 = lado de dentro do pe; tudo em fracao do comprimento.
    inline void superellipse(float* out, int count, float ca, float cb, float ra, float rb, float power, float taper) {
        const float e=2.0f/power;
        for(int i=0;i<count;++i) {
            const float t=6.28318530718f*i/count;
            const float c=std::cos(t), s=std::sin(t);
            const float a=std::copysign(std::pow(std::abs(c),e),c);
            const float b=std::copysign(std::pow(std::abs(s),e),s);
            out[i*2]=ca+a*ra;
            out[i*2+1]=cb+b*rb*(1.0f-taper*(1.0f-a)*0.5f); // estreita atras
        }
    }

    // Desenha uma pegada projetada no chao. Clipa no near plane em espaco
    // homogeneo ANTES de dividir por w: sem isso, pisar em cima da pegada
    // (vertices com w ~ 0) gerava coordenadas gigantes e a tela inteira
    // ficava da cor da pegada. size = comprimento em unidades do mundo.
    template<class Matrix>
    void draw_print(xdraw::draw_list& list, xdraw::draw_list* glow, const print& p, const Matrix& matrix,
        int width, int height, float size, float lifetime, xdraw::color color, clock::time_point now) {
        if(width<=0 || height<=0 || !finite(p.origin)) return;
        const float fade=opacity(p,now,lifetime)*(color.a/255.0f);
        if(fade<=0.0f) return;
        point u,v; frame(p,u,v);
        const float len=std::clamp(size,4.0f,40.0f);
        // v aponta pra esquerda do passo: pe esquerdo fica em +v, e o lado de
        // dentro dele e -v (o direito e o espelho).
        const float inner=p.left?-1.0f:1.0f;
        const float side=-inner*len*0.3f;
        const auto clip=[&](float a, float b) -> world_geometry::clip_point {
            const float wa=a*len, wb=side+inner*b*len;
            const point q{p.origin.x+u.x*wa+v.x*wb,p.origin.y+u.y*wa+v.y*wb,p.origin.z+u.z*wa+v.z*wb};
            return {matrix[0][0]*q.x+matrix[0][1]*q.y+matrix[0][2]*q.z+matrix[0][3],
                matrix[1][0]*q.x+matrix[1][1]*q.y+matrix[1][2]*q.z+matrix[1][3],
                matrix[3][0]*q.x+matrix[3][1]*q.y+matrix[3][2]*q.z+matrix[3][3]};
        };
        constexpr float near_w=1.0f;
        const auto to_screen=[&](world_geometry::clip_point c, float& x, float& y) {
            x=width*.5f*(1+c.x/c.w); y=height*.5f*(1-c.y/c.w);
        };
        const auto shade=[&](float k) { auto c=color; c.a=static_cast<std::uint8_t>(std::clamp(255.0f*fade*k,0.0f,255.0f)); return c; };
        const auto fill=shade(0.4f), edge=shade(1.0f), tread=shade(0.7f), halo=shade(0.55f);

        // tamanho na tela decide quanto detalhe vale desenhar
        const auto tip=clip(0.5f,0.0f), heel=clip(-0.5f,0.0f);
        if(!world_geometry::finite(tip) || !world_geometry::finite(heel)) return;
        if(tip.w<near_w && heel.w<near_w) return;
        float extent=1e4f;
        if(tip.w>=near_w && heel.w>=near_w) {
            float x0,y0,x1,y1; to_screen(tip,x0,y0); to_screen(heel,x1,y1);
            extent=std::hypot(x1-x0,y1-y0);
            const float margin=extent+8.0f;
            if((x0<-margin && x1<-margin) || (x0>width+margin && x1>width+margin) ||
               (y0<-margin && y1<-margin) || (y0>height+margin && y1>height+margin)) return;
        }
        if(extent<1.5f) return;

        const auto piece=[&](const float* local, int count) {
            world_geometry::clip_point in[24];
            for(int i=0;i<count;++i) in[i]=clip(local[i*2],local[i*2+1]);
            const auto clipped=world_geometry::clip_near(std::span<const world_geometry::clip_point>{in,static_cast<std::size_t>(count)},near_w);
            if(clipped.size()<3) return;
            std::vector<float> pts; pts.reserve(clipped.size()*2);
            for(const auto c:clipped) { float x,y; to_screen(c,x,y); pts.push_back(x); pts.push_back(y); }
            list.convex_filled(pts,fill,true);
            if(extent>=6.0f) list.polyline(pts,edge,true,extent>=20.0f?1.5f:1.0f,true);
            if(glow) glow->polyline(pts,halo,true,2.0f,true);
        };
        const auto bar=[&](float a, float b0, float b1) {
            auto p0=clip(a,b0), p1=clip(a,b1);
            if(p0.w<near_w && p1.w<near_w) return;
            if(p0.w<near_w) p0=world_geometry::mix(p0,p1,(near_w-p0.w)/(p1.w-p0.w));
            if(p1.w<near_w) p1=world_geometry::mix(p1,p0,(near_w-p1.w)/(p0.w-p1.w));
            float pts[4]; to_screen(p0,pts[0],pts[1]); to_screen(p1,pts[2],pts[3]);
            list.polyline(pts,tread,false,1.0f,true);
        };

        float sole[18*2], back[12*2];
        superellipse(sole,18,0.18f,0.025f,0.32f,0.21f,2.3f,0.35f); // frente: -0.14..0.50
        superellipse(back,12,-0.37f,0.0f,0.13f,0.155f,3.0f,0.0f);  // calcanhar: -0.50..-0.24
        piece(sole,18);
        piece(back,12);
        // cravos do solado so quando a pegada esta grande na tela
        if(extent>=26.0f) {
            for(const float a:{0.36f,0.22f,0.08f}) bar(a,-0.14f+0.02f,0.14f+0.04f);
            bar(-0.33f,-0.1f,0.1f);
            bar(-0.42f,-0.1f,0.1f);
        }
    }
}
