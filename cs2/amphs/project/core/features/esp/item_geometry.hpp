#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <limits>

namespace features::esp::item_geometry
{
	struct vec3 { float x{}, y{}, z{}; };
	using matrix = std::array<std::array<float,4>,4>;
	struct rect { float left{}, top{}, right{}, bottom{}; bool valid{}; };
	inline bool finite(vec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }

	inline vec3 rotate(vec3 v, vec3 angles)
	{
		constexpr float radians=0.017453292519943295f;
		const float p=angles.x*radians, y=angles.y*radians, r=angles.z*radians;
		const float cp=std::cos(p), sp=std::sin(p), cy=std::cos(y), sy=std::sin(y), cr=std::cos(r), sr=std::sin(r);
		// Source pitch/yaw/roll: Rz(yaw) * Ry(pitch) * Rx(roll).
		return {
			cy*cp*v.x+(cy*sp*sr-sy*cr)*v.y+(cy*sp*cr+sy*sr)*v.z,
			sy*cp*v.x+(sy*sp*sr+cy*cr)*v.y+(sy*sp*cr-cy*sr)*v.z,
			-sp*v.x+cp*sr*v.y+cp*cr*v.z };
	}
	inline rect project(vec3 mins, vec3 maxs, vec3 origin, vec3 angles, const matrix& view, float width, float height)
	{
		if(!finite(mins)||!finite(maxs)||!finite(origin)||!finite(angles) ||
			mins.x>maxs.x||mins.y>maxs.y||mins.z>maxs.z || width<=0 || height<=0) return {};
		for(const auto& row:view) for(float value:row) if(!std::isfinite(value)) return {};
		rect out{std::numeric_limits<float>::max(),std::numeric_limits<float>::max(),
			std::numeric_limits<float>::lowest(),std::numeric_limits<float>::lowest(),false};
		for(unsigned i=0;i<8;++i)
		{
			const auto rotated=rotate({i&1?maxs.x:mins.x,i&2?maxs.y:mins.y,i&4?maxs.z:mins.z},angles);
			const vec3 p{origin.x+rotated.x,origin.y+rotated.y,origin.z+rotated.z};
			const float w=view[3][0]*p.x+view[3][1]*p.y+view[3][2]*p.z+view[3][3];
			// A partial box crossing the eye plane becomes a giant screen bar.
			// Omit it rather than bounding a changing subset of its corners.
			if(!std::isfinite(w)||w<=0.05f) return {};
			const float x=width*0.5f*(1+(view[0][0]*p.x+view[0][1]*p.y+view[0][2]*p.z+view[0][3])/w);
			const float y=height*0.5f*(1-(view[1][0]*p.x+view[1][1]*p.y+view[1][2]*p.z+view[1][3])/w);
			if(!std::isfinite(x)||!std::isfinite(y)) return {};
			out.left=std::min(out.left,x); out.right=std::max(out.right,x);
			out.top=std::min(out.top,y); out.bottom=std::max(out.bottom,y);
		}
		out.valid=out.right>out.left && out.bottom>out.top &&
			out.right>=0 && out.bottom>=0 && out.left<width && out.top<height;
		return out;
	}

	// Value-only copy: preserve each group's registration and keybind identity.
	template<class Overlay>
	void apply_display_to_all(Overlay& overlay, unsigned source)
	{
		if(source>=overlay.groups.size()) return;
		const auto& g=overlay.groups[source];
		const bool enabled=overlay.group_toggle(source).value;
		for(unsigned i=0;i<overlay.groups.size();++i)
		{
			auto& toggle=overlay.group_toggle(i);
			toggle.value=enabled; toggle.armed=enabled;
			auto& target=overlay.groups[i];
			target.display=g.display.value; target.max_distance=g.max_distance.value;
			target.box.value=g.box.value; target.box.armed=g.box.value;
			target.box_color=g.box_color.value; target.box_thickness=g.box_thickness.value;
			target.text_color=g.text_color.value; target.icon_color=g.icon_color.value;
		}
	}

	// "Apply to all classes" tambem leva chams (visivel/invisivel) e glow.
	// So valores: toggles mantem registro, bind e nome do destino.
	template<class Item>
	void apply_appearance_to_all(Item& item, unsigned source)
	{
		auto& chams=item.m_chams;
		auto& glow=item.m_glow;
		if(source>=chams.groups.size() || source>=glow.groups.size()) return;
		const auto copy_layer=[](auto& to, const auto& from) {
			to.enabled.value=from.enabled.value; to.enabled.armed=from.enabled.armed;
			to.color=from.color.value; to.material=from.material.value;
		};
		const auto& src=chams.groups[source];
		const bool chams_on=chams.group_toggle(source).value;
		const bool glow_on=glow.group_toggle(source).value;
		const auto glow_color=glow.groups[source].color.value;
		for(unsigned i=0;i<chams.groups.size();++i)
		{
			if(i==source) continue;
			auto& dst=chams.groups[i];
			copy_layer(dst.primary,src.primary);
			copy_layer(dst.secondary,src.secondary);
			auto& toggle=chams.group_toggle(i); toggle.value=chams_on; toggle.armed=chams_on;
		}
		for(unsigned i=0;i<glow.groups.size();++i)
		{
			if(i==source) continue;
			glow.groups[i].color=glow_color;
			auto& toggle=glow.group_toggle(i); toggle.value=glow_on; toggle.armed=glow_on;
		}
	}
}
