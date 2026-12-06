#pragma once
#include <algorithm>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace features::esp::world_geometry
{
	struct clip_point { float x{}, y{}, w{}; };
	inline bool finite( clip_point p ) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.w); }
	inline clip_point mix( clip_point a, clip_point b, float t )
	{
		return { a.x + (b.x-a.x)*t, a.y + (b.y-a.y)*t, a.w + (b.w-a.w)*t };
	}
	// Clip in homogeneous space BEFORE dividing by w. Behind-camera vertices
	// must not disappear and accidentally connect unrelated visible edges.
	inline std::vector<clip_point> clip_near( std::span<const clip_point> input, float near_w = 0.1f )
	{
		std::vector<clip_point> out;
		if (input.empty()) return out;
		for (auto p : input) if (!finite(p)) return {};
		auto prev = input.back();
		for (auto current : input)
		{
			const bool a = prev.w >= near_w, b = current.w >= near_w;
			if (a != b) out.push_back(mix(prev, current, (near_w-prev.w)/(current.w-prev.w)));
			if (b) out.push_back(current);
			prev = current;
		}
		return out;
	}
	template<class Point>
	bool contains_xy( std::span<const Point> polygon, Point point )
	{
		bool inside = false;
		if (polygon.size() < 3) return false;
		for (std::size_t i=0, j=polygon.size()-1; i<polygon.size(); j=i++)
		{
			const auto& a=polygon[i]; const auto& b=polygon[j];
			if ((a.y>point.y)!=(b.y>point.y) &&
				point.x < (b.x-a.x)*(point.y-a.y)/(b.y-a.y)+a.x) inside = !inside;
		}
		return inside;
	}
	// Screen direction must retain the sign of w; the center case (straight
	// behind) has no unique bearing, so use a stable downward marker.
	inline std::pair<float,float> offscreen_direction( clip_point p )
	{
		float x = p.x, y = -p.y;
		const auto len = std::hypot(x,y);
		if (!finite(p) || len < 0.001f) return {0.0f,1.0f};
		return {x/len,y/len};
	}
}
