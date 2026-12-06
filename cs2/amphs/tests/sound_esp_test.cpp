#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/esp/sound_esp.hpp>
#include <core/features/esp/footstep_native.hpp>
#include <core/features/movement/recorder_format.hpp>
#include <iostream>
#include <fstream>
#include <limits>

static void require(bool ok,const char* message) { if(!ok) { std::cerr<<message<<'\n';std::exit(1); } }
#include "sound_delivery_test.hpp"
int main() {
    using namespace features::esp::sound_detail;
    const auto now=clock::now();
    std::ifstream native_file("native_footstep.bin",std::ios::binary);
    std::vector<std::uint8_t> native_bytes((std::istreambuf_iterator<char>(native_file)),{});
    require(native::compatible(native_bytes),"Installed client must match the guarded post-audio hook and contact-point ABI");
    for(auto offset:{std::size_t(0xa9),std::size_t(0x599),std::size_t(0x619),native::submit_offset,native::hook_offset}) {
        auto changed=native_bytes;changed[offset]^=0xff;
        require(!native::compatible(changed),"Changed native instructions must disable the hook safely");
    }
    require(!native::compatible({}),"Truncated native layout must fail closed");
    const mark emitted{1,{10,20,30},{0,0,1},now};
    for(auto fraction:{1.0f,std::numeric_limits<float>::quiet_NaN()}) {
        const auto retained=ground_mark(emitted,{999,999,999},{0,0,1},fraction,false);
        require(retained.origin.x==10 && retained.origin.y==20 && retained.origin.z==31,"Missing floor must retain the emitted footstep at its contact position");
    }
    const auto solid=ground_mark(emitted,{999,999,999},{0,0,1},0,true);
    require(solid.origin.z==31,"All-solid traces must retain real footsteps");
    const auto grounded=ground_mark(emitted,{10,20,25},{0,.6f,.8f},.5f,false);
    require(std::abs(grounded.origin.z-25.8f)<.001f && grounded.normal.y==.6f,"Valid floor aligns the mark to its plane");
    history h;
    h.sync(10,2);
    h.push({1,{10,20,0},{0,0,1},now},true);
    h.push({1,{20,20,0},{0,0,1},now+std::chrono::milliseconds(20)},true);
    require(h.marks.size()==1,"Duplicate events must not add marks");
    h.push({1,{30,20,0},{0,0,1},now+std::chrono::milliseconds(300)},true);
    h.push({2,{40,20,0},{0,0,1},now+std::chrono::milliseconds(400)},true);
    require(h.marks.size()==3 && h.marks[0].origin.x==10,"Trail must retain fixed footstep positions");
    h.prune(now+std::chrono::milliseconds(500),false);
    require(h.marks.size()==2 && h.marks[0].origin.x==30,"Turning trail off keeps the latest step per enemy");
    h.erase(1);require(h.marks.size()==1 && h.marks[0].source==2,"Death removes only that enemy");
    h.sync(11,2);require(h.marks.empty(),"Observer changes clear history");
    for(std::uintptr_t i=1;i<=400;++i) h.push({i,{0,0,0},{0,0,1},now},true);
    require(h.marks.size()==capacity,"History must stay bounded under event bursts");
    h.prune(now+std::chrono::seconds(2),true);require(h.marks.empty(),"Stopped enemies must fade out");
    h.push({1,{NAN,0,0},{0,0,1},now},true);require(h.marks.empty(),"Reject invalid coordinates");
    h.push({1,{0,0,0},{0,0,1},now},true);h.sync(11,3);require(h.marks.empty(),"Team changes clear history");
    require(radius(NAN)==24 && radius(-20)==4 && radius(500)==100,"Clamp malformed config radii");
    const mark slope{1,{0,0,0},{0,.6f,.8f},now};
    for(int i=0;i<64;++i) {
        const auto p=ring_point(slope,24,6.2831853f*i/64);
        require(std::abs(p.y*.6f+p.z*.8f)<.001f,"Circle must stay in the ground plane");
        require(std::abs(std::sqrt(p.x*p.x+p.y*p.y+p.z*p.z)-24)<.001f,"Radius must remain constant on slopes");
    }
    config::initialize();
    auto& cfg=settings::g_esp.m_player.m_sound;
    cfg.enabled.value=true;cfg.trail.value=true;cfg.glow.value=false;cfg.radius.value=57;cfg.color.value={12,34,56,78};
    const auto saved=config::to_json();
    cfg.enabled.value=false;cfg.trail.value=false;cfg.glow.value=true;cfg.radius.value=4;cfg.color.value={1,2,3,4};
    require(config::from_json(saved),"Config reload failed");
    require(cfg.enabled.value && cfg.trail.value && !cfg.glow.value && cfg.radius.value==57 && cfg.color.value.a==78 && cfg.color.value.r==12,"All sound settings must persist");

    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP init failed");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=640;desc.Height=480;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Target failed");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV failed");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT viewport{0,0,640,480,0,1};context->RSSetViewports(1,&viewport);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw init failed");
    xdraw::set_viewport_size(640,480);
    run_sound_delivery_test();
    xdraw::begin_frame(false);
    auto& dl=xdraw::get(xdraw::layer::bottom);auto& glow=xdraw::get_glow(xdraw::layer::bottom);
    dl.rect_filled(0,0,640,480,{16,19,25,255});
    const float matrix[4][4]={{.006f,0,0,0},{0,.004f,.01f,0},{0,0,1,0},{0,0,0,1}};
    const mark flat{1,{-75,0,0},{0,0,1},now};
    draw_ring(dl,&glow,flat,matrix,640,480,24,{130,153,230,255},now);
    require(!glow.vertices.empty(),"Glow must emit geometry");
    const auto glow_count=glow.vertices.size();
    draw_ring(dl,nullptr,{2,{50,0,0},{0,0,1},now},matrix,640,480,40,{70,230,140,255},now);
    require(glow.vertices.size()==glow_count,"Glow off must not add bloom");
    for(int i=0;i<4;++i) draw_ring(dl,&glow,{3,{-60.0f+i*35,110,0},{0,0,1},now-std::chrono::milliseconds(900-i*200)},matrix,640,480,15,{230,160,90,255},now);
    const auto count=dl.vertices.size();
    draw_ring(dl,&glow,flat,matrix,640,480,24,{255,255,255,255},now+std::chrono::seconds(2));
    require(dl.vertices.size()==count,"Expired marks must emit no geometry");
    const float behind[4][4]={{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,-1}};
    draw_ring(dl,&glow,flat,behind,640,480,24,{255,255,255,255},now);
    require(dl.vertices.size()==count,"Behind-camera ring must emit no geometry");
    xdraw::end_frame();
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback failed");
    context->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Map failed");
    std::ofstream raw("sound_esp.rgba",std::ios::binary);int pixels=0;
    for(int y=0;y<480;++y) {
        auto* row=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch;
        raw.write(reinterpret_cast<const char*>(row),640*4);
        for(int x=0;x<640;++x) pixels+=row[x*4]>65 || row[x*4+1]>65 || row[x*4+2]>65;
    }
    context->Unmap(readback.Get(),0);require(pixels>500,"Circles must actually render");
    std::cout<<"PASS: installed native ABI guard, changed-code rejection, failed-floor retention, trail, deduplication, death/observer/team cleanup, capacity, expiration, slope geometry, config persistence and WARP circle/glow rendering\n";
}
