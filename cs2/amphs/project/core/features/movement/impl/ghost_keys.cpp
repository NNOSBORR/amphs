#include <pch/pch.hpp>
#include "../ghost_keys.hpp"
#include "../recorder.hpp"
#include <core/settings.hpp>
#include <core/systems/systems.hpp>
#include <core/rendering/rendering.hpp>
#include <core/features/features.hpp>
#include <utilities/memory/memory.hpp>
#include <array>
#include <chrono>
#include <core/rendering/hud_fonts.hpp>

namespace features::movement::ghost_keys {
namespace {
struct anim { float press{}, pop{}; bool was{}; };

xdraw::color hsv(float h, float s, float v, std::uint8_t a) {
    h = h - std::floor(h);
    const float i = std::floor(h * 6.f), f = h * 6.f - i;
    const float p = v * (1.f - s), q = v * (1.f - s * f), t = v * (1.f - s * (1.f - f));
    float r{}, g{}, b{};
    switch (static_cast<int>(i) % 6) {
    case 0: r = v; g = t; b = p; break; case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break; case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = q; break;
    }
    return {static_cast<std::uint8_t>(r * 255.f), static_cast<std::uint8_t>(g * 255.f), static_cast<std::uint8_t>(b * 255.f), a};
}
float seconds() { return std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// Shared look of both widgets: rounded key, glow halo, fill and pop on press.
struct style {
    float scale{1.f}, background{.35f}, master{1.f}, clock{};
    bool rainbow{}; float rainbow_speed{1.f}; xdraw::color color{};
    xdraw::font* font{};
    [[nodiscard]] float unit() const { return 30.f * scale; }
    [[nodiscard]] float gap() const { return 4.f * scale; }
    [[nodiscard]] xdraw::color tint(std::size_t i, float alpha) const {
        const auto a = static_cast<std::uint8_t>(std::clamp(alpha, 0.f, 255.f));
        if (!rainbow) { auto c = color; c.a = a; return c; }
        return hsv(clock * .15f * std::clamp(rainbow_speed, .2f, 4.f) + static_cast<float>(i) * .06f, .65f, 1.f, a);
    }
    // `visibility` fades the whole key (the "only when pressed/happens" modes).
    void key(xdraw::draw_list& dl, const anim& a, std::size_t i, const char* label, float kx, float ky, float kw, float visibility = 1.f) const {
        if (visibility <= .01f) return;
        const float master = this->master * std::min(visibility, 1.f);
        const float u = unit(), radius = 6.f * scale;
        const float grow = 1.f + .10f * a.pop, bw = kw * grow, bh = u * grow;
        const float bx = kx - (bw - kw) * .5f, by = ky - (bh - u) * .5f, p = a.press;
        if (p > .02f) dl.rect_filled(bx - 3.f * scale, by - 3.f * scale, bw + 6.f * scale, bh + 6.f * scale,
            tint(i, 55.f * p * master), xdraw::corner_radius{radius + 3.f * scale});
        dl.rect_filled(bx, by, bw, bh, xdraw::color{12, 12, 16, static_cast<std::uint8_t>(255.f * background * master)}, xdraw::corner_radius{radius});
        if (p > .01f) dl.rect_filled(bx, by, bw, bh, tint(i, 215.f * p * master), xdraw::corner_radius{radius});
        dl.rect(bx, by, bw, bh, tint(i, (90.f + 140.f * p) * master), xdraw::corner_radius{radius}, 1.2f * scale);
        // Shrink the label to the smaller font when it does not fit the key.
        auto* label_font = font;
        auto [tw, th] = xdraw::measure_text(label, label_font);
        if (tw > bw - 6.f * scale) {
            label_font = rendering::g_hud_fonts.bold[rendering::fonts::size::petite];
            std::tie(tw, th) = xdraw::measure_text(label, label_font);
        }
        const xdraw::color ink = p > .5f ? xdraw::color{16, 16, 20, static_cast<std::uint8_t>(255.f * master)} : tint(i, 235.f * master);
        dl.text(bx + (bw - tw) * .5f, by + (bh - th) * .5f, label, ink, label_font);
    }
};
xdraw::font* key_font(float scale) {
    const auto size = scale > 1.35f ? rendering::fonts::size::big : scale > .9f ? rendering::fonts::size::normal : rendering::fonts::size::petite;
    return rendering::g_hud_fonts.bold[size];
}
void animate(anim& a, bool pressed, float dt) {
    if (pressed && !a.was) a.pop = 1.f; // Rising edge: pop.
    a.was = pressed;
    a.press += ((pressed ? 1.f : 0.f) - a.press) * std::min(1.f, dt * 18.f);
    a.pop *= std::exp(-dt * 7.f);
}
float frame_dt(std::chrono::steady_clock::time_point& last) {
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.f, .1f);
    last = now; return dt;
}
void drag_frame(xdraw::draw_list& dl, bool grabbable, float x, float y, float w, float h, float scale) {
    if (rendering::g_menu.is_open())
        dl.rect(x - 4.f, y - 4.f, w + 8.f, h + 8.f, {255, 255, 255, static_cast<std::uint8_t>(grabbable ? 110 : 40)}, xdraw::corner_radius{9.f * scale}, 1.f);
}
std::optional<recorder::vec3> pawn_origin(std::uintptr_t pawn) {
    const auto node = memory::safe_read<std::uintptr_t>(pawn + SCHEMA("C_BaseEntity", "m_pGameSceneNode"_hash));
    if (!node || !*node) return std::nullopt;
    const auto o = memory::safe_read<math::vector3>(*node + SCHEMA("CGameSceneNode", "m_vecAbsOrigin"_hash));
    if (!o) return std::nullopt;
    return recorder::vec3{o->x, o->y, o->z};
}
// Menu-open placeholder for the ghost source: a looping bhop/strafe pattern.
std::uint64_t demo_buttons(float t) {
    using namespace cstypes::command_buttons;
    std::uint64_t b = in_forward | (std::fmod(t, 1.2f) < .6f ? in_moveleft : in_moveright);
    if (std::fmod(t, .6f) < .08f) b |= in_jump;
    if (std::fmod(t, 4.f) > 3.f) b |= in_duck;
    return b;
}

enum key : std::size_t { k_w, k_a, k_s, k_d, k_jump, k_duck, k_count };
constexpr const char* key_labels[k_count]{"W", "A", "S", "D", "JUMP", "DUCK"};
std::array<anim, k_count> key_anims{};
auto keys_last = std::chrono::steady_clock::now();

enum indicator : std::size_t { i_px, i_jb, i_eb, i_count };
constexpr const char* indicator_labels[i_count]{"PX", "JB", "EB"};
std::array<anim, i_count> indicator_anims{};
auto indicators_last = std::chrono::steady_clock::now();
}

void draw(xdraw::draw_list& dl, std::uintptr_t local_pawn) {
    const auto& cfg = settings::g_misc.m_hud.m_ghost_keys;
    const float dt = frame_dt(keys_last);
    if (!cfg.enabled.value) return;
    const bool menu = rendering::g_menu.is_open();
    const bool ghost_source = cfg.source.value == 1;

    // Own keys are always shown; the ghost source needs a route nearby (or the menu, for a demo).
    recorder::ghost_input in;
    bool live = true;
    if (ghost_source) {
        live = false;
        if (const auto origin = local_pawn ? pawn_origin(local_pawn) : std::nullopt) live = recorder::ghost_input_now(*origin, in);
        if (!live) { if (!menu) { key_anims = {}; return; } in.name = "key display (preview)"; in.buttons = demo_buttons(seconds()); }
    } else in.buttons = recorder::live_buttons();

    using namespace cstypes::command_buttons;
    const bool pressed[k_count]{
        (in.buttons & in_forward) || in.forward > .3f, (in.buttons & in_moveleft) || in.left > .3f,
        (in.buttons & in_back) || in.forward < -.3f, (in.buttons & in_moveright) || in.left < -.3f,
        (in.buttons & in_jump) != 0, (in.buttons & in_duck) != 0};
    for (std::size_t i = 0; i < k_count; ++i) animate(key_anims[i], pressed[i], dt);

    style s;
    s.scale = std::clamp(cfg.scale.value, .6f, 2.f); s.background = std::clamp(cfg.background.value, 0.f, 1.f);
    s.color = cfg.color.value; s.master = static_cast<float>(cfg.color.value.a) / 255.f * (live ? 1.f : .8f);
    s.clock = seconds(); s.rainbow = cfg.rainbow.value; s.rainbow_speed = cfg.rainbow_speed.value; s.font = key_font(s.scale);
    const float u = s.unit(), gap = s.gap();
    const bool header = ghost_source && cfg.header.value;
    const float header_h = header ? 16.f * s.scale : 0.f;
    const float w = u * 3.f + gap * 2.f, h = header_h + u * 3.f + gap * 2.f;

    const auto [vw, vh] = xdraw::viewport_size();
    auto& pos = settings::g_misc.m_hud.m_ghost_keys;
    float x{}, y{};
    const bool grabbable = rendering::hud_drag(xui::fnv1a("hud_ghost_keys"), w, h,
        (static_cast<float>(vw) - w) * .5f, static_cast<float>(vh) - 260.f - h, pos.pos_x.value, pos.pos_y.value, x, y);
    drag_frame(dl, grabbable, x, y, w, h, s.scale);

    if (header) {
        char text[96]{};
        std::snprintf(text, sizeof(text), "%s%s  %.1f/%.1fs", in.playing ? "> " : "", in.name.substr(0, 28).c_str(), in.time, in.duration);
        dl.text(x, y, text, s.tint(0, 200.f * s.master), rendering::g_hud_fonts.medium[rendering::fonts::size::petite]);
    }
    const float top = y + header_h, half = (w - gap) * .5f;
    const bool pressed_only = cfg.visibility.value == 1;
    const auto vis = [&](std::size_t i) { return pressed_only ? std::clamp(key_anims[i].press * 1.4f, 0.f, 1.f) : 1.f; };
    s.key(dl, key_anims[k_w], k_w, key_labels[k_w], x + u + gap, top, u, vis(k_w));
    s.key(dl, key_anims[k_a], k_a, key_labels[k_a], x, top + u + gap, u, vis(k_a));
    s.key(dl, key_anims[k_s], k_s, key_labels[k_s], x + u + gap, top + u + gap, u, vis(k_s));
    s.key(dl, key_anims[k_d], k_d, key_labels[k_d], x + (u + gap) * 2.f, top + u + gap, u, vis(k_d));
    s.key(dl, key_anims[k_jump], k_jump, key_labels[k_jump], x, top + (u + gap) * 2.f, half, vis(k_jump));
    s.key(dl, key_anims[k_duck], k_duck, key_labels[k_duck], x + half + gap, top + (u + gap) * 2.f, half, vis(k_duck));
}

void draw_indicators(xdraw::draw_list& dl) {
    const auto& cfg = settings::g_misc.m_hud.m_move_indicators;
    const float dt = frame_dt(indicators_last);
    if (!cfg.enabled.value) return;

    // Pixel surf stays lit while it lasts; jump/edge bug light up for the hold time.
    const auto state = features::misc::g_impacts.movement_indicators();
    const float hold = std::clamp(cfg.hold.value, .2f, 3.f);
    const auto recent = [&](float since) { return since >= 0.f && since < hold; };
    bool lit[i_count]{state.pixel_active || recent(state.since_pixel), recent(state.since_jump), recent(state.since_edge)};
    if (rendering::g_menu.is_open() && !lit[0] && !lit[1] && !lit[2]) {
        const float cycle = std::fmod(seconds(), 3.f); // Demo while positioning.
        lit[static_cast<std::size_t>(cycle)] = std::fmod(cycle, 1.f) < .5f;
    }
    for (std::size_t i = 0; i < i_count; ++i) animate(indicator_anims[i], lit[i], dt);

    style s;
    s.scale = std::clamp(cfg.scale.value, .6f, 2.f); s.background = std::clamp(cfg.background.value, 0.f, 1.f);
    s.color = cfg.color.value; s.master = static_cast<float>(cfg.color.value.a) / 255.f;
    s.clock = seconds(); s.rainbow = cfg.rainbow.value; s.rainbow_speed = cfg.rainbow_speed.value; s.font = key_font(s.scale);
    const float u = s.unit(), gap = s.gap(), kw = u * 1.25f;
    const bool column = cfg.layout.value == 1;
    const float w = column ? kw : kw * 3.f + gap * 2.f, h = column ? u * 3.f + gap * 2.f : u;

    const auto [vw, vh] = xdraw::viewport_size();
    auto& pos = settings::g_misc.m_hud.m_move_indicators;
    float x{}, y{};
    const bool grabbable = rendering::hud_drag(xui::fnv1a("hud_move_indicators"), w, h,
        (static_cast<float>(vw) - w) * .5f, static_cast<float>(vh) - 200.f - h, pos.pos_x.value, pos.pos_y.value, x, y);
    drag_frame(dl, grabbable, x, y, w, h, s.scale);
    const bool happens_only = cfg.visibility.value == 1;
    float vis[i_count]{}, count{};
    for (std::size_t i = 0; i < i_count; ++i) {
        vis[i] = happens_only ? std::clamp(indicator_anims[i].press * 1.4f, 0.f, 1.f) : 1.f;
        count += vis[i]; // Fractional while fading, so neighbours slide smoothly.
    }
    // Visible indicators are packed and centered in the widget.
    const float step_x = kw + gap, step_y = u + gap;
    float slot = column ? (3.f - count) * step_y * .5f : (3.f - count) * step_x * .5f;
    for (std::size_t i = 0; i < i_count; ++i) {
        if (vis[i] <= .01f) continue;
        s.key(dl, indicator_anims[i], i, indicator_labels[i], column ? x : x + slot, column ? y + slot : y, kw, vis[i]);
        slot += (column ? step_y : step_x) * vis[i];
    }
}
}
