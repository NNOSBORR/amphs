#include "../project/core/features/world/sky_camera.hpp"
#include <cassert>
#include <iostream>
#include <limits>
namespace cam=features::world::sky_camera;
static cam::vector transform_direction(const cam::frame& m,const cam::vector& v) {
    return {m[0]*v[0]+m[1]*v[1]+m[2]*v[2],
            m[4]*v[0]+m[5]*v[1]+m[6]*v[2],
            m[8]*v[0]+m[9]*v[1]+m[10]*v[2]};
}
static void equal(cam::vector a,cam::vector b) {
    for(int i=0;i<3;++i) assert(std::fabs(a[i]-b[i])<.00001f);
}
int main() {
    const cam::frame original{1,0,0,17,0,1,0,23,0,0,1,-5};
    assert(cam::adjust_frame(original,1,0,0)==original);
    equal(transform_direction(*cam::adjust_frame(original,1,90,0),{0,0,1}),{0,-1,0});
    equal(transform_direction(*cam::adjust_frame(original,1,0,90),{0,0,1}),{1,0,0});
    for(float scale:{.25f,.5f,1.f,2.f,4.f}) {
        const auto adjusted=cam::adjust_frame(original,scale,0,0);
        assert(adjusted);
        // With the engine's transpose, a ray twice as far off zenith at
        // scale=2 samples the same cubemap point. Uniform scaling fails this.
        equal(transform_direction(*adjusted,{.2f*scale,-.3f*scale,1}),{.2f,-.3f,1});
        for(int x=-180;x<=180;x+=15) for(int y=-180;y<=180;y+=15) {
            auto m=cam::adjust_frame(original,scale,float(x),float(y));
            assert(m && (*m)[3]==17 && (*m)[7]==23 && (*m)[11]==-5);
            auto unscaled=*m;
            for(int row=0;row<3;++row) for(int col=0;col<2;++col) unscaled[row*4+col]*=scale;
            assert(cam::valid_rotation(unscaled));
            const auto loop=cam::adjust_frame(original,scale,float(x+360),float(y-360));
            for(int i=0;i<12;++i) assert(std::fabs((*m)[i]-(*loop)[i])<.00001f);
        }
    }
    assert(cam::adjust_frame(original,-10,0,0)==cam::adjust_frame(original,.1f,0,0));
    assert(cam::adjust_frame(original,100,0,0)==cam::adjust_frame(original,8,0,0));
    equal(transform_direction(*cam::adjust_frame(original,1,0,0,90),{1,0,0}),{0,1,0});
    for (float z : {-180.f, -45.f, 0.f, 90.f, 180.f}) {
        auto m = *cam::adjust_frame(original,1,35,-70,z);
        assert(cam::valid_rotation(m));
        auto loop = *cam::adjust_frame(original,1,35,-70,z+360);
        for (int i=0;i<12;++i) assert(std::abs(m[i]-loop[i])<.00001f);
    }
    for(float bad:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        assert(!cam::adjust_frame(original,bad,0,0));
        assert(!cam::adjust_frame(original,1,bad,0));
        assert(!cam::adjust_frame(original,1,0,bad));
        assert(!cam::adjust_frame(original,1,0,0,bad));
    }
    constexpr float rad=3.14159265358979323846f/180;
    constexpr float c=.573576436351046f,s=.819152044288992f;
    const cam::vector baked_right{1,0,0},baked_up{0,-s,c},baked_center{0,c,s};
    int count=0;
    cam::view_matrix view{};
    for(int yaw=-360;yaw<=360;yaw+=15) for(int pitch=-90;pitch<=90;pitch+=15) for(int roll=-60;roll<=60;roll+=30) {
        float cy=std::cos(yaw*rad),sy=std::sin(yaw*rad),cp=std::cos(pitch*rad),sp=std::sin(pitch*rad);
        float cr=std::cos(roll*rad),sr=std::sin(roll*rad);
        cam::vector right{sy,-cy,0},up{-sp*cy,-sp*sy,cp},forward{cp*cy,cp*sy,sp};
        auto r=right,u=up;
        for(int i=0;i<3;++i) { right[i]=cr*r[i]+sr*u[i]; up[i]=-sr*r[i]+cr*u[i]; }
        view={};
        for(int i=0;i<3;++i) { view[i]=2*right[i]; view[4+i]=3*up[i]; view[12+i]=forward[i]; }
        auto frame=cam::make_frame(view,original);
        assert(frame && cam::valid_rotation(*frame));
        equal(transform_direction(*frame,baked_right),right);
        equal(transform_direction(*frame,baked_up),up);
        equal(transform_direction(*frame,baked_center),forward);
        // Exact transpose performed by the sky draw: target camera rays
        // must recover the original baked sky basis without a reflection.
        cam::vector sample{forward[0]+.4f*right[0]-.2f*up[0],forward[1]+.4f*right[1]-.2f*up[1],forward[2]+.4f*right[2]-.2f*up[2]};
        cam::vector recovered{};
        for(int j=0;j<3;++j) for(int i=0;i<3;++i) recovered[j]+=(*frame)[i*4+j]*sample[i];
        equal(recovered,{.4f,c+.2f*s,s-.2f*c});
        assert((*frame)[3]==17 && (*frame)[7]==23 && (*frame)[11]==-5);
        ++count;
    }
    assert(!cam::make_frame({},original));
    auto bad=view;bad[0]=std::numeric_limits<float>::quiet_NaN();assert(!cam::make_frame(bad,original));
    bad=view;for(int i=0;i<3;++i) bad[i]=bad[4+i];assert(!cam::make_frame(bad,original));
    auto broken=original;broken[0]=2;assert(!cam::make_frame(view,broken));
    broken=original;broken[0]=-1;assert(!cam::make_frame(view,broken));
    assert(!cam::follows_camera("anim_purple_vortex"));
    for(auto name:{"anim_abstract_vortex","anim_gargantua","anim_storm","anim_sharingan","anim_purple_vortex_copy",""})
        assert(!cam::follows_camera(name));
    std::cout<<"PASS: "<<count<<" camera poses + 3125 scale/rotation poses, angular magnification, axis mapping, periodicity, defaults and invalid-input rejection\n";
}
