#include <pch/pch.hpp>
#include <core/resources/fonts/inter.hpp>
#include <core/rendering/music_card.hpp>
#include <fstream>
#include <iostream>
static void require(bool value,const char* message){if(!value){std::cerr<<message<<'\n';std::exit(1);}}
int main(){
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"WARP initialization");
    D3D11_TEXTURE2D_DESC desc{};desc.Width=680;desc.Height=290;desc.MipLevels=desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback;ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)),"Target");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);D3D11_VIEWPORT vp{0,0,680,290,0,1};context->RSSetViewports(1,&vp);
    require(xdraw::initialize(device.Get(),context.Get()),"Renderer");
    auto font=xdraw::load_font(std::as_bytes(std::span{resources::fonts::inter::regular}),12);
    require(font!=nullptr,"Font");
    auto& style=xui::ctx().style;style.window_bg={10,12,18,255};style.child_bg={18,21,29,255};style.child_border={40,44,59,255};
    style.text={220,222,226,235};style.text_dim={135,143,164,255};style.accent={130,154,223,255};
    media::snapshot track{};track.available=track.playing=track.previous=track.toggle=track.next=true;
    strcpy_s(track.title,"midnight love");strcpy_s(track.artist,"girl in red");track.position=43;track.duration=180;
    for(int y=0;y<128;++y)for(int x=0;x<128;++x){auto* p=track.cover+(y*128+x)*4;p[0]=(x/24+y/32)%2?170:35;p[1]=40+y/2;p[2]=70+x/2;p[3]=255;}
    D3D11_TEXTURE2D_DESC art{};art.Width=art.Height=128;art.MipLevels=art.ArraySize=1;art.Format=DXGI_FORMAT_R8G8B8A8_UNORM;art.SampleDesc.Count=1;art.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{track.cover,128*4,0};ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11ShaderResourceView> cover;
    require(SUCCEEDED(device->CreateTexture2D(&art,&data,&texture))&&SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,&cover)),"Cover texture");track.has_art=true;
    namespace card=rendering::music_card;
    for(int i=0;i<3;++i){auto r=card::control(20,48,i);require(card::hit(20,48,r.x+13,r.y+13,track)==static_cast<media::command>(i+1),"Control hitboxes must match drawing");}
    require(card::hit(20,48,40,68,track)==media::command::none,"Cover must be a drag region, not a media button");
    track.next=false;auto next=card::control(20,48,2);require(card::hit(20,48,next.x+13,next.y+13,track)==media::command::none,"Unsupported controls must ignore clicks");track.next=true;
    const float clear[]{.085f,.10f,.13f,1};context->ClearRenderTargetView(rtv.Get(),clear);
    xdraw::begin_frame(false);xdraw::push_font(font);auto& dl=xdraw::get();
    dl.text(20,20,"Playing",style.text_dim);card::draw(dl,20,48,track,cover.Get());
    track.playing=false;dl.text(360,20,"Paused",style.text_dim);card::draw(dl,360,48,track,cover.Get());
    strcpy_s(track.title,"Long title with accents: m\xc3\xbasica para testar o corte");strcpy_s(track.artist,"An artist with a long name");track.has_art=false;
    dl.text(20,158,"Long metadata / no artwork",style.text_dim);card::draw(dl,20,186,track,nullptr);
    track={};dl.text(360,158,"No active session",style.text_dim);card::draw(dl,360,186,track,nullptr);
    xdraw::pop_font();xdraw::end_frame();
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)),"Readback");context->CopyResource(readback.Get(),target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Map");
    std::ofstream file("music_card.rgba",std::ios::binary);int bright{};
    for(int y=0;y<290;++y){auto p=static_cast<unsigned char*>(mapped.pData)+y*mapped.RowPitch;file.write(reinterpret_cast<char*>(p),680*4);for(int x=0;x<680;++x)if(p[x*4]>120)++bright;}
    context->Unmap(readback.Get(),0);require(bright>1000,"Rendered cards must contain visible text, art and controls");
    std::cout<<"PASS: production music-card hitboxes, disabled controls and WARP render in four playback/artwork states\n";
}
