#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <utilities/media/media.hpp>
#include "../rendering.hpp"
#include "../music_card.hpp"

namespace rendering {
namespace {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> music_cover;
    std::uint64_t art_revision{}, art_identity{};
    bool prev_down{}, dragging{};
    float grab_x{},grab_y{};
}
void widgets::shutdown_music() {
    media::shutdown(); music_cover.Reset(); art_revision=art_identity=0; dragging=false;
}
void widgets::music(xdraw::draw_list& dl) {
    auto& cfg=settings::g_misc.m_hud.m_music;
    const auto& track=media::poll(cfg.enabled.value,cfg.source.value==1?"spotify":cfg.source.value==2?"browser":"");
    const auto& input=xui::ctx().input;
    const bool pressed=input.mouse_down&&!prev_down;
    prev_down=input.mouse_down;
    if(!cfg.enabled.value) { music_cover.Reset(); art_revision=art_identity=0; dragging=false; return; }
    if(!track.available||!track.has_art) {music_cover.Reset();art_revision=art_identity=0;}
    else if(art_revision!=track.art_revision || art_identity!=track.identity) {
        music_cover.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=desc.Height=media::cover_size;desc.MipLevels=desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
        desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{track.cover,media::cover_size*4,0};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if(auto device=xdraw::device();device && SUCCEEDED(device->CreateTexture2D(&desc,&data,&texture)))
            device->CreateShaderResourceView(texture.Get(),nullptr,&music_cover);
        art_revision=track.art_revision;art_identity=track.identity;
    }
    const auto [sw,sh]=xdraw::viewport_size();
    if(sw<=0||sh<=0)return;
    float x=cfg.pos_x.value<0?sw-music_card::width-12:cfg.pos_x.value*sw;
    float y=cfg.pos_y.value<0?56:cfg.pos_y.value*sh;
    x=std::clamp(x,0.f,std::max(0.f,sw-music_card::width));
    y=std::clamp(y,0.f,std::max(0.f,sh-music_card::height));
    const bool can_input=g_menu.is_open()&&!xui::ctx().overlay_blocking();
    if(!input.mouse_down||!can_input)dragging=false;
    // colisao com os outros widgets do HUD antes do hit test: botoes e arrasto
    // usam a posicao em que o card esta desenhado
    if(!dragging) hud_resolve(xui::fnv1a("hud_music"),music_card::width,music_card::height,false,x,y);
    if(can_input&&pressed&&!g_menu.covers(input.mouse_x,input.mouse_y)) {
        const auto action=music_card::hit(x,y,input.mouse_x,input.mouse_y,track);
        if(action!=media::command::none)media::send(action,track.identity);
        // Controls and disabled buttons never start dragging. Grab the cover/title.
        else if(input.mouse_x>=x&&input.mouse_x<x+music_card::width&&input.mouse_y>=y&&input.mouse_y<y+music_card::height &&
            !(input.mouse_x>=x+202&&input.mouse_y>=y+38)) {
            dragging=true;grab_x=input.mouse_x-x;grab_y=input.mouse_y-y;
        }
    }
    if(dragging) {
        x=std::clamp(input.mouse_x-grab_x,0.f,std::max(0.f,sw-music_card::width));
        y=std::clamp(input.mouse_y-grab_y,0.f,std::max(0.f,sh-music_card::height));
        hud_snap(xui::fnv1a("hud_music"),music_card::width,music_card::height,x,y);
        x=std::clamp(x,0.f,std::max(0.f,sw-music_card::width));
        y=std::clamp(y,0.f,std::max(0.f,sh-music_card::height));
        cfg.pos_x=x/sw;cfg.pos_y=y/sh;
        hud_resolve(xui::fnv1a("hud_music"),music_card::width,music_card::height,true,x,y);
    }
    music_card::draw(dl,x,y,track,music_cover.Get());
    if(dragging)dl.rect(x,y,music_card::width,music_card::height,xui::ctx().style.accent,xdraw::corner_radius{7});
}
}
