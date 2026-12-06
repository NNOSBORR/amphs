#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/settings.hpp>
#include <core/features/changer/random_loadout.hpp>
#include <core/features/world/world.hpp>
// Rendering effects are outside this UI fixture; use the production API.
namespace features::world { inline screen_fx g_screen_fx{}; void screen_fx::fire_movement(int) {} }
#include <fstream>
#include <iostream>
#define private public
#include <core/rendering/rendering.hpp>
#undef private
static std::unordered_map<std::string,xui::rect> nav_bounds;
void rendering::menu::draw_top_bar(float) {
    auto& dl=xdraw::get(xdraw::layer::middle);
    const auto& input=xui::ctx().input;
    constexpr float wx=20,wy=20,wh=510,sidebar=164,left=204,sub_y=65,sub_cy=sub_y+tokens::subrow_h*.5f;
    constexpr float view_y=sub_y+tokens::subrow_h,view_cy=view_y+tokens::subrow_h*.5f;
    constexpr bool normal_interactive=true;
#include "movement_nav.inc"
}
#include "movement_icon.inc"
void amphs_box_bg(xdraw::draw_list&,std::uintptr_t,float,float,float,float,float){}
static void require(bool ok,const char* text){if(!ok){std::cerr<<text;std::exit(1);}}
namespace detail {
constexpr const char* sound_types[]={"shop click","home click","bell","killcard","bullet casing","coin pickup","item drop","popcan","key press","custom"};
constexpr int k_sound_type_count=10;
#include "movement_screen_styles.inc"
void draw_custom_sound_picker(config::str&,std::string_view,std::string_view,float){}
}
struct event_bounds {xui::rect opener{},volume{};std::uintptr_t id{};};
static std::unordered_map<std::string,event_bounds> bounds;
static void capture_row(const char* label,const char* id) {
    const auto& c=xui::ctx();const auto& w=c.windows.back();
    bounds[label].opener={std::floor(w.bounds.x+w.bounds.w-c.style.window_pad_x-22),
        std::floor(w.bounds.y+w.last_item.y+(w.last_item.h-22)*.5f),22,22};
    bounds[label].id=xui::make_id(id);
}
static void capture_volume(const char* label) {
    const auto& w=xui::ctx().windows.back();auto rect=w.last_item;
    rect.x+=w.bounds.x;rect.y+=w.bounds.y;bounds[label].volume=rect;
}
static void draw_movement() {
const int subtab=0;
const float wx=20,wy=20,content_x=30,body_y=60,col_w=256,right_x=310,body_h=440;
xui::layout::set_cursor(content_x-wx,body_y-wy);
#include "movement_ui.inc"
}
int main() {
    config::initialize(); // production blank profile intentionally clears default keys
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP init failed");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=600;desc.Height=540;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"target failed");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV failed");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT vp{0,0,600,540,0,1};context->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw init failed");
    xdraw::set_viewport_size(600,540);
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);
    require(font!=nullptr,"font failed");
    auto& c=xui::ctx();
    auto& logs=settings::g_movement.m_events;
    logs.edge.enabled.value=true;logs.edge.sound.value=true;logs.edge.visual.value=true;
    const float clear[]{.035f,.04f,.05f,1};
    const auto frame=[&](float mx=0,float my=0,bool down=false,bool clicked=false,bool released=false) {
        context->ClearRenderTargetView(rtv.Get(),clear);
        xdraw::begin_frame(true);xdraw::push_font(font);c.input={};
        // Use the same queued input boundary as the game; begin() drains it.
        const auto pointer=MAKELPARAM(static_cast<short>(mx),static_cast<short>(my));
        xui::wndproc(WM_MOUSEMOVE,down?MK_LBUTTON:0,pointer);
        if(clicked)xui::wndproc(WM_LBUTTONDOWN,MK_LBUTTON,pointer);
        if(released)xui::wndproc(WM_LBUTTONUP,0,pointer);
        xui::begin();
        c.input.prev_mouse_x=mx;c.input.prev_mouse_y=my;
        float x=20,y=20,w=560,h=510;
        if(xui::begin_window("Movement",x,y,w,h)) {draw_movement();xui::end_window();}
        xui::end();xdraw::pop_font();xdraw::end_frame();Sleep(16);
    };
    rendering::menu nav_menu;
    auto& runner=nav_menu.m_textures.tabs[7];
    runner.resource=xdraw::load_svg(tab_movement,1.f,&runner.width,&runner.height);
    require(runner.resource!=nullptr,"Runner SVG renders");
    const auto nav_frame=[&](const xui::rect* click=nullptr) {
        context->ClearRenderTargetView(rtv.Get(),clear);
        xdraw::begin_frame(true);xdraw::push_font(font);c.input={};xui::begin();
        if(click) {c.input.mouse_x=click->center_x();c.input.mouse_y=click->center_y();c.input.mouse_clicked=true;}
        nav_menu.draw_top_bar(560);
        xui::end();xdraw::pop_font();xdraw::end_frame();
    };
    {
        nav_frame();
        require(nav_bounds["List"].y<nav_bounds["Movement"].y && nav_bounds["Movement"].y<nav_bounds["Misc"].y,
            "Movement is between List and Misc");
        nav_frame(&nav_bounds["Movement"]);
        require(nav_menu.m_tab==static_cast<int>(rendering::menu::tab::movement) && nav_menu.m_subtab==0,"Sidebar opens Movement controls");
        nav_frame(&nav_bounds["Movement Record"]);
        require(nav_menu.m_subtab==1,"Record subtab opens independently");
        nav_frame(&nav_bounds["Misc"]);
        require(nav_menu.m_tab==static_cast<int>(rendering::menu::tab::misc) && nav_menu.m_subtab==0,"Misc starts at Other after extraction");
        require(std::string(rendering::menu::k_subtab_defs[nav_menu.m_tab].names[0])=="other","Misc header matches its first page");
    }
    logs.pixel.sound.value=logs.jump.sound.value=true;
    logs.pixel.visual.value=logs.jump.visual.value=true;
    logs.pixel.volume=12.f;logs.edge.volume=34.f;logs.jump.volume=56.f;
    for(int i=0;i<30;++i) frame();
    const char* labels[]={"Pixel Surf","Edge Bug","Jump Bug"};
    settings::movement::event_feedback* outputs[]={&logs.pixel,&logs.edge,&logs.jump};
    for(int event=0;event<3;++event) {
        const auto opener=bounds[labels[event]].opener;
        frame(opener.x+11,opener.y+11,true,true);
        require(xui::overlays::is_open(bounds[labels[event]].id),"Event opener must remain open on its creation click");
        frame(opener.x+11,opener.y+11,false,false,true);
        for(int i=0;i<30;++i) frame();
        const auto volume=bounds[labels[event]].volume;
        require(volume.w>100 && volume.x>=0 && volume.x+volume.w<=600 && volume.y>=0 && volume.y+volume.h<540,"Volume belongs to a visible popup");
        const float before[3]={outputs[0]->volume.value,outputs[1]->volume.value,outputs[2]->volume.value};
        frame(volume.x+volume.w*.7f,volume.y+volume.h-6,true,true);
        require(outputs[event]->volume.value>60,"Popup volume slider must respond");
        for(int other=0;other<3;++other) if(other!=event)
            require(outputs[other]->volume.value==before[other],"Popup changes must remain local to its event");
        frame(0,0,false,false,true);frame(590,530,true,true);frame(590,530,false,false,true);
        for(int i=0;i<30;++i)frame();
        require(!xui::overlays::is_open(bounds[labels[event]].id),"Outside click must dismiss popup");
    }
    // Old shared style migrates to all events, then each persists separately.
    const auto key=[](const char* group,const char* name){char text[12]{};std::snprintf(text,sizeof(text),"%08x",config::detail::make_key(group,name));return std::string{text};};
    auto legacy=nlohmann::json{{"version",config::k_version},{"fields",{{key("movement events","volume"),53.f}}}};
    require(config::from_json(legacy),"Legacy config load");
    require(logs.pixel.volume.value==53 && logs.edge.volume.value==53 && logs.jump.volume.value==53,"Legacy shared volume migration");
    auto delta=nlohmann::json{{"v",config::k_version},{"f",{{key("movement events","volume"),44.f}}}};
    require(config::from_json_delta(delta),"Legacy shared-code load");
    require(logs.pixel.volume.value==44 && logs.edge.volume.value==44 && logs.jump.volume.value==44,"Legacy shared-code migration");
    logs.pixel.volume=12.f;logs.edge.volume=34.f;logs.jump.volume=56.f;
    settings::g_movement.edgebug_pos_x=.23f;settings::g_movement.edgebug_pos_y=.72f;
    const auto saved=config::to_json();
    settings::g_movement.edgebug_pos_x=settings::g_movement.edgebug_pos_y=-1.f;
    logs.pixel.volume=logs.edge.volume=logs.jump.volume=1.f;
    require(config::from_json(saved),"Per-event config reload");
    require(settings::g_movement.edgebug_pos_x.value==.23f && settings::g_movement.edgebug_pos_y.value==.72f,"Dragged Edge status position survives config reload");
    require(logs.pixel.volume.value==12 && logs.edge.volume.value==34 && logs.jump.volume.value==56,"Per-event roundtrip");
    // Removed numeric controls are ignored on load and omitted on save.
    auto old_edge=nlohmann::json{{"version",config::k_version},{"fields",{
        {key("movement","edgebug prediction ticks"),64},
        {key("movement","edgebug cooldown ticks"),64},
        {key("movement","edgebug slip tolerance"),4.f},
        {key("movement","edgebug readout offset"),396.f}}}};
    require(config::from_json(old_edge),"Old Edge configuration remains loadable");
    const auto cleaned=config::to_json();
    for(const char* name : {"edgebug prediction ticks","edgebug cooldown ticks","edgebug slip tolerance","edgebug readout offset"})
        require(!cleaned["fields"].contains(key("movement",name)),"Removed tuning must not persist");
    // Texture Bug fora do menu por hora (2026-10-04).
    settings::g_movement.edgebug.value=true;
    const auto opener=bounds["Edge assist"].opener;
    frame(opener.x+11,opener.y+11,true,true);frame(opener.x+11,opener.y+11,false,false,true);
    for(int i=0;i<30;++i) frame();
    require(xui::overlays::is_open(bounds["Edge assist"].id),"Simplified Edge popup opens");
    const auto indicator=bounds["Edge indicator"].volume,status=bounds["Edge status"].volume;
    require(indicator.w>100 && status.y>indicator.y && status.y+status.h<540,"Two visible Edge display controls");
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"readback failed");
    context->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"map failed");
    std::ofstream raw("movement_ui.rgba",std::ios::binary);
    for(int y=0;y<540;++y) raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,600*4);
    std::size_t visible{};
    for(int y=0;y<540;++y) for(int x=0;x<600;++x) {
        const auto* pixel=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch+x*4;
        visible += pixel[0]>80 && pixel[1]>80 && pixel[2]>80;
    }
    require(visible>1000,"Overlay must contain visible controls, not an unadvanced opening animation");
    context->Unmap(readback.Get(),0);
    std::cout<<"PASS: production navigation, runner SVG, sidebar safe modes, record subtab; popup open/edit/dismiss for all events, style isolation/migration/roundtrip, simplified Edge popup, obsolete config keys and Movement WARP render\n";
}
