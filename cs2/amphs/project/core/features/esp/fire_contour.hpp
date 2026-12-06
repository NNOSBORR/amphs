#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <span>
#include <vector>

namespace features::esp::fire_contour {
struct point { float x{},y{},z{}; bool operator==(const point&) const=default; };
struct cell {
    point center{},parent{},normal{0,0,1};
    float radius{38};
    bool operator==(const cell&) const=default;
};
struct segment { point a,b; };
inline bool finite(point p) {return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
inline float distance_xy(point a,point b) {const float x=a.x-b.x,y=a.y-b.y;return std::sqrt(x*x+y*y);}
inline point mix(point a,point b,float t) {return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t};}

template<class Project>
inline std::vector<cell> ground_cells(std::span<const cell> source,Project project)
{
    std::vector<cell> ground(source.begin(),source.end());
    for(auto& c:ground) {
        point normal{0,0,1};
        const auto p=project(c.center,normal);
        if(finite(p) && finite(normal)) {c.center=p;c.normal=normal;}
    }
    for(std::size_t i=0;i<ground.size();++i) {
        ground[i].parent=ground[i].center;
        for(std::size_t j=0;j<source.size();++j)
            if(distance_xy(source[i].parent,source[j].center)<3 && std::fabs(source[i].parent.z-source[j].center.z)<3) {
                ground[i].parent=ground[j].center;break;
            }
    }
    return ground;
}

// Join marching segments before stroking so adjacent edges share one AA join.
inline std::vector<std::vector<point>> paths(std::span<const segment> edges)
{
    using key=std::array<int,3>;
    const auto id=[](point p)->key {return {static_cast<int>(std::round(p.x*32)),static_cast<int>(std::round(p.y*32)),static_cast<int>(std::round(p.z*32))};};
    std::map<key,std::vector<std::size_t>> adjacency;
    for(std::size_t i=0;i<edges.size();++i) {
        adjacency[id(edges[i].a)].push_back(i);adjacency[id(edges[i].b)].push_back(i);
    }
    std::vector<bool> used(edges.size());
    std::vector<std::vector<point>> output;
    for(std::size_t seed=0;seed<edges.size();++seed) {
        if(used[seed]) continue;
        auto& path=output.emplace_back();path={edges[seed].a,edges[seed].b};used[seed]=true;
        for(std::size_t steps=0;steps<edges.size();++steps) {
            const auto at=id(path.back());bool found=false;
            for(const auto edge:adjacency[at]) if(!used[edge]) {
                used[edge]=true;path.push_back(id(edges[edge].a)==at?edges[edge].b:edges[edge].a);
                found=true;break;
            }
            if(!found || id(path.back())==id(path.front())) break;
        }
    }
    return output;
}

// March the union of active patches and their actual parent-child spread links.
// No convex hull: concave corners and disconnected floors remain separate.
inline std::vector<segment> build(std::span<const cell> input, std::vector<std::array<point,3>>* fill=nullptr, float smoothing=0)
{
    if(fill) fill->clear();
    std::vector<cell> cells;
    for(const auto& c:input) if(cells.size()<64 && finite(c.center) && finite(c.parent) &&
        std::fabs(c.center.x)<65536 && std::fabs(c.center.y)<65536 && std::fabs(c.center.z)<65536 &&
        finite(c.normal) && std::fabs(c.normal.x)<=1.5f && std::fabs(c.normal.y)<=1.5f &&
        std::fabs(c.normal.z)<=1.5f && std::isfinite(c.radius) && c.radius>=8 && c.radius<=100) cells.push_back(c);
    const int n=static_cast<int>(cells.size());
    if(!n) return {};
    std::array<std::array<bool,64>,64> connected{},linked{};
    for(int i=0;i<n;++i) for(int j=0;j<i;++j) {
        const auto& a=cells[i];const auto& b=cells[j];
        if(std::fabs(a.center.z-b.center.z)>24) continue;
        const float distance=distance_xy(a.center,b.center);
        const bool parent=distance<160 &&
            ((distance_xy(a.parent,b.center)<3 && std::fabs(a.parent.z-b.center.z)<3) ||
             (distance_xy(b.parent,a.center)<3 && std::fabs(b.parent.z-a.center.z)<3));
        linked[i][j]=linked[j][i]=parent;
        connected[i][j]=connected[j][i]=parent || distance<a.radius+b.radius;
    }
    std::array<bool,64> visited{};
    std::vector<segment> output;
    for(int seed=0;seed<n;++seed) {
        if(visited[seed]) continue;
        std::vector<int> group{seed};visited[seed]=true;
        for(std::size_t k=0;k<group.size();++k)
            for(int j=0;j<n;++j) if(!visited[j] && connected[group[k]][j]) {visited[j]=true;group.push_back(j);}
        struct primitive {cell a,b;};
        std::vector<primitive> shapes;
        float minx=std::numeric_limits<float>::max(), miny=minx,maxx=-minx,maxy=-minx;
        for(int i:group) {
            const auto& c=cells[i];shapes.push_back({c,c});
            minx=std::min(minx,c.center.x-c.radius-8);maxx=std::max(maxx,c.center.x+c.radius+8);
            miny=std::min(miny,c.center.y-c.radius-8);maxy=std::max(maxy,c.center.y+c.radius+8);
            for(int j:group) if(j<i && linked[i][j]) shapes.push_back({c,cells[j]});
        }
        const float step=std::max(4.0f,std::max(maxx-minx,maxy-miny)/120.0f);
        const int nx=std::clamp(static_cast<int>(std::ceil((maxx-minx)/step)),1,122);
        const int ny=std::clamp(static_cast<int>(std::ceil((maxy-miny)/step)),1,122);
        struct sample {point p;float distance;};
        auto evaluate=[&](float x,float y) {
            sample result{{x,y,0},std::numeric_limits<float>::max()};
            float second=std::numeric_limits<float>::max();
            for(const auto& shape:shapes) {
                const auto a=shape.a.center,b=shape.b.center;
                const float dx=b.x-a.x,dy=b.y-a.y,den=dx*dx+dy*dy;
                const float t=den>.001f?std::clamp(((x-a.x)*dx+(y-a.y)*dy)/den,0.0f,1.0f):0;
                const auto center=mix(a,b,t);
                const float radius=shape.a.radius+(shape.b.radius-shape.a.radius)*t;
                const float sx=x-center.x,sy=y-center.y;
                const float distance=std::sqrt(sx*sx+sy*sy)-radius;
                if(distance<result.distance) {
                    second=result.distance;
                    result.distance=distance;
                    const auto normal=mix(shape.a.normal,shape.b.normal,t);
                    result.p.z=center.z;
                    if(normal.z>=.5f) result.p.z-=((x-center.x)*normal.x+(y-center.y)*normal.y)/normal.z;
                }
                else second=std::min(second,distance);
            }
            // Bounded smooth union softens the scallops between nearby patches;
            // unlike a hull, it preserves unburned corners and separate floors.
            if(smoothing>0 && second<std::numeric_limits<float>::max()) {
                const float h=std::max(smoothing-std::fabs(second-result.distance),0.0f)/smoothing;
                result.distance-=h*h*smoothing*.25f;
            }
            return result;
        };
        std::vector<sample> grid((nx+1)*(ny+1));
        for(int y=0;y<=ny;++y) for(int x=0;x<=nx;++x) grid[y*(nx+1)+x]=evaluate(minx+x*step,miny+y*step);
        auto triangle=[&](sample a,sample b,sample c) {
            const std::array<sample,3> v{a,b,c};
            if(fill) {
                // Clip each non-overlapping grid triangle to the same union used
                // by the outline. Overlapping fire patches never darken the fill.
                std::array<point,6> polygon{};int vertices=0;
                for(int k=0;k<3;++k) {
                    const auto& p=v[k];const auto& q=v[(k+1)%3];
                    if(p.distance<=0) polygon[vertices++]=p.p;
                    if((p.distance<0)!=(q.distance<0))
                        polygon[vertices++]=mix(p.p,q.p,p.distance/(p.distance-q.distance));
                }
                for(int k=1;k+1<vertices;++k) {
                    const auto p=polygon[0],q=polygon[k],r=polygon[k+1];
                    const float area=std::fabs((q.x-p.x)*(r.y-p.y)-(q.y-p.y)*(r.x-p.x));
                    if(area>.001f && std::max({p.z,q.z,r.z})-std::min({p.z,q.z,r.z})<24)
                        fill->push_back({p,q,r});
                }
            }
            std::array<point,3> hits{};int count=0;
            for(int k=0;k<3;++k) {
                const auto& p=v[k];const auto& q=v[(k+1)%3];
                if((p.distance<0)==(q.distance<0)) continue;
                const float t=p.distance/(p.distance-q.distance);
                hits[count++]=mix(p.p,q.p,t);
            }
            if(count==2 && distance_xy(hits[0],hits[1])>.001f && std::fabs(hits[0].z-hits[1].z)<24)
                output.push_back({hits[0],hits[1]});
        };
        for(int y=0;y<ny;++y) for(int x=0;x<nx;++x) {
            const auto a=grid[y*(nx+1)+x],b=grid[y*(nx+1)+x+1];
            const auto c=grid[(y+1)*(nx+1)+x+1],d=grid[(y+1)*(nx+1)+x];
            if(fill) {
                // Merge flat interior cells into strips: a filled area should
                // not send tens of thousands of tiny triangles every frame.
                const auto interior=[&](int column) {
                    for(int row=y;row<=y+1;++row) for(int dx=0;dx<=1;++dx) {
                        const auto& s=grid[row*(nx+1)+column+dx];
                        if(s.distance>=0 || std::fabs(s.p.z-a.p.z)>.05f) return false;
                    }
                    return true;
                };
                if(interior(x)) {
                    int last=x;
                    while(last+1<nx && interior(last+1)) ++last;
                    const auto right_top=grid[y*(nx+1)+last+1].p;
                    const auto right_bottom=grid[(y+1)*(nx+1)+last+1].p;
                    fill->push_back({a.p,right_top,right_bottom});
                    fill->push_back({a.p,right_bottom,d.p});
                    x=last;continue;
                }
            }
            triangle(a,b,c);triangle(a,c,d);
        }
    }
    return output;
}
}
