#include <pch/pch.hpp>
#include <core/settings.hpp>
#include <core/features/features.hpp>
#include <core/rendering/rendering.hpp>
#include <core/resources/fonts/inter.hpp>
#include <iostream>
#include <fstream>
#include <limits>
void require(bool ok,const char* text){if(!ok){std::cerr<<text<<'\n';std::exit(1);}}
#include "ammo_under_test.inc"
int main(){
    namespace ammo=features::esp::ammo_bar;
    int reads=0;
    auto reader=[&](std::uintptr_t address)->std::optional<int>{++reads;if(address==0x1020)return 7;if(address==0x2040)return 30;return {};};
    require(ammo::read(0x1000,0x2000,0x20,0x40,reader)==std::pair{7,30},"Exact weapon clip and VData capacity");
    require(ammo::read(0x1000,0x2000,0,0x40,reader)==std::pair{-1,0} && reads==2,"Missing schema cannot read a vtable as ammo");
    require(ammo::read(0x3000,0x2000,0x20,0x40,reader)==std::pair{-1,30},"Unreadable clip stays unavailable, not empty");
    require(!ammo::valid(-1,30) && !ammo::valid(2,0) && !ammo::valid(2,100000) && ammo::valid(0,30),"No-magazine/invalid values excluded, empty magazine supported");
    ammo::animation anim;
    require(std::abs(anim.update(7,30,1,2,0)-7.f/30)<.001f,"First partially loaded weapon snaps immediately");
    require(std::abs(anim.update(2,30,1,3,.01f)-2.f/30)<.001f,"Switching weapons resets animation");
    for(float dt:{.001f,.016f,.05f,.1f,.25f,.5f,2.f,std::numeric_limits<float>::quiet_NaN()})
        for(int i=0;i<300;++i){auto v=anim.update(i%31,30,1,3,dt);require(std::isfinite(v)&&v>=0&&v<=1,"Frame stalls never explode or hide the bar");}
    require(anim.update(30,30,1,3,.01f)==1,"Reload/full magazine fills immediately");
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=800;desc.Height=400;desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11RenderTargetView> target;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&texture)) && SUCCEEDED(device->CreateRenderTargetView(texture.Get(),nullptr,&target)),"Render target");
    context->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{0,0,800,400,0,1};context->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw");xdraw::set_viewport_size(800,400);
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);require(font!=nullptr,"Font");
    rendering::g_fonts.smallest_pixel7[rendering::fonts::size::normal]=font;
    const float clear[]{.035f,.035f,.045f,1};context->ClearRenderTargetView(target.Get(),clear);
    xdraw::begin_frame(true);xdraw::push_font(font);auto& dl=xdraw::get();
    using overlay=features::esp::player::test_overlay;
    overlay renderer;overlay::info info{};info.controller=1;info.pawn=2;info.health=72;info.weapon.ptr=3;info.weapon.vdata=4;info.weapon.max_ammo=30;info.weapon.ammo=7;
    settings::esp::player::overlay::ammo_bar cfg;cfg.full_color.value={40,200,255,255};cfg.low_color.value={100,80,240,255};
    cfg.outline_setting.value=true;cfg.show_value.value=true;cfg.gradient.value=true;
    systems::bounds::data bounds{};bounds.valid=true;bounds.min={90,100};bounds.max={210,290};
    overlay::draw_offsets offsets{};settings::esp::player::overlay::health_bar hp;
    renderer.add_health_bar(dl,bounds,info,hp,offsets);
    auto before=dl.vertices.size();renderer.add_ammo_bar(dl,bounds,info,cfg,offsets);
    float left=FLT_MAX,right=-FLT_MAX;
    for(auto i=before;i<dl.vertices.size();++i) {
        const auto& v=dl.vertices[i];
        if(v.col==static_cast<std::uint32_t>(cfg.full_color.value) || v.col==static_cast<std::uint32_t>(cfg.low_color.value)) {left=std::min(left,v.pos[0]);right=std::max(right,v.pos[0]);}
    }
    require(std::abs(right-left-28.f)<.01f,"First ammo draw must show exactly 7/30 even when health initialized first");
    require(offsets.bottom>15,"Ammo value reserves space before weapon label");
    dl.clear();
    for(int p=0;p<3;++p){
        info.controller=10+p;info.weapon.ammo=p==0?0:p==1?15:30;
        bounds.min={90.f+p*250,100};bounds.max={210.f+p*250,290};
        dl.rect(bounds.min.x,bounds.min.y,120,190,{180,180,180,255});
        dl.text(bounds.min.x,40,p==0?"Empty / left":p==1?"15/30 / top":"Full / bottom",{255,255,255,255});
        cfg.position.value=static_cast<decltype(cfg.position.value)>(p);offsets={};
        renderer.add_ammo_bar(dl,bounds,info,cfg,offsets);
        require((p==0?offsets.left:p==1?offsets.top:offsets.bottom)>0,"All positions consume their own layout margin");
    }
    before=dl.vertices.size();info.weapon.ammo=-1;offsets={};renderer.add_ammo_bar(dl,bounds,info,cfg,offsets);
    require(before==dl.vertices.size() && offsets.bottom==0,"Unknown ammo emits no misleading empty bar");
    xdraw::pop_font();xdraw::end_frame();
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Texture2D> readback;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback");context->CopyResource(readback.Get(),texture.Get());D3D11_MAPPED_SUBRESOURCE map{};
    require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&map)),"Map");std::ofstream raw("ammo_bar.rgba",std::ios::binary);
    for(int y=0;y<400;++y)raw.write(static_cast<const char*>(map.pData)+y*map.RowPitch,800*4);context->Unmap(readback.Get(),0);
    std::cout<<"PASS: ammo read failures, independent initialization, weapon switch, empty/full/reload, 2400 stall updates, positions and value spacing; production WARP render\n";
}
