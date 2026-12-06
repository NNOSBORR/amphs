#define NOMINMAX
#include <array>
#include "../project/external/xdraw/xdraw.hpp"
#include "../project/core/features/esp/player_bounds.hpp"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

static void require(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}

int main() {
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &context)), "WARP device failed");
    require(xdraw::initialize(device.Get(), context.Get()), "xdraw initialization failed");
    require(xdraw::viewport_size() == std::pair{0, 0}, "Unpublished viewport accepted");

    // Exercise the real cache while the render thread changes dimensions.
    xdraw::set_viewport_size(1280, 720);
    std::atomic<bool> running{true}, coherent{true};
    std::thread reader([&] {
        while (running.load()) {
            const auto size = xdraw::viewport_size();
            if (size != std::pair{1280, 720} && size != std::pair{1920, 1080}) coherent = false;
        }
    });
    for (int i = 0; i < 100000; ++i) {
        xdraw::set_viewport_size(1920, 1080);
        xdraw::set_viewport_size(1280, 720);
    }
    running = false;
    reader.join();
    require(coherent, "Reader observed a torn width/height pair");

    for (const auto [width, height] : {std::pair{1280, 720}, std::pair{1920, 1080}}) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width; desc.Height = height; desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> target, staging;
        require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &target)), "Target failed");
        ComPtr<ID3D11RenderTargetView> rtv;
        require(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &rtv)), "RTV failed");
        context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
        desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "Staging failed");
        for (bool glow : {false, true}) {
            std::vector<unsigned char> reference;
            for (int pass = 0; pass < 3; ++pass) {
                const float clear[]{0, 0, 0, 1};
                context->ClearRenderTargetView(rtv.Get(), clear);
                D3D11_VIEWPORT inherited{0, 0, float(width), float(height), 0, 1};
                if (pass) inherited = {16, 24, 256, 256, 0, 1};
                context->RSSetViewports(1, &inherited);
                xdraw::begin_frame(false);
                require(xdraw::viewport_size() == std::pair{width, height}, "Inherited small viewport contaminated projection");
                using namespace features::esp;
                const item_geometry::matrix camera{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
                const auto [sw, sh] = xdraw::viewport_size();
                const auto box = player_bounds::project({-.2f,-.4f,-.1f}, {.2f,.4f,.1f}, {}, camera, float(sw), float(sh));
                require(box.valid, "Fixture box rejected");
                auto& dl = xdraw::get();
                dl.rect_filled(box.left - 6, box.top, 4, box.bottom - box.top, {0,255,0,255});
                dl.text((box.left + box.right) * .5f, box.top - 18, "player 100 hp", {255,255,255,255});
                if (glow) xdraw::get_glow().rect_filled(box.left - 6, box.top, 4, box.bottom - box.top, {0,255,0,255});
                if (pass == 2) {
                    inherited = {0, 0, 64, 64, 0, 1};
                    context->RSSetViewports(1, &inherited);
                    require(xdraw::viewport_size() == std::pair{width, height}, "Transient render pass changed published dimensions");
                }
                xdraw::end_frame();
                context->CopyResource(staging.Get(), target.Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                require(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "Map failed");
                std::vector<unsigned char> pixels(width * height * 4);
                for (int y = 0; y < height; ++y)
                    std::memcpy(pixels.data() + y * width * 4, static_cast<unsigned char*>(mapped.pData) + y * mapped.RowPitch, width * 4);
                context->Unmap(staging.Get(), 0);
                const auto bar_pixel = (int(box.top + 10) * width + int(box.left - 4)) * 4;
                require(pixels[bar_pixel + 1] > 200, "Health bar missing at its world-projected anchor");
                int text_pixels = 0;
                for (int y = int(box.top) - 18; y < int(box.top); ++y)
                    for (int x = width / 2; x < width / 2 + 150; ++x) {
                        const auto p = (y * width + x) * 4;
                        if (pixels[p] > 180 && pixels[p + 1] > 180 && pixels[p + 2] > 180) ++text_pixels;
                    }
                require(text_pixels > 20, "Name/health text missing at its world-projected anchor");
                if (!pass) reference = pixels;
                else require(reference == pixels, "Small host viewport changed overlay pixels");
            }
        }
    }
    context->OMSetRenderTargets(0, nullptr, nullptr);
    xdraw::begin_frame(false);
    require(xdraw::viewport_size() == std::pair{0, 0}, "Missing output retained stale dimensions");
    xdraw::end_frame();
    std::cout << "PASS: actual xdraw/player projection, identical WARP pixels across host viewport changes, glow off/on, resize, coherent cross-thread dimensions\n";
}
