#pragma once
#include <external/xdraw/xui/xui.hpp>
#include <algorithm>
#include <functional>
#include <string>
#include <utility>

namespace rendering {
// Registered with xui for the entire lifetime, including the closing click.
// Content returns true after a selection; owner validity prevents stale edits.
class inventory_popup final : public xui::overlay {
public:
    using content_fn = std::function<bool(const xui::rect&)>;
    inventory_popup(std::uintptr_t id, xui::rect anchor, std::string title,
                    float width, float height, content_fn content, std::function<bool()> valid, float ui_scale=1.f,
                    bool below_only=false)
        : overlay(id,anchor), title_(std::move(title)), width_(width), height_(height),
          content_(std::move(content)), valid_(std::move(valid)), scale_(std::clamp(ui_scale,.6f,2.f)), below_only_(below_only) {
        auto& c=xui::ctx();
        c.active_window=c.active_resize=c.active_slider=c.active_child_scroll=xui::null_id;
        c.active_text_input=c.active_slider_edit=xui::null_id;
    }
    xui::rect bounds() const {
        const auto [vw,vh]=xdraw::viewport_size();
        const float sw=vw>16?static_cast<float>(vw)/scale_:1920.f;
        const float sh=vh>16?static_cast<float>(vh)/scale_:1080.f;
        xui::rect r{m_anchor.x,m_anchor.bottom()+6.f,std::min(width_,sw-16.f),std::min(height_,sh-16.f)};
        if(below_only_) {
            // Never flip above the anchor (it would cover the 3D preview): shrink
            // to the room below instead; the content scrolls.
            constexpr float min_h=200.f;
            r.h=std::min(r.h,std::max(sh-8.f-r.y,min_h));
        } else if(r.bottom()>sh-8.f) r.y=m_anchor.y-r.h-6.f;
        r.x=std::clamp(r.x,8.f,sw-r.w-8.f);r.y=std::clamp(r.y,8.f,sh-r.h-8.f);
        return r;
    }
    bool hit_test(float,float) const override {return !m_closed;}
    bool process_input(const xui::input_state& input) override {
        if(std::exchange(opening_,false)) return true;
        if(m_closing) return true;
        if(!valid_()) {request_close();return true;}
        // A color picker or other child owns its own outside click/Escape.
        if(xui::overlays::has_any_except(m_id)) return true;
        if(((input.mouse_clicked||input.rmb_clicked) && !bounds().contains(input.mouse_x,input.mouse_y))
            || std::ranges::find(input.key_presses(),VK_ESCAPE)!=input.key_presses().end()) request_close();
        return true;
    }
    void render(const xui::style& style,const xui::input_state& input) override {
        if(!valid_()) request_close();
        if(m_closing && !input.mouse_down && !input.rmb_down) {
            m_closed=true;
            auto& c=xui::ctx();c.active_text_input=c.active_slider_edit=xui::null_id;
            return;
        }
        auto& c=xui::ctx();auto& dl=xdraw::get(xdraw::layer::top);const auto r=bounds();
        dl.rect_filled(r.x,r.y,r.w,r.h,style.popup_bg.alpha(255),xdraw::corner_radius{8.f});
        dl.rect(r.x,r.y,r.w,r.h,style.separator,xdraw::corner_radius{8.f});
        dl.text(r.x+14,r.y+12,title_,style.text);
        const auto old_inside=c.inside_overlay,old_parent=c.inside_overlay_parent;
        if(!input.mouse_down && !input.rmb_down) ready_=true;
        const bool first_render=std::exchange(first_render_,false);
        c.inside_overlay=(m_closing||!ready_||first_render)?xui::null_id:m_id;c.inside_overlay_parent=xui::null_id;
        xui::draw::push_layer(xdraw::layer::top);dl.push_clip(r.x,r.y,r.w,r.h);
        xui::window_state win{};win.title="##inventory_popup";win.bounds=r;win.is_child=true;win.is_popup=true;
        c.windows.push_back(std::move(win));xui::push_id(m_id);
        xui::layout::set_cursor(r.w-34.f,6.f);
        if(xui::button("X##close",26.f,26.f))request_close();
        if(!m_closing && content_({r.x+8.f,r.y+42.f,r.w-16.f,r.h-50.f})) request_close();
        xui::pop_id();c.windows.pop_back();dl.pop_clip();xui::draw::pop_layer();
        c.inside_overlay=old_inside;c.inside_overlay_parent=old_parent;
    }
private:
    std::string title_;float width_,height_;content_fn content_;std::function<bool()> valid_;bool opening_{true};bool ready_{};bool first_render_{true};float scale_{1.f};bool below_only_{};
};
}
