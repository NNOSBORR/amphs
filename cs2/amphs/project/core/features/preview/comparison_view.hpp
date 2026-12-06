#pragma once
#include <algorithm>
#include <cmath>
#include <external/xdraw/xui/xui.hpp>

namespace features::preview {
    // inside_window: divisor desenhado DENTRO de uma janela xui (card do world
    // esp). A janela ja marcou o arraste dela no clique; o divisor toma o clique
    // pra si, como o scrollbar do xui faz.
    inline bool update_comparison_split(const xui::rect& view, float& split, bool enabled, bool inside_window = false) {
        auto& c = xui::ctx();
        const auto id = reinterpret_cast<std::uintptr_t>(&split);
        const auto& input = c.input;
        const bool blocked = !enabled || c.overlay_blocking() || view.w <= 0;
        if ((!input.mouse_down || blocked) && c.active_slider == id) c.active_slider = xui::null_id;
        const float x = view.x + view.w * split;
        const bool hover = !blocked && xui::rect{x - 9, view.y, 18, view.h}.contains(input.mouse_x, input.mouse_y);
        if (hover && input.mouse_down && input.mouse_clicked && c.active_slider == xui::null_id
            && (inside_window || c.active_window == xui::null_id) && c.active_resize == xui::null_id) {
            c.active_slider = id;
            if (inside_window) c.active_window = xui::null_id;
        }
        if (c.active_slider == id) {
            split = input.mouse_double_clicked ? 0.5f : std::clamp((input.mouse_x - view.x) / view.w, 0.0f, 1.0f);
            if (input.mouse_double_clicked) c.active_slider = xui::null_id;
        }
        return hover || c.active_slider == id;
    }

    inline void draw_comparison_images(xdraw::draw_list& dl, const xui::rect& view,
        ID3D11ShaderResourceView* hidden, ID3D11ShaderResourceView* visible, float split,
        float u0, float v0, float u1, float v1, xdraw::color tint) {
        const float left = std::clamp(std::round(view.w * split), 0.0f, view.w);
        // Both images keep exactly the same transform; only the clip changes.
        // Drawing a full visible image below a translucent hidden one leaks the
        // wrong material through alpha and through wireframe triangle interiors.
        if (hidden && left > 0) {
            dl.push_clip(view.x, view.y, left, view.h);
            dl.image_uv(view.x, view.y, view.w, view.h, hidden, u0, v0, u1, v1, tint);
            dl.pop_clip();
        }
        if (visible && left < view.w) {
            dl.push_clip(view.x + left, view.y, view.w - left, view.h);
            dl.image_uv(view.x, view.y, view.w, view.h, visible, u0, v0, u1, v1, tint);
            dl.pop_clip();
        }
    }
}
