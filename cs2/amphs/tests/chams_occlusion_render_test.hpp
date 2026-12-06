#pragma once
#include <d3dcompiler.h>
#include <wrl/client.h>
#pragma comment(lib,"d3dcompiler.lib")

// Uses production-generated passes/order with a small independent D3D11 scene.
// This checks composition, not Source 2 shader execution or native material loading.
static void test_chams_pixels(features::esp::player::test_chams& chams) {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,&context)),"Occlusion WARP device");
    constexpr UINT size=64;
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=size;td.MipLevels=td.ArraySize=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,readback,depth;
    ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
    require(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&target)),"Occlusion target");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"Occlusion RTV");
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&readback)),"Occlusion readback");
    td.Format=DXGI_FORMAT_D32_FLOAT;td.BindFlags=D3D11_BIND_DEPTH_STENCIL;td.Usage=D3D11_USAGE_DEFAULT;td.CPUAccessFlags=0;
    require(SUCCEEDED(device->CreateTexture2D(&td,nullptr,&depth)),"Occlusion depth");
    require(SUCCEEDED(device->CreateDepthStencilView(depth.Get(),nullptr,&dsv)),"Occlusion DSV");
    constexpr char shader[]=R"(
        cbuffer C:register(b0){float4 tint;float z;int wall;int shape;int wire;};
        float4 vs(uint i:SV_VertexID):SV_Position {
            float2 p=float2((i<<1)&2,i&2);return float4(p*float2(2,-2)+float2(-1,1),z,1);
        }
        float4 ps(float4 p:SV_Position):SV_Target {
            int x=(int)p.x,y=(int)p.y;
            if(wall) {
                bool hidden=shape==1 || (shape==2 && x<32) || (shape==3 && x<y) || (shape==4 && x!=31);
                if(!hidden) discard;
            } else {
                if(x<8 || x>=56 || y<8 || y>=56) discard;
                if(wire && x%8!=0 && y%8!=0) discard;
            }
            return tint;
        })";
    ComPtr<ID3DBlob> vsblob,psblob,errors;
    require(SUCCEEDED(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vsblob,&errors)),"Occlusion VS");
    require(SUCCEEDED(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&psblob,&errors)),"Occlusion PS");
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    require(SUCCEEDED(device->CreateVertexShader(vsblob->GetBufferPointer(),vsblob->GetBufferSize(),nullptr,&vs)),"Occlusion vertex shader");
    require(SUCCEEDED(device->CreatePixelShader(psblob->GetBufferPointer(),psblob->GetBufferSize(),nullptr,&ps)),"Occlusion pixel shader");
    struct constants {float color[4];float z;int wall,shape,wire;};
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(constants);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb;require(SUCCEEDED(device->CreateBuffer(&bd,nullptr,&cb)),"Occlusion constants");
    ComPtr<ID3D11DepthStencilState> write,test,ignore;
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthFunc=D3D11_COMPARISON_GREATER_EQUAL;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
    require(SUCCEEDED(device->CreateDepthStencilState(&dd,&write)),"Scene depth write");
    dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    require(SUCCEEDED(device->CreateDepthStencilState(&dd,&test)),"Visible per-pixel depth test");
    dd.DepthEnable=FALSE;require(SUCCEEDED(device->CreateDepthStencilState(&dd,&ignore)),"Invisible ignores depth");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;require(SUCCEEDED(device->CreateRasterizerState(&rd,&raster)),"Occlusion raster");
    D3D11_BLEND_DESC blend{};auto& b=blend.RenderTarget[0];b.RenderTargetWriteMask=15;b.BlendEnable=TRUE;
    b.SrcBlend=D3D11_BLEND_SRC_ALPHA;b.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;b.BlendOp=D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    ComPtr<ID3D11BlendState> bs;require(SUCCEEDED(device->CreateBlendState(&blend,&bs)),"Occlusion alpha blending");
    context->OMSetRenderTargets(1,rtv.GetAddressOf(),dsv.Get());context->RSSetState(raster.Get());
    const D3D11_VIEWPORT viewport{0,0,float(size),float(size),0,1};context->RSSetViewports(1,&viewport);
    context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
    context->VSSetConstantBuffers(0,1,cb.GetAddressOf());context->PSSetConstantBuffers(0,1,cb.GetAddressOf());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->OMSetBlendState(bs.Get(),nullptr,~0u);
    auto draw=[&](constants c,ID3D11DepthStencilState* state){context->UpdateSubresource(cb.Get(),0,nullptr,&c,0,0);context->OMSetDepthStencilState(state,0);context->Draw(3,0);};
    auto& cfg=settings::g_esp.m_player.m_chams.enemy;
    for(int shape=0;shape<5;++shape) for(bool wire:{false,true}) for(float alpha:{.25f,1.f}) {
        reset();cfg.primary.enabled.value=cfg.overlay.enabled.value=false;cfg.secondary.enabled.value=true;
        cfg.secondary.material.value=wire?ids::wireframe:ids::flat;
        chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
        std::vector<d::mesh_primitive> passes;
        for(int i=0;i<buffer.count();++i) passes.push_back(*memory::safe_read<d::mesh_primitive>(buffer.at(i)));
        std::stable_sort(passes.begin(),passes.end(),[](const auto& a,const auto& b){return a.draw_order<b.draw_order;});
        chams.on_sort_primitives(reinterpret_cast<std::uintptr_t>(passes.data()),static_cast<unsigned>(passes.size()));
        const float black[4]={0,0,0,1};context->ClearRenderTargetView(rtv.Get(),black);context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,0,0);
        draw({{0,0,1,1},.8f,1,shape,0},write.Get());
        for(const auto& p:passes) {
            if(p.material==177) draw({{0,1,0,1},.5f,0,shape,0},test.Get());
            else draw({{1,0,0,alpha},.5f,0,shape,int(wire)},ignore.Get());
        }
        context->CopyResource(readback.Get(),target.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
        require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Read rendered pixels");
        for(int y=0;y<int(size);++y) for(int x=0;x<int(size);++x) {
            const bool hidden=shape==1 || (shape==2 && x<32) || (shape==3 && x<y) || (shape==4 && x!=31);
            const bool actor=x>=8 && x<56 && y>=8 && y<56;
            const bool ink=!wire || x%8==0 || y%8==0;
            const auto* pixel=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch+x*4;
            float expected[3]={0,0,hidden?1.f:0.f};
            if(actor && !hidden) {expected[0]=expected[2]=0;expected[1]=1;}
            else if(actor && ink) {expected[0]=alpha;expected[2]*=1-alpha;}
            for(int c=0;c<3;++c) require(std::abs(int(pixel[c])-int(std::round(expected[c]*255)))<=1,
                "Pixel mismatch: invisible color must exist only behind geometry; exposed pixels retain original appearance");
        }
        context->Unmap(readback.Get(),0);
    }
    for(int shape=0;shape<5;++shape)for(bool secondary:{false,true})for(float alpha:{.25f,1.f}) {
        reset();cfg.primary.enabled.value=true;cfg.overlay.enabled.value=false;cfg.secondary.enabled.value=secondary;
        cfg.primary.material.value=cfg.secondary.material.value=ids::wireframe;
        chams.single_player_test(reinterpret_cast<std::uintptr_t>(&buffer),original);
        std::vector<d::mesh_primitive> passes;
        for(int i=0;i<buffer.count();++i)passes.push_back(*memory::safe_read<d::mesh_primitive>(buffer.at(i)));
        chams.on_sort_primitives(reinterpret_cast<std::uintptr_t>(passes.data()),static_cast<unsigned>(passes.size()));
        const float background[4]={.2f,.3f,.4f,1};
        context->ClearRenderTargetView(rtv.Get(),background);context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,0,0);
        draw({{0,0,1,1},.8f,1,shape,0},write.Get());
        const float visible_alpha=secondary?1.f:alpha;
        for(const auto& p:passes) {
            if(p.material==177)draw({{0,1,0,1},.5f,0,shape,0},test.Get());
            else if(p.material==1000+static_cast<unsigned>(ids::wireframe))draw({{0,1,0,visible_alpha},.5f,0,shape,1},test.Get());
            else draw({{1,0,0,alpha},.5f,0,shape,1},ignore.Get());
        }
        context->CopyResource(readback.Get(),target.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
        require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)),"Read hollow wire pixels");
        for(int y=0;y<int(size);++y)for(int x=0;x<int(size);++x){
            const bool hidden=shape==1 || (shape==2 && x<32) || (shape==3 && x<y) || (shape==4 && x!=31);
            const bool ink=x>=8 && x<56 && y>=8 && y<56 && (x%8==0 || y%8==0);
            float expected[3]={hidden?0.f:.2f,hidden?0.f:.3f,hidden?1.f:.4f};
            if(ink && hidden && secondary){expected[0]=alpha;expected[2]=1-alpha;}
            if(ink && !hidden){for(auto& c:expected)c*=1-visible_alpha;expected[1]+=visible_alpha;}
            const auto* pixel=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch+x*4;
            for(int c=0;c<3;++c)require(std::abs(int(pixel[c])-int(std::round(expected[c]*255)))<=1,
                "Wire interiors must retain the actual scene background; only visible/occluded lines receive color");
        }
        context->Unmap(readback.Get(),0);
    }
    std::cout<<"PASS: 163,840 WARP pixel checks: invisible-only restoration and hollow wire, exposed/hidden/half/diagonal/slit scenes and opacity\n";
}
