#pragma once
#include <utilities/media/protocol.hpp>
#include <external/xdraw/xui/xui.hpp>

namespace rendering::music_card {
    constexpr float width = 300.f, height = 76.f;
    inline xui::rect control(float x, float y, int index) { return {x + 202 + index * 29.f, y + 38, 26, 27}; }
    inline media::command hit(float x,float y,float mx,float my,const media::snapshot& track) {
        const bool enabled[]{track.previous,track.toggle,track.next};
        constexpr media::command actions[]{media::command::previous,media::command::toggle,media::command::next};
        for (int i=0;i<3;++i) {
            auto r=control(x,y,i);
            if(track.available && enabled[i] && mx>=r.x && mx<r.x+r.w && my>=r.y && my<r.y+r.h) return actions[i];
        }
        return media::command::none;
    }
    inline void draw(xdraw::draw_list& dl,float x,float y,const media::snapshot& track,ID3D11ShaderResourceView* cover) {
        const auto& s=xui::ctx().style;
        dl.rect_filled_blurred(x,y,width,height,xdraw::corner_radius{7});
        dl.rect_filled(x,y,width,height,s.window_bg,xdraw::corner_radius{7});
        dl.rect(x,y,width,height,s.child_border,xdraw::corner_radius{7});
        dl.rect_filled(x+10,y+10,56,56,s.child_bg,xdraw::corner_radius{4});
        if(cover && track.has_art) dl.image(x+10,y+10,56,56,cover);
        else {
            dl.line(x+31,y+26,x+31,y+47,s.accent,2);
            dl.line(x+31,y+26,x+45,y+23,s.accent,2);
            dl.line(x+45,y+23,x+45,y+43,s.accent,2);
            dl.circle_filled(x+28,y+47,4,s.accent);
            dl.circle_filled(x+42,y+43,4,s.accent);
        }
        // Clip long UTF-8 titles without changing or splitting their bytes.
        dl.push_clip(x+78,y+10,210,18);
        dl.text(x+78,y+11,track.available && track.title[0]?track.title:"Music player",s.text);
        dl.pop_clip();
        dl.push_clip(x+78,y+30,119,18);
        dl.text(x+78,y+31,track.available?(track.artist[0]?track.artist:"Now playing"):"No active media",s.text_dim);
        dl.pop_clip();
        const float fraction=track.duration>0?static_cast<float>(std::clamp(track.position/track.duration,0.0,1.0)):0.f;
        dl.rect_filled(x+78,y+59,114,3,s.child_bg,xdraw::corner_radius{1.5f});
        if(fraction>0)dl.rect_filled(x+78,y+59,114*fraction,3,s.accent,xdraw::corner_radius{1.5f});
        const bool enabled[]{track.previous,track.toggle,track.next};
        for(int i=0;i<3;++i) {
            auto r=control(x,y,i); auto col=enabled[i]&&track.available?s.text:s.text_dim;
            if(!enabled[i]||!track.available)col.a=90;
            const auto cx=r.x+13,cy=r.y+13;
            if(i==1 && track.playing) {
                dl.rect_filled(cx-4,cy-5,2.5f,10,col);dl.rect_filled(cx+1.5f,cy-5,2.5f,10,col);
            } else {
                const float dir=i==0?-1.f:1.f;
                const float pts[]{cx-3*dir,cy-5,cx+4*dir,cy,cx-3*dir,cy+5};
                dl.convex_filled(pts,col);
                if(i!=1)dl.line(cx+5*dir,cy-5,cx+5*dir,cy+5,col,1.5f);
            }
        }
    }
}
