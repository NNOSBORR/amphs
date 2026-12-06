#include <pch/pch.hpp>
#include <external/xdraw/xui/xui.hpp>
#include <core/resources/fonts/inter.hpp>
#include <iostream>
#include <fstream>
#include <utilities/steam/avatar_cache.hpp>
#include <core/features/esp/player_label.hpp>
static int requests{}, handle=-1;
static unsigned dimension=4;
int steam::friends::get_medium_friend_avatar(std::uint64_t) { ++requests;return handle; }
bool steam::utils::get_image_size(int,std::uint32_t* w,std::uint32_t* h) { *w=*h=dimension;return true; }
bool steam::utils::get_image_rgba(int,std::uint8_t* p,int n) { for(int i=0;i<n;i+=4){p[i]=80;p[i+1]=150;p[i+2]=240;p[i+3]=255;}return true; }

static void require(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}

int main() {
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> graphics;
    require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &graphics)), "WARP init failed");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 640; desc.Height = 480; desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &target)), "Target failed");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &rtv)), "RTV failed");
    graphics->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    D3D11_VIEWPORT viewport{0, 0, 640, 480, 0, 1};
    graphics->RSSetViewports(1, &viewport);
    require(xdraw::initialize(device.Get(), graphics.Get()), "xdraw init failed");
    auto* font = xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}), 12);
    require(font != nullptr, "Font failed");


    steam::avatar_cache cache;
    auto now=std::chrono::steady_clock::now();
    require(!cache.get(0,now) && requests==0,"Bots must not request Steam images");
    require(!cache.get(1,now) && requests==1,"Pending image must return a placeholder");
    cache.get(1,now+std::chrono::milliseconds(100));require(requests==1,"Pending image must not be requested each frame");
    handle=1;
    auto* texture=cache.get(1,now+std::chrono::seconds(3));require(texture && requests==2,"Pending avatar must recover when Steam loads it");
    require(cache.get(1,now+std::chrono::seconds(4))==texture && requests==2,"Loaded avatar must reuse its texture");
    dimension=0;require(!cache.get(2,now+std::chrono::seconds(5)),"Zero image dimensions must be rejected");
    dimension=100000;require(!cache.get(3,now+std::chrono::seconds(6)),"Oversized image must be rejected before allocating pixels");
    dimension=4;
    xdraw::begin_frame(false);xdraw::push_font(font);
    auto& dl=xdraw::get();
    dl.rect_filled(0,0,640,480,{16,19,25,255});
    using features::esp::player_label::draw;
    auto count=dl.vertices.size();
    require(draw(dl,320,100,"",false,nullptr,{255,255,255,255})==0 && dl.vertices.size()==count,"Disabled label must emit nothing");
    float a=draw(dl,320,100,"player",true,texture,{255,255,255,255});
    float b=draw(dl,320,180,"player",true,nullptr,{255,255,255,255});
    require(a==b,"Pending image must not shift the name when it loads");
    require(draw(dl,320,260,"",true,texture,{255,255,255,255})==16,"Avatar must work with Name disabled");
    require(draw(dl,320,340,"player",false,nullptr,{255,255,255,255})>0,"Name must work with Avatar disabled");
    using features::esp::player_label::draw_warning;
    const xdraw::color warning{238,113,100,255};
    count=dl.vertices.size();
    require(draw_warning(dl,320,420,false,true,warning)==0 && dl.vertices.size()==count,"Warning toggle suppresses marked player");
    require(draw_warning(dl,320,420,true,false,warning)==0 && dl.vertices.size()==count,"Unmarked player never gets warning");
    require(draw_warning(dl,320,420,true,true,{238,113,100,0})==0 && dl.vertices.size()==count,"Transparent warning does not leave badge background");
    const float warning_height=draw_warning(dl,320,100-a,true,true,warning);
    require(warning_height>0 && dl.vertices.size()>count,"Warning stacks above name/avatar without overlap");
    require(draw_warning(dl,320,420,true,true,warning)==warning_height,"Warning works with Name and Avatar absent");
    cache.clear(); // queued commands must retain the texture until GPU submission
    xdraw::pop_font();xdraw::end_frame();
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback failed");
    graphics->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(graphics->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Map failed");
    std::ofstream raw("avatar_esp.rgba",std::ios::binary);
    int visible=0;
    for(int y=0;y<480;++y) {
        auto* row=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch;
        raw.write(reinterpret_cast<const char*>(row),640*4);
        for(int x=0;x<640;++x) visible+=row[x*4+2]>100;
    }
    require(visible>400,"Avatar and labels must actually render");
    graphics->Unmap(readback.Get(),0);
    std::cout<<"PASS: pending-avatar recovery, cache reuse, bounded images, Name/Avatar independence and WARP drawing after cache release\n";
}
