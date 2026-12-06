#include <pch/pch.hpp>
#include <core/features/preview/comparison.hpp>
#include <core/features/preview/comparison_view.hpp>
#include <iostream>

static void require(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}

int main() {
    namespace preview = features::preview;
    struct flag { bool value; };
    struct layer { flag enabled; int material; };
    struct config { layer primary, secondary, overlay; };
    for (int mask = 0; mask < 8; ++mask) {
        config cfg{{{bool(mask & 1)},11},{{bool(mask & 2)},22},{{bool(mask & 4)},33}};
        for (int side = 0; side < 2; ++side) {
            std::vector<int> passes;
            preview::comparison_passes(side, cfg,
                [&](auto& l, bool hidden) { require(hidden == (side == 0), "Wrong depth variant"); passes.push_back(l.material); },
                [&](auto& l) { passes.push_back(l.material); }, [&] { passes.push_back(0); });
            std::vector<int> expected;
            if (!side) { expected.push_back(mask & 2 ? 22 : 0); }
            else { expected.push_back(mask & 1 ? 11 : 0); if (mask & 4) expected.push_back(33); }
            require(passes == expected, "Preview layer selection leaks another side");
        }
    }

    auto& c = xui::ctx();
    float split = 0.5f;
    const xui::rect view{20,20,200,120};
    c.input.mouse_x = 120; c.input.mouse_y = 70;
    c.input.mouse_down = c.input.mouse_clicked = true;
    require(preview::update_comparison_split(view, split, true), "Divider cannot be grabbed");
    c.input.mouse_clicked = false; c.input.mouse_x = 170;
    preview::update_comparison_split(view, split, true);
    require(split == 0.75f, "Dragging does not change comparison");
    c.input.mouse_x = -100;
    preview::update_comparison_split(view, split, true);
    require(split == 0, "Left boundary");
    c.input.mouse_x = 500;
    preview::update_comparison_split(view, split, true);
    require(split == 1, "Right boundary");
    c.input.mouse_down = false;
    preview::update_comparison_split(view, split, true);
    require(!c.active_slider, "Release outside must end capture");
    split = .5f; c.input.mouse_x = 120; c.input.mouse_down = c.input.mouse_clicked = true;
    preview::update_comparison_split(view, split, false);
    require(!c.active_slider, "Closing preview captures input");
    xui::overlays::add(std::make_unique<xui::popup_overlay>(123, view, 100));
    preview::update_comparison_split(view, split, true);
    require(!c.active_slider, "Color/material popup must block divider");
    xui::overlays::find(123)->force_close();
    xui::overlays::sweep();
    preview::update_comparison_split(view, split, true);
    require(c.active_slider != 0, "Divider must recover after popup closes");
    c.input.mouse_double_clicked = true;
    c.input.mouse_x = 170;
    preview::update_comparison_split(view, split, true);
    require(split == .5f, "Double click center");
    c.input.mouse_double_clicked = c.input.mouse_clicked = false;
    preview::update_comparison_split(view, split, true);
    require(split == .5f && !c.active_slider, "Double click reset must survive the next held frame");
    c.input.mouse_down = false;
    preview::update_comparison_split(view, split, true);

    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,&context)), "WARP device");
    require(xdraw::initialize(device.Get(),context.Get()), "xdraw initialize");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 240; desc.Height = 160; desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target, readback; ComPtr<ID3D11RenderTargetView> rtv;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&target)), "target");
    require(SUCCEEDED(device->CreateRenderTargetView(target.Get(),nullptr,&rtv)), "RTV");
    desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&readback)), "readback");
    auto texture = [&](std::uint32_t pixel) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA initial{&pixel,4,0};
        ComPtr<ID3D11Texture2D> tex; ComPtr<ID3D11ShaderResourceView> srv;
        require(SUCCEEDED(device->CreateTexture2D(&td,&initial,&tex)), "source texture");
        require(SUCCEEDED(device->CreateShaderResourceView(tex.Get(),nullptr,&srv)), "source SRV");
        return srv;
    };
    auto hidden = texture(0x800000FFu); // translucent red
    auto visible = texture(0xFFFF0000u); // opaque blue
    auto hollow = texture(0x00000000u); // wireframe triangle interior
    const float black[4]{0,0,0,1};
    unsigned pixels = 0;
    for (auto source : {hidden.Get(), hollow.Get()}) for (float ratio : {0.f,.25f,.5f,.75f,1.f}) {
        context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        D3D11_VIEWPORT vp{0,0,240,160,0,1}; context->RSSetViewports(1,&vp);
        context->ClearRenderTargetView(rtv.Get(),black);
        xdraw::begin_frame(false);
        auto& dl = xdraw::get();
        preview::draw_comparison_images(dl,view,source,visible.Get(),ratio,0,0,1,1,{255,255,255,255});
        require(dl.clip_stack.empty(), "Unbalanced preview clipping");
        xdraw::end_frame();
        context->CopyResource(readback.Get(),target.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        require(SUCCEEDED(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped)), "map pixels");
        for (int y = 22; y < 138; ++y) for (int x = 22; x < 218; ++x) {
            const auto* px = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch + x * 4;
            if (x < 20 + std::round(200 * ratio)) {
                require(px[2] == 0, "Visible image leaks through the hidden side");
                require(source == hollow.Get() ? px[0] == 0 : px[0] >= 126 && px[0] <= 130, "Hidden alpha changed");
            } else require(px[0] == 0 && px[2] == 255, "Visible side incorrectly clipped");
            ++pixels;
        }
        context->Unmap(readback.Get(),0);
    }
    std::cout << "PASS: 16 layer combinations, divider input/popup checks, " << pixels << " WARP pixels\n";
}
