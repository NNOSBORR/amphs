#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/features/misc/velocity_chart.hpp>
#include <core/features/esp/fire_contour.hpp>
#include <fstream>
#include <iostream>

static void require(bool ok,const char* msg) { if(!ok){std::cerr<<msg<<'\n';std::exit(1);} }
int main() {
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP init failed");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=1000;desc.Height=620;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"target failed");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV failed");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    D3D11_VIEWPORT vp{0,0,1000,620,0,1};context->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),context.Get()),"xdraw init failed");
    auto* font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);
    require(font!=nullptr,"font failed");
    const float clear[]{.08f,.09f,.115f,1};context->ClearRenderTargetView(rtv.Get(),clear);
    xdraw::begin_frame(false);xdraw::push_font(font);
    auto& list=xdraw::get();
    list.text(34,24,"VELOCITY / EFFECT AREAS - renderer preview",{218,220,228,255});
    list.text(34,58,"Velocity",{140,146,162,255});
    std::array<float,120> samples{};
    for(int i=0;i<120;++i) {
        if(i<10) samples[i]=140-i*14.0f;
        else if(i<34) samples[i]=0;
        else if(i<49) samples[i]=(i-34)*13.0f+std::sin(i*1.4f)*26;
        else if(i<94) samples[i]=190+std::sin(i*.15f)*18+std::sin(i*1.3f)*6;
        else if(i<108) samples[i]=std::max(0.0f,40.0f+std::sin(i*1.6f)*42);
        else samples[i]=(i-108)*16.4f;
    }
    features::misc::velocity_chart::draw(list,samples,350,108,280,64,300,{165,121,244,230},{102,215,164,230});
    auto* medium=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),20);
    auto* large=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),28);
    require(medium && large,"Counter fonts");
    features::misc::velocity_chart::draw_counter(list,250,130,172,true,{165,121,244,230},font);
    features::misc::velocity_chart::draw_counter(list,250,490,172,true,{165,121,244,230},medium);
    features::misc::velocity_chart::draw_counter(list,250,850,172,true,{165,121,244,230},large);
    require(xdraw::measure_text("250 u/s",large).second>xdraw::measure_text("250 u/s",medium).second
        && xdraw::measure_text("250 u/s",medium).second>xdraw::measure_text("250 u/s",font).second,"Counter size order");
    list.text(34,228,"Molotov",{140,146,162,255});
    list.text(540,228,"Smoke",{140,146,162,255});
    auto project=[](features::esp::fire_contour::point p,float cx,float cy) {
        return std::array<float,2>{cx+p.x*.9f+p.y*.2f,cy+p.y*.35f-p.z*.5f};
    };
    for(int y=280;y<500;y+=24) list.line(35,float(y),965,float(y),{150,150,165,9});
    namespace fc=features::esp::fire_contour;
    std::vector<fc::cell> cells;
    for(const auto& p:std::array<fc::point,7>{{{-80,0,0},{-30,-20,0},{25,-30,0},{70,-10,0},{80,40,0},{30,65,0},{-35,40,0}}})
        cells.push_back({p,p,{0,0,1},52});
    std::vector<std::array<fc::point,3>> fill;
    const auto ground=fc::ground_cells(cells,[](fc::point p,fc::point& normal){normal={0,0,1};return fc::point{p.x,p.y,1.5f};});
    const auto outline=fc::build(ground,&fill,12.0f);
    require(fill.size()<2000,"Fill geometry unexpectedly large");
    for(const auto& tri:fill) {
        const auto a=project(tri[0],270,370),b=project(tri[1],270,370),c=project(tri[2],270,370);
        list.triangle_filled(a[0],a[1],b[0],b[1],c[0],c[1],{235,104,147,42},false);
    }
    for(const auto& path:fc::paths(outline)) {
        std::vector<float> points;
        for(const auto& p:path) {const auto v=project(p,270,370);points.push_back(v[0]);points.push_back(v[1]);}
        list.polyline(points,{248,133,172,82},false,1.5f);
    }
    for(int i=0;i<96;++i) {
        const float a=2*std::numbers::pi_v<float>*i/96,b=2*std::numbers::pi_v<float>*(i+1)/96;
        const auto p=project({std::cos(a)*144,std::sin(a)*144,0},740,370);
        const auto q=project({std::cos(b)*144,std::sin(b)*144,0},740,370);
        list.triangle_filled(740,370,p[0],p[1],q[0],q[1],{140,130,240,28},false);
        list.line(p[0],p[1],q[0],q[1],{170,160,255,168},1.0f);
    }
    list.text(34,552,"Area styling only. Original game timer restored; not shown in this geometry preview.",{137,143,160,255});
    xdraw::pop_font();xdraw::end_frame();
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"readback failed");
    context->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"map failed");
    std::ofstream raw("visual_style_preview.rgba",std::ios::binary);
    for(int y=0;y<620;++y) raw.write(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch,1000*4);
    context->Unmap(readback.Get(),0);
    std::cout<<"PASS: actual WARP render; fire fill "<<fill.size()<<" triangles\n";
}
