#pragma once
#include <external/xdraw/xdraw.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>

namespace features::misc::velocity_chart {
inline void draw_counter(xdraw::draw_list& list,float speed,float center,float bottom,bool chart,
    xdraw::color color,xdraw::font* font) {
    if (!std::isfinite(speed)) return;
    char value[32]{};std::snprintf(value,sizeof(value),"%.0f u/s",speed);
    const auto [width,height]=xdraw::measure_text(value,font);
    list.text(std::floor(center-width*.5f),std::floor(chart?bottom+9.f:bottom-height),
        value,color,xdraw::text_style::shadowed,font);
}
// Shared by the live HUD and the offscreen visual check.
inline void draw(xdraw::draw_list& list, std::span<const float> samples,
    float x, float y, float width, float height, float scale, xdraw::color start, xdraw::color end)
{
    if(samples.size()<2 || width<=0 || height<=0 || !std::isfinite(scale) || scale<=0) return;
    const float baseline=y+height;
    list.line(x,baseline,x+width,baseline,{195,192,210,65},1.0f,false);
    std::vector<float> points;
    std::vector<xdraw::color> colors;
    points.reserve(samples.size()*2); colors.reserve(samples.size());
    for(std::size_t i=0;i<samples.size();++i) {
        const float t=static_cast<float>(i)/(samples.size()-1);
        const float speed=std::isfinite(samples[i])?std::clamp(samples[i],0.0f,scale):0;
        points.push_back(x+width*t); points.push_back(baseline-height*speed/scale);
        const auto blend=[&](int a,int b){return static_cast<std::uint8_t>(a+(b-a)*t);};
        colors.push_back({blend(start.r,end.r),blend(start.g,end.g),blend(start.b,end.b),blend(start.a,end.a)});
    }
    // Anti-aliased line, with no bars or opaque area under the curve.
    list.polyline_gradient(points,colors,false,1.35f,true);
    const float tip_y=points.back();
    list.circle_filled(x+width,tip_y,1.75f,end,12);
    char value[24]{};
    std::snprintf(value,sizeof(value),"%.0f",std::isfinite(samples.back())?samples.back():0.0f);
    const auto [tw,th]=xdraw::measure_text(value);
    const float tag_x=std::floor(x+width-tw*.5f-4),tag_y=std::floor(tip_y-th-9);
    list.rect_filled(tag_x,tag_y,tw+8,th+4,{14,15,20,215},xdraw::corner_radius{2});
    list.text(tag_x+4,tag_y+2,value,{235,236,242,255},xdraw::text_style::shadowed);
}
}
