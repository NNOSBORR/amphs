#include <pch/pch.hpp>
#include <core/rendering/rendering.hpp>
#include <utilities/addresses/addresses.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/steam/overlay.hpp>

namespace rendering {
void menu::cancel_mouse_interaction() {
    xui::cancel_input();
    auto& c=xui::ctx();
    c.active_window=c.active_resize=c.active_slider=c.active_child_scroll=c.active_text_input=0;
    c.input.mouse_down=c.input.mouse_clicked=c.input.mouse_double_clicked=false;
    c.input.rmb_down=c.input.rmb_clicked=false;
    c.input.mouse_released=c.input.rmb_released=true;
    c.input.prev_mouse_x=c.input.mouse_x;c.input.prev_mouse_y=c.input.mouse_y;
    c.input.scroll_delta=0;
    for(auto& [id,scroll]:c.child_scroll_cache) scroll.scrollbar_dragging=false;
    xui::overlays::close_all();
}
void menu::sync_mouse_capture() {
    const auto input=addresses::globals::input_system;
    if(m_open && !m_mouse_captured && input) {
        const auto relative=memory::safe_read<std::uint8_t>(input+84);
        if(!relative) return;
        m_saved_relative_mouse=*relative;m_mouse_captured=true;
        memory::call_vfunc<void>(input,76,false);
        apply_saved_cursor();
    } else if(!m_open && m_mouse_captured && input) {
        POINT pt{};
        if(GetCursorPos(&pt)){m_saved_cursor_x=pt.x;m_saved_cursor_y=pt.y;m_has_saved_cursor=true;}
        memory::call_vfunc<void>(input,76,m_saved_relative_mouse!=0);
        m_mouse_captured=false;
        cancel_mouse_interaction();
    }
}
bool menu::open_profile_overlay(const char* url) {
    const auto was_open=m_open;
    m_open=false;
    // Steam must capture the game's original mode, not amphs' absolute cursor.
    sync_mouse_capture();
    cancel_mouse_interaction(); // WM_LBUTTONUP may be consumed by the overlay
    if(steam::open_overlay_web_page(url)) {
        m_last_open=false;m_open_anim=0; // no interactive closing frame behind Steam
        return true;
    }
    m_open=was_open;
    sync_mouse_capture();
    return false;
}
}
