#include "../project/core/features/esp/world_geometry.hpp"
#include <array>
#include <cassert>
#include <limits>
#include <iostream>
using namespace features::esp::world_geometry;
int main()
{
	const std::array<clip_point,3> front{{{-1,-1,1},{1,-1,1},{0,1,1}}};
	assert(clip_near(front).size()==3);
	const std::array<clip_point,3> back{{{-1,-1,-1},{1,-1,-1},{0,1,-1}}};
	assert(clip_near(back).empty());
	const std::array<clip_point,3> crossing{{{-1,-1,-1},{1,-1,1},{0,1,1}}};
	const auto clipped=clip_near(crossing);
	assert(clipped.size()==4);
	for(auto p:clipped) assert(finite(p) && p.w>=0.09999f);
	assert(clip_near({}).empty());
	const std::array<clip_point,1> invalid{{{std::numeric_limits<float>::quiet_NaN(),0,1}}};
	assert(clip_near(invalid).empty());
	const auto [right,up]=offscreen_direction({1,0,-1});
	assert(right>0.99f && std::abs(up)<0.001f);
	const auto [x,y]=offscreen_direction({0,0,-1});
	assert(x==0 && y==1);
	struct point {float x,y,z;};
	const std::array<point,6> concave{{{0,0,0},{4,0,0},{4,1,0},{1,1,0},{1,4,0},{0,4,0}}};
	assert(contains_xy<point>(concave,{0.5f,3,0}));
	assert(!contains_xy<point>(concave,{3,3,0}));
	assert(!contains_xy<point>({}, {0,0,0}));
	std::cout<<"World geometry: 10 checks passed\n";
}
