#include <pch/pch.hpp>
#include <external/xdraw/xui/xui.hpp>
#include <core/resources/fonts/inter.hpp>
#include <iostream>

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

    auto& c = xui::ctx();
    float value = 50.0f;
    int next_value = 50;
    xui::rect first{}, second{};
    // Exercise the actual shared widgets, layout, capture and release over successive frames.
    auto frame = [&](float x, float y, bool down = false, bool clicked = false,
                     bool released = false, bool double_clicked = false, float clip_top = 100.0f) {
        xdraw::begin_frame(false);
        xdraw::push_font(font);
        c.input = {};
        c.input.mouse_x = x; c.input.mouse_y = y;
        c.input.mouse_down = down; c.input.mouse_clicked = clicked;
        c.input.mouse_released = released;
        xui::begin();
        c.input.mouse_double_clicked = double_clicked;
        xui::window_state window{};
        window.bounds = {100, 100, 280, 300};
        window.cursor_x = window.cursor_y = 10;
        c.windows.push_back(window);
        xui::draw::current().push_clip(100, clip_top, 280, 400 - clip_top);
        auto bounds = [&] {
            auto r = c.windows.back().last_item;
            r.x = std::floor(r.x + 100); r.y = std::floor(r.y + 100);
            return r;
        };
        xui::slider_float("field of view", value, 0.0f, 100.0f, "%.0f");
        first = bounds();
        xui::slider_int("viewmodel fov", next_value, 0, 100);
        second = bounds();
        xui::draw::current().pop_clip();
        xui::end();
        xdraw::pop_font();
        xdraw::end_frame();
    };
    frame(0, 0);
    const auto first_id = xui::make_id("field of view");
    const auto second_id = xui::make_id("viewmodel fov");
    const float track_y = first.y + first.h - 6;
    frame(first.x + first.w * .25f, first.y + 2, true, true);
    require(c.active_slider == first_id && std::abs(value - 25) < .01f, "Label must start drag");
    require(xui::anim::get(first_id) == value, "Thumb must follow the active drag immediately");
    frame(first.x + first.w + 60, second.y + 100, true);
    require(value == 100 && next_value == 50, "Capture must survive leaving the row and clamp to max");
    frame(0, 0, false, false, true);
    require(c.active_slider == xui::null_id, "Release must clear capture");

    frame(first.x - 6, track_y, true, true);
    require(c.active_slider == first_id && value == 0, "Left endpoint padding must be clickable");
    frame(0, 0, false, false, true);
    frame(first.x + first.w + 6, track_y, true, true);
    require(c.active_slider == first_id && value == 100, "Right endpoint padding must be clickable");
    frame(0, 0, false, false, true);
    frame(first.x - 9, track_y, true, true);
    require(c.active_slider == xui::null_id, "Padding must remain bounded");
    frame(0, 0, false, false, true);

    frame(second.x + second.w * .75f, second.y + 1, true, true);
    require(c.active_slider == second_id && next_value == 75 && value == 100,
        "Neighbor label must select only the integer slider");
    frame(0, 0, false, false, true);
    frame(first.x + first.w * .5f, first.y + 2, true, true, false, false, first.y + 10);
    require(c.active_slider == xui::null_id && value == 100, "Clipped controls must not capture clicks");
    frame(0, 0, false, false, true);

    const float number_x = first.x + first.w - 2;
    frame(number_x, first.y + 2, true, true);
    require(c.active_slider == xui::null_id && value == 100, "First numeric click must preserve value");
    frame(number_x, first.y + 2, false, false, true);
    frame(number_x, first.y + 2, true, true, false, true);
    require(c.active_slider_edit == first_id && c.slider_edit_buf == "100",
        "Double click must still open numeric editing");
    c.active_slider_edit = xui::null_id;
    float window_x = 80, window_y = 60, window_w = 420, window_h = 360;
    float previous_x = 0, previous_y = 0;
    std::uintptr_t nested_id{};
    auto nested_frame = [&](float x, float y, bool down = false, bool clicked = false, bool released = false) {
        xdraw::begin_frame(false); xdraw::push_font(font);
        c.input = {};
        c.input.mouse_x = x; c.input.mouse_y = y;
        c.input.prev_mouse_x = previous_x; c.input.prev_mouse_y = previous_y;
        c.input.mouse_down = down; c.input.mouse_clicked = clicked; c.input.mouse_released = released;
        previous_x = x; previous_y = y;
        xui::begin();
        xui::begin_window("FOV regression", window_x, window_y, window_w, window_h, false);
        xui::begin_column("FOV column", 260, 300);
        xui::begin_child("FOV controls", 0.0f);
        nested_id = xui::make_id("field of view");
        xui::slider_float("field of view", value, 0.0f, 100.0f, "%.0f");
        auto& win = c.windows.back(); first = win.last_item;
        first.x = std::floor(first.x + win.bounds.x); first.y = std::floor(first.y + win.bounds.y);
        xui::slider_int("viewmodel fov", next_value, 0, 100);
        xui::end_child(); xui::end_column(); xui::end_window(); xui::end();
        xdraw::pop_font(); xdraw::end_frame();
    };
    nested_frame(0, 0); nested_frame(0, 0);
    value = 25;
    nested_frame(first.x + first.w * .8f, first.y + first.h - 6, true, true);
    require(window_x == 80 && window_y == 60, "Clicking a slider must not move the parent window before hit testing");
    require(c.active_slider == nested_id && std::abs(value - 80) < .6f,
        "Click ahead on the visible track must immediately select that position in a nested child");
    require(c.active_window == xui::null_id, "Slider must own the drag instead of the parent window");
    nested_frame(first.x + first.w * .1f, first.y + first.h - 6, true);
    require(std::abs(value - 10) < .6f && window_x == 80, "Nested slider must track the cursor without moving its window");
    nested_frame(0, 0, false, false, true);
    nested_frame(470, 330, true, true);
    nested_frame(480, 335, true);
    require(window_x == 90 && window_y == 65, "Dragging the empty background must still move the window");
    nested_frame(0, 0, false, false, true);
    std::cout << "PASS: float/int row clicks, endpoints, capture, release, clipping, numeric editing and immediate thumb\n";
}
