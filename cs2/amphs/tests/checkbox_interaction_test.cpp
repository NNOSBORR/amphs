#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <iostream>
using Microsoft::WRL::ComPtr;
static void require(bool ok,const char* msg) { if(!ok){std::cerr<<msg<<'\n';std::exit(1);} }
int main() {
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> graphics;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&graphics)),"WARP");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=640;desc.Height=400;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Target");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV");
    graphics->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{0,0,640,400,0,1};graphics->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),graphics.Get()),"xdraw");
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);require(font!=nullptr,"Font");
    auto& c=xui::ctx();
    c.style.checkbox_bg={17,20,28,255};c.style.checkbox_border={140,148,170,110};c.style.checkbox_rounding=2;
    c.style.checkbox_mark={137,159,231,255};c.style.text_dim={139,148,171,255};
    xui::setting box{},skeleton{},long_label{},inside{};xui::rect row{};bool popup_open=false;
    constexpr float panel_x=40,panel_y=40,panel_w=260;
    auto frame=[&](float x=0,float y=0,bool click=false,bool right=false,float clip_top=40) {
        const float clear[]{.035f,.04f,.055f,1};graphics->ClearRenderTargetView(rtv.Get(),clear);
        xdraw::begin_frame(true);xdraw::push_font(font);c.input={};c.input.mouse_x=x;c.input.mouse_y=y;
        c.input.mouse_clicked=click;c.input.mouse_down=click;c.input.rmb_clicked=right;
        xui::begin();
        xui::window_state w{};w.bounds={panel_x,panel_y,panel_w,300};w.cursor_x=w.cursor_y=10;c.windows.push_back(w);
        auto& dl=xui::draw::current();dl.push_clip(panel_x,clip_top,panel_w,340-clip_top);
        dl.rect_filled(panel_x,panel_y,panel_w,300,{17,20,28,255},xdraw::corner_radius{3});
        xui::checkbox("box",box);row=c.windows.back().last_item;row.x+=panel_x;row.y+=panel_y;
        popup_open=xui::begin_popup("##box_settings",220);
        if(popup_open){xui::checkbox("outline",inside);xui::end_popup();}
        xui::checkbox("skeleton",skeleton);
        if(xui::begin_popup("##skeleton_settings",220))xui::end_popup();
        xui::checkbox("Very long setting label that must stop before the controls",long_label);
        if(xui::begin_popup("##long_settings",220))xui::end_popup();
        dl.pop_clip();xui::end();xdraw::pop_font();xdraw::end_frame();
    };
    frame();
    const float cy=row.y+8;
    const float check_x=panel_x+panel_w-c.style.window_pad_x-22-6-16;
    const float capsule_x=panel_x+panel_w-c.style.window_pad_x-11;
    frame(row.x+5,cy,true);require(box.value && box.armed && !popup_open,"Name must toggle without opening popup");
    frame();frame(check_x+8,cy,true);require(!box.value && !box.armed && !popup_open,"Trailing checkbox must toggle without popup");
    frame();frame(check_x+19,cy,true);require(!box.value && !popup_open,"Gap must not activate controls");
    frame();frame(row.x+5,cy,true,false,cy+5);require(!box.value,"Clipped label cannot toggle");
    // Key badges keep their own click target between name and checkbox.
    box.bind.key=VK_F1;frame();const auto name_width=xdraw::measure_text("box",font).first;
    frame(row.x+name_width+7,cy,true);require(!box.value && xui::binds::listening_id()!=0,"Badge click must listen without toggling");
    xui::binds::clear_all();box.bind.key=0;frame();
    // Save the actual renderer output with one enabled and two disabled boxes.
    frame(row.x+5,cy+row.h+c.style.item_spacing_y,true);
    require(skeleton.value && skeleton.armed,"Neighbor label must activate only its own checkbox");
    for(int i=0;i<25;++i){frame();Sleep(8);}
    require(xui::anim::get(xui::make_id("skeleton"))>.7f,"Enabled checkbox animation must reach a visible state");
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback");graphics->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE m{};require(SUCCEEDED(graphics->Map(readback.Get(),0,D3D11_MAP_READ,0,&m)),"Map");
    const auto* edge=static_cast<const unsigned char*>(m.pData)+int(cy)*m.RowPitch+int(check_x)*4;
    require(edge[0]>35 && edge[1]>35,"Unchecked border must be visible against the card");
    std::ofstream raw("checkbox_preview.rgba",std::ios::binary);
    for(int y=0;y<400;++y)raw.write(static_cast<const char*>(m.pData)+y*m.RowPitch,640*4);
    graphics->Unmap(readback.Get(),0);
    frame(capsule_x,cy,true);require(popup_open && !box.value,"Capsule must open settings without toggling");
    frame();frame(row.x+5,cy,true);require(!box.value,"Open popup must block underlying toggles");
    xui::overlays::close_all();
    for(int i=0;i<35;++i){frame();Sleep(8);}
    frame(check_x+8,cy,false,true);
    require(xui::overlays::is_open(xui::make_id("box")+200),"Right click on trailing checkbox must open binds");
    std::cout<<"PASS: production checkbox names, trailing boxes, capsule isolation, clipping, badges, overlay blocking and visible border\n";
}
