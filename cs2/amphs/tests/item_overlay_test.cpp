#include "../project/core/features/esp/item_geometry.hpp"
#include <cassert>
#include <iostream>
using namespace features::esp::item_geometry;
template<class T> struct setting_value {
	T value{};
	setting_value& operator=(const T& v) { value=v; return *this; }
};
struct toggle { bool value{}, armed{}; int identity{}; };
struct group {
	setting_value<int> display{},box_color{},text_color{},icon_color{};
	setting_value<float> max_distance{},box_thickness{};
	toggle box{};
};
struct overlay {
	std::array<group,6> groups{};
	std::array<toggle,6> toggles{};
	toggle& group_toggle(unsigned i) {return toggles[i];}
};
int main() {
	const matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
	const vec3 mins{-0.6f,-0.1f,-0.05f},maxs{0.6f,0.1f,0.05f};
	auto a=project(mins,maxs,{0,0,0},{0,0,0},identity,1000,1000);
	auto b=project(mins,maxs,{0,0,0},{0,90,0},identity,1000,1000);
	assert(a.valid && b.valid);
	assert(std::abs((a.right-a.left)-600)<0.01f);
	assert(std::abs((b.bottom-b.top)-600)<0.01f);
	assert(std::abs((b.right-b.left)-100)<0.01f);
	auto translated=project(mins,maxs,{0.2f,0.1f,0},{0,90,0},identity,1000,1000);
	assert(std::abs(translated.left-b.left-100)<0.01f);
	assert(std::abs(translated.top-b.top+50)<0.01f);
	auto tilted=project(mins,maxs,{0,0,0},{0,0,90},identity,1000,1000);
	assert(std::abs(tilted.bottom-tilted.top-50)<0.01f);
	for(int yaw=0;yaw<360;yaw+=5) {
		auto box=project(mins,maxs,{0,0,0},{0,static_cast<float>(yaw),0},identity,1000,1000);
		assert(box.valid && std::abs(box.left+box.right-1000)<0.01f &&
			std::abs(box.top+box.bottom-1000)<0.01f);
	}
	auto eye=identity; eye[3]={0,0,1,0};
	assert(!project(mins,maxs,{0,0,0},{0,0,0},eye,1000,1000).valid);
	assert(!project(maxs,mins,{0,0,0},{0,0,0},identity,1000,1000).valid);
	for(unsigned source=0;source<6;++source) {
		overlay o{};
		for(unsigned i=0;i<6;++i) {o.toggles[i].identity=i+10;o.groups[i].box.identity=i+20;}
		o.toggles[source].value=true;
		auto& s=o.groups[source];
		s.display=2;s.box.value=true;s.max_distance=150.0f;s.box_color=42;s.box_thickness=2.0f;s.text_color=43;s.icon_color=44;
		apply_display_to_all(o,source);
		for(unsigned i=0;i<6;++i) {
			auto& g=o.groups[i];
			assert(o.toggles[i].value && o.toggles[i].armed && o.toggles[i].identity==static_cast<int>(i+10));
			assert(g.display.value==2 && g.box.value && g.box.armed && g.box.identity==static_cast<int>(i+20));
			assert(g.max_distance.value==150 && g.box_color.value==42 && g.box_thickness.value==2 &&
				g.text_color.value==43 && g.icon_color.value==44);
		}
		o.toggles[source].value=false; s.box.value=false;
		apply_display_to_all(o,source);
		for(unsigned i=0;i<6;++i) assert(!o.toggles[i].value && !o.toggles[i].armed && !o.groups[i].box.value);
	}
	std::cout<<"PASS: rotated bounds, 72 viewing angles, near-plane rejection, all 6 source groups and toggle identities\n";
}
