// Runs locally extracted tools_wireframe DXBC, not a substitute shader.
// Inputs: native-wire-vs.dxbc (rigid triangle combo), native-wire-ps.dxbc.
// This verifies GPU color math; Source 2 loading, LOD choice and live constant
// buffer updates still require an in-game check.
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <fstream>
#include <iostream>
#include <cmath>
#include <cstdlib>
using Microsoft::WRL::ComPtr;
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
static std::vector<char> read(const char* path){std::ifstream f(path,std::ios::binary);check(bool(f),path);return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char** argv){
    check(argc==3,"Usage: native_wireframe_test native-wire-vs.dxbc native-wire-ps.dxbc");
    auto vbcode=read(argv[1]),pbcode=read(argv[2]);
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx)),"WARP");
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    check(SUCCEEDED(dev->CreateVertexShader(vbcode.data(),vbcode.size(),nullptr,&vs)),"Native VS");
    check(SUCCEEDED(dev->CreatePixelShader(pbcode.data(),pbcode.size(),nullptr,&ps)),"Native PS");
    struct Vertex {float position[3],normal[3],line_start[3],color[4];unsigned bones[4],instance;};
    D3D11_INPUT_ELEMENT_DESC elems[]={
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32B32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,36,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"BLENDINDICES",0,DXGI_FORMAT_R32G32B32A32_UINT,0,52,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",13,DXGI_FORMAT_R32_UINT,0,68,D3D11_INPUT_PER_VERTEX_DATA,0}};
    ComPtr<ID3D11InputLayout> layout;
    check(SUCCEEDED(dev->CreateInputLayout(elems,6,vbcode.data(),vbcode.size(),&layout)),"Native input layout");
    auto buffer=[&](UINT bytes,UINT bind,const void* data,UINT stride=0){
        D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.BindFlags=bind;d.StructureByteStride=stride;
        if(stride)d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=data;
        ComPtr<ID3D11Buffer> b;check(SUCCEEDED(dev->CreateBuffer(&d,data?&initial:nullptr,&b)),"Buffer");return b;};
    auto vertices=buffer(sizeof(Vertex)*3,D3D11_BIND_VERTEX_BUFFER,nullptr);
    float transform[12]={1,0,0,0,0,1,0,0,0,0,1,0};
    unsigned instance[8]={0xff32a0ff,0,0,0,0,0,0,0};
    auto transforms=buffer(sizeof(transform),D3D11_BIND_SHADER_RESOURCE,transform,48);
    auto instances=buffer(sizeof(instance),D3D11_BIND_SHADER_RESOURCE,instance,32);
    auto srv=[&](ID3D11Buffer* b){D3D11_SHADER_RESOURCE_VIEW_DESC d{};d.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;d.Buffer.NumElements=1;
        ComPtr<ID3D11ShaderResourceView> v;check(SUCCEEDED(dev->CreateShaderResourceView(b,&d,&v)),"SRV");return v;};
    auto ts=srv(transforms.Get()),is=srv(instances.Get());
    std::array<float,160> view{};view[0]=view[5]=view[10]=view[15]=1;view[95]=100;view[84]=view[85]=1.f/64;
    auto viewcb=buffer(sizeof(view),D3D11_BIND_CONSTANT_BUFFER,view.data());
    auto constants=buffer(64,D3D11_BIND_CONSTANT_BUFFER,nullptr);
    std::array<float,4> pixel_constants{};
    auto pixelcb=buffer(sizeof(pixel_constants),D3D11_BIND_CONSTANT_BUFFER,pixel_constants.data());
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=64;td.MipLevels=td.ArraySize=1;td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target,staging;ComPtr<ID3D11RenderTargetView> rtv;
    check(SUCCEEDED(dev->CreateTexture2D(&td,nullptr,&target)),"Target");
    check(SUCCEEDED(dev->CreateRenderTargetView(target.Get(),nullptr,&rtv)),"RTV");
    td.BindFlags=0;td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(SUCCEEDED(dev->CreateTexture2D(&td,nullptr,&staging)),"Readback");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_WIREFRAME;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;check(SUCCEEDED(dev->CreateRasterizerState(&rd,&raster)),"Rasterizer");
    const D3D11_VIEWPORT viewport{0,0,64,64,0,1};ctx->RSSetViewports(1,&viewport);ctx->RSSetState(raster.Get());
    ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
    ctx->VSSetConstantBuffers(0,1,constants.GetAddressOf());ctx->VSSetConstantBuffers(1,1,viewcb.GetAddressOf());
    ctx->PSSetConstantBuffers(0,1,pixelcb.GetAddressOf());ctx->PSSetConstantBuffers(1,1,viewcb.GetAddressOf());
    ctx->VSSetShaderResources(12,1,ts.GetAddressOf());ctx->VSSetShaderResources(13,1,is.GetAddressOf());
    ctx->IASetInputLayout(layout.Get());UINT stride=sizeof(Vertex),offset=0;ctx->IASetVertexBuffers(0,1,vertices.GetAddressOf(),&stride,&offset);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    unsigned cases=0,pixels=0;
    for(float scale:{.8f,.2f,.04f}) for(float vertex_tint:{0.f,.5f,1.f})
    for(auto tint:{std::array<float,4>{1,0,0,1},{0,1,0,1},{0,0,1,1},{.2f,.6f,.9f,.25f}}) {
        Vertex triangle[3]{};const float xy[3][2]={{-.7f,-.7f},{0,.7f},{.7f,-.7f}};
        for(int v=0;v<3;++v){triangle[v].normal[2]=1;triangle[v].position[0]=xy[v][0]*scale;triangle[v].position[1]=xy[v][1]*scale;
            triangle[v].position[2]=.5f;for(int c=0;c<4;++c)triangle[v].color[c]=vertex_tint;
            for(int c=0;c<3;++c)triangle[v].line_start[c]=triangle[v].position[c];}
        ctx->UpdateSubresource(vertices.Get(),0,nullptr,triangle,0,0);
        std::array<float,16> values{};for(int c=0;c<4;++c)values[4+c]=tint[c];values[8]=1;
        ctx->UpdateSubresource(constants.Get(),0,nullptr,values.data(),0,0);
        float clear[4]{};ctx->ClearRenderTargetView(rtv.Get(),clear);ctx->Draw(3,0);
        ctx->CopyResource(staging.Get(),target.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
        check(SUCCEEDED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)),"Map");
        unsigned seen=0;
        for(int y=0;y<64;++y)for(int x=0;x<64;++x){auto* p=(unsigned char*)mapped.pData+y*mapped.RowPitch+x*4;if(!p[3])continue;
            ++seen;++pixels;for(int c=0;c<4;++c)check(std::abs(int(p[c])-int(std::round(tint[c]*255)))<=1,"Native override must retain RGBA at every tested size and vertex tint");}
        if(scale==.8f){
            const auto* center=(unsigned char*)mapped.pData+32*mapped.RowPitch+32*4;
            check(center[0]==0 && center[1]==0 && center[2]==0 && center[3]==0,"Native wire triangle interior must remain transparent");
        }
        ctx->Unmap(staging.Get(),0);check(seen>0,"Wireframe disappeared at tested projected size");++cases;
        if(vertex_tint==0){values[8]=0;ctx->UpdateSubresource(constants.Get(),0,nullptr,values.data(),0,0);
            ctx->ClearRenderTargetView(rtv.Get(),clear);ctx->Draw(3,0);ctx->CopyResource(staging.Get(),target.Get());
            check(SUCCEEDED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)),"Old shader map");
            for(int y=0;y<64;++y)for(int x=0;x<64;++x){auto* p=(unsigned char*)mapped.pData+y*mapped.RowPitch+x*4;
                check(p[0]==0&&p[1]==0&&p[2]==0&&p[3]==0,"Old factor=0 should reproduce black/transparent vertex tint");}
            ctx->Unmap(staging.Get(),0);}
    }
    std::cout<<"PASS: native tools_wireframe DXBC, "<<cases<<" cases / "<<pixels<<" colored pixels; transparent interiors and small projected lines; old zero-tint failure reproduced\n";
}
