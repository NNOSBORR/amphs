#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/settings.hpp>
#include <core/features/changer/random_loadout.hpp>
#include <fstream>
#include <iostream>
namespace features::changer::random_loadout {
void request(){} void cancel(){} bool active(){return false;} std::string status(){return {};}
}
namespace features::changer::equipment {
std::size_t owned_count(){return 12;} void clear_owned(){}
}
void amphs_box_bg(xdraw::draw_list&,std::uintptr_t,float,float,float,float,float){}
static void require(bool ok,const char* text){if(!ok){std::cerr<<text;std::exit(1);}}
#include "overlay.inc"
int main() {
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP init failed");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=420;desc.Height=640;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"target failed");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV failed");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT vp{0,0,420,640,0,1};context->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw init failed");
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);
    require(font!=nullptr,"font failed");
    auto& c=xui::ctx();
    const xui::rect dice{60,460,44,32},gear{112,460,44,32};
    auto press=[&](float x,float y) {
        c.input={};c.input.mouse_x=x;c.input.mouse_y=y;
        c.input.mouse_down=c.input.mouse_clicked=true;c.active_window=99;
        return random_footer_input(dice,gear);
    };
    require(press(61,461)==random_footer_action::randomize,"Dice edge must activate");
    require(c.active_window==xui::null_id,"Dice must cancel window dragging");
    c.input.mouse_clicked=false;c.active_window=99;
    require(random_footer_input(dice,gear)==random_footer_action::none && c.active_window==xui::null_id,"Holding must neither repeat nor drag the window");
    c.input.mouse_down=false;random_footer_input(dice,gear);
    require(c.active_slider==xui::null_id,"Release frees footer capture");
    require(press(155,491)==random_footer_action::preferences,"Gear bottom edge must activate");
    c.input.mouse_clicked=c.input.mouse_down=false;random_footer_input(dice,gear);
    require(press(108,476)==random_footer_action::none,"Gap must not trigger either button");
    c.input={};c.active_window=xui::null_id;
    random_loadout_overlay popup(123,{34,28,352,572});
    // The footer gear can be to the left of the right-aligned popup.
    // Exercise the same opening click that xui::end forwards to new overlays.
    xui::input_state opening{};
    opening.mouse_x=18.f; opening.mouse_y=470.f;
    opening.mouse_down=opening.mouse_clicked=true;
    popup.process_input(opening);
    require(!popup.is_closing(),"The gear's opening click must not immediately dismiss its popup");
    const float clear[]{.045f,.05f,.065f,1};
    for(int frame=0;frame<45;++frame) {
        context->ClearRenderTargetView(rtv.Get(),clear);
        xdraw::begin_frame(true);xdraw::push_font(font);c.input={};xui::begin();
        popup.render(c.style,c.input);
        xui::end();xdraw::pop_font();xdraw::end_frame();Sleep(16);
    }
    xui::input_state outside{};outside.mouse_x=5;outside.mouse_y=5;outside.mouse_clicked=true;
    popup.process_input(outside);
    require(popup.is_closing(),"A later outside click must still dismiss the popup");

    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"readback failed");
    context->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"map failed");
    std::ofstream raw("random_ui.rgba",std::ios::binary);
    for(int y=0;y<640;++y) raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,420*4);
    std::size_t visible{};
    for(int y=0;y<640;++y) for(int x=0;x<420;++x) {
        const auto* pixel=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch+x*4;
        visible += pixel[0]>80 && pixel[1]>80 && pixel[2]>80;
    }
    require(visible>1000,"Overlay must contain visible controls, not an unadvanced opening animation");
    context->Unmap(readback.Get(),0);
    std::cout<<"PASS: production preferences overlay rendered on WARP\n";
}
