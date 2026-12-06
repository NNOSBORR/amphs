#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/rendering/rendering.hpp>
#include <iostream>

static void require(bool ok,const char* message) {
    if(!ok) { std::cerr<<message<<'\n'; std::exit(1); }
}
int main() {
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP device failed");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=1280; desc.Height=720; desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count=1;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Render target failed");
    ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV failed");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT viewport{0,0,1280,720,0,1}; context->RSSetViewports(1,&viewport);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw init failed");
    rendering::g_fonts.initialize();
    desc.BindFlags=0; desc.Usage=D3D11_USAGE_STAGING; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback failed");
    auto& cfg=settings::g_esp.m_projectile.m_overlay.m_indicator.get_group(0);
    cfg.offscreen_radius_x.value=400; cfg.offscreen_size.value=18; cfg.timer.value=true;
    cfg.icon_color.value={255,255,255,255}; cfg.arc_color.value={255,255,255,255};
    cfg.background_color.value={12,12,18,220};
    for(bool glow_enabled:{false,true}) {
        cfg.glow.value=glow_enabled;
        const float clear[]{.15f,.18f,.22f,1}; context->ClearRenderTargetView(rtv.Get(),clear);
        xdraw::begin_frame();
        auto& list=xdraw::get(); auto& glow=xdraw::get_glow();
        // Reproduce the menu's still-active parent clip at the call site.
        list.push_clip(64,64,400,500); glow.push_clip(64,64,400,500);
        features::esp::projectile::g_overlay.draw_offscreen_preview(cfg,0,false);
        require(list.clip_stack.size()==1 && list.clip_stack.back().right==464,"Menu clip not restored");
        require(glow.clip_stack.size()==1 && glow.clip_stack.back().right==464,"Glow clip not restored");
        require(!list.commands.empty(),"Missing preview geometry");
        for(const auto& cmd:list.commands)
            require(cmd.has_scissor && cmd.scissor.left==0 && cmd.scissor.right==1280 &&
                cmd.scissor.top==0 && cmd.scissor.bottom==720,"Preview inherited menu scissor");
        list.pop_clip(); glow.pop_clip();
        xdraw::end_frame();
        context->CopyResource(readback.Get(),target.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Readback map failed");
        // Bright canister and arrow, outside the menu, with glow BOTH off and on.
        auto bright=[&](int x,int y) {
            const auto* p=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch+x*4;
            return p[0]>180 && p[1]>180 && p[2]>180;
        };
        require(bright(1040,356),"Smoke icon invisible outside menu");
        require(bright(1069,360),"Offscreen arrow invisible outside menu");
        context->Unmap(readback.Get(),0);
    }
    std::cout<<"PASS: real preview geometry, restored clips, WARP pixels outside menu with glow off/on\n";
}
