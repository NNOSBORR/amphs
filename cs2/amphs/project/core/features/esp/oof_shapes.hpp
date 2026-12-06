#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numbers>
#include <span>
// xdraw vem do pch (igual aos outros headers do esp)

// Formas do off-screen (players e granadas). Tudo em coordenada de tela; a
// ponta (tip) e o ponto mais externo da seta e `angle` aponta pra fora.
namespace features::esp::oof_shapes {
// ordem = indice salvo na config. retired_classic (triangulo antigo) saiu do
// menu em 10-16: config velha com 0 desenha dart. O menu lista a partir de
// k_first_pointer (k_pointer_names ja comeca nele).
enum pointer_style : int { retired_classic, dart, chevron, double_chevron, bubble, arc, k_pointer_count };
inline constexpr int k_first_pointer{ dart };
inline constexpr const char* k_pointer_names[]{ "dart", "chevron", "double chevron", "bubble", "arc" };
static_assert(std::size(k_pointer_names) == k_pointer_count - k_first_pointer);
inline int clamp_pointer(int style, bool allow_arc = true)
{
    return std::clamp(style, static_cast<int>(k_first_pointer), allow_arc ? k_pointer_count - 1 : k_pointer_count - 2);
}

inline xdraw::color fade(xdraw::color c, float a)
{
    c.a = static_cast<std::uint8_t>(std::clamp(static_cast<float>(c.a) * a, 0.0f, 255.0f));
    return c;
}
inline xdraw::color mix(xdraw::color a, xdraw::color b, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    const auto l = [t](std::uint8_t x, std::uint8_t y) { return static_cast<std::uint8_t>(x + (y - x) * t); };
    return { l(a.r, b.r), l(a.g, b.g), l(a.b, b.b), l(a.a, b.a) };
}
// vermelho -> amarelo -> verde (alpha de `base`)
inline xdraw::color health_color(int health, xdraw::color base)
{
    const float t = std::clamp(health / 100.0f, 0.0f, 1.0f);
    const xdraw::color low{ 255, 72, 72, base.a }, mid{ 255, 196, 64, base.a }, high{ 110, 230, 120, base.a };
    return t < 0.5f ? mix(low, mid, t * 2.0f) : mix(mid, high, (t - 0.5f) * 2.0f);
}
inline float shortest_delta(float from, float to)
{
    constexpr float two_pi = std::numbers::pi_v<float> * 2.0f;
    float d = std::fmod(to - from, two_pi);
    if (d > std::numbers::pi_v<float>) d -= two_pi;
    if (d < -std::numbers::pi_v<float>) d += two_pi;
    return d;
}
inline float seconds_now()
{
    const auto t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return static_cast<float>(std::fmod(t, 1000.0));
}

struct pointer
{
    float tip_x{}, tip_y{}, angle{};
    float width{ 18.0f }, length{ 14.0f }, thickness{ 3.0f };
    xdraw::color fill{ 255, 255, 255, 255 };
    xdraw::color outline{ 0, 0, 0, 170 };
    float outline_width{ 1.0f };
};

namespace detail {
struct basis { float fx, fy, px, py; };
inline basis make_basis(float a) { const float fx = std::cos(a), fy = std::sin(a); return { fx, fy, -fy, fx }; }

inline void stroke(xdraw::draw_list& l, std::span<const float> pts, bool closed, xdraw::color c, float w)
{
    if (c.a && w > 0.0f) l.polyline(pts, c, closed, w);
}

// Silhueta pontuda: classic = triangulo, dart = ponta com entalhe atras.
inline void arrowhead(xdraw::draw_list& l, const pointer& p, float notch, bool glow)
{
    const auto b = make_basis(p.angle);
    const float hw = p.width * 0.5f;
    const float bx = p.tip_x - b.fx * p.length, by = p.tip_y - b.fy * p.length;
    const std::array<float, 2> tip{ p.tip_x, p.tip_y };
    const std::array<float, 2> left{ bx - b.px * hw, by - b.py * hw };
    const std::array<float, 2> right{ bx + b.px * hw, by + b.py * hw };
    const std::array<float, 2> back{ p.tip_x - b.fx * p.length * (1.0f - notch), p.tip_y - b.fy * p.length * (1.0f - notch) };
    if (notch <= 0.0f) {
        l.triangle_filled(tip[0], tip[1], left[0], left[1], right[0], right[1], p.fill);
        if (!glow) {
            const std::array<float, 6> poly{ tip[0], tip[1], left[0], left[1], right[0], right[1] };
            stroke(l, poly, true, p.outline, p.outline_width);
        }
        return;
    }
    // duas metades convexas sem AA na emenda (senao aparece um risco no meio);
    // a borda AA vem do contorno
    const std::array<float, 6> a{ tip[0], tip[1], left[0], left[1], back[0], back[1] };
    const std::array<float, 6> c{ tip[0], tip[1], back[0], back[1], right[0], right[1] };
    l.convex_filled(a, p.fill, glow);
    l.convex_filled(c, p.fill, glow);
    if (!glow) {
        const std::array<float, 8> poly{ tip[0], tip[1], left[0], left[1], back[0], back[1], right[0], right[1] };
        const bool outlined = p.outline.a && p.outline_width > 0.0f;
        stroke(l, poly, true, outlined ? p.outline : p.fill, outlined ? p.outline_width : 1.0f);
    }
}

inline void chevron(xdraw::draw_list& l, const pointer& p, float offset, bool glow)
{
    const auto b = make_basis(p.angle);
    const float hw = p.width * 0.5f;
    const float tx = p.tip_x - b.fx * offset, ty = p.tip_y - b.fy * offset;
    const float bx = tx - b.fx * p.length, by = ty - b.fy * p.length;
    const std::array<float, 6> v{ bx - b.px * hw, by - b.py * hw, tx, ty, bx + b.px * hw, by + b.py * hw };
    const float t = std::max(1.0f, p.thickness);
    if (!glow && p.outline.a && p.outline_width > 0.0f) l.polyline(v, p.outline, false, t + p.outline_width * 2.0f);
    l.polyline(v, p.fill, false, glow ? t + 2.0f : t);
}

inline void bubble(xdraw::draw_list& l, const pointer& p, bool glow)
{
    const auto b = make_basis(p.angle);
    const float r = std::max(4.0f, p.width * 0.42f);
    const float cx = p.tip_x - b.fx * (p.length * 0.45f + r), cy = p.tip_y - b.fy * (p.length * 0.45f + r);
    constexpr float spread = 0.72f;
    const auto on = [&](float a) { return std::array<float, 2>{ cx + std::cos(p.angle + a) * r, cy + std::sin(p.angle + a) * r }; };
    const auto l0 = on(-spread), r0 = on(spread);
    if (!glow && p.outline.a && p.outline_width > 0.0f) {
        const float o = p.outline_width;
        l.circle_filled(cx, cy, r + o, p.outline);
        l.triangle_filled(p.tip_x + b.fx * o * 1.6f, p.tip_y + b.fy * o * 1.6f,
            cx + std::cos(p.angle - spread) * (r + o), cy + std::sin(p.angle - spread) * (r + o),
            cx + std::cos(p.angle + spread) * (r + o), cy + std::sin(p.angle + spread) * (r + o), p.outline);
    }
    l.circle_filled(cx, cy, r, p.fill);
    l.triangle_filled(p.tip_x, p.tip_y, l0[0], l0[1], r0[0], r0[1], p.fill);
}
} // namespace detail

// Centro da bolha (pra desenhar coisa dentro dela: vida, ponto).
inline std::array<float, 3> bubble_center(const pointer& p)
{
    const float r = std::max(4.0f, p.width * 0.42f);
    return { p.tip_x - std::cos(p.angle) * (p.length * 0.45f + r), p.tip_y - std::sin(p.angle) * (p.length * 0.45f + r), r };
}

// Desenha a seta. `glow` = passada na lista de glow (sem contorno, mais grossa).
// `arc` nao passa por aqui: depende do centro/raio da elipse (draw_arc).
inline void draw_pointer(xdraw::draw_list& l, int style, const pointer& p, bool glow = false)
{
    switch (style) {
    case chevron: detail::chevron(l, p, 0.0f, glow); break;
    case double_chevron:
        detail::chevron(l, p, 0.0f, glow);
        detail::chevron(l, { p.tip_x, p.tip_y, p.angle, p.width * 0.78f, p.length * 0.78f, p.thickness,
            fade(p.fill, 0.55f), fade(p.outline, 0.55f), p.outline_width }, p.length * 0.55f + p.thickness, glow);
        break;
    case bubble: detail::bubble(l, p, glow); break;
    case dart:
    default: detail::arrowhead(l, p, 0.38f, glow); break;
    }
}

// Segmento de arco na elipse em volta da mira + ponteirinho pra fora no meio.
// Pontas somem em gradiente. `span_px` = comprimento do arco em pixels.
inline void draw_arc(xdraw::draw_list& l, float cx, float cy, float rx, float ry, float angle, float span_px,
    float thickness, float notch, xdraw::color col, xdraw::color outline, float outline_width, bool glow = false)
{
    constexpr int k_segments = 24;
    const float mean_r = std::max(1.0f, (rx + ry) * 0.5f);
    const float span = std::clamp(span_px / mean_r, 0.08f, 1.6f);
    std::array<float, (k_segments + 1) * 2> pts{};
    std::array<xdraw::color, k_segments + 1> cols{};
    std::array<xdraw::color, k_segments + 1> ocols{};
    for (int i = 0; i <= k_segments; ++i) {
        const float t = static_cast<float>(i) / k_segments;
        const float a = angle - span * 0.5f + span * t;
        pts[i * 2] = cx + std::cos(a) * rx;
        pts[i * 2 + 1] = cy + std::sin(a) * ry;
        const float edge = 1.0f - std::pow(std::fabs(t * 2.0f - 1.0f), 2.2f);
        cols[i] = fade(col, edge);
        ocols[i] = fade(outline, edge);
    }
    const float t = std::max(1.0f, thickness);
    if (!glow && outline.a && outline_width > 0.0f) l.polyline_gradient(pts, ocols, false, t + outline_width * 2.0f);
    l.polyline_gradient(pts, cols, false, glow ? t + 2.0f : t);
    if (notch > 0.5f) {
        const float ex = cx + std::cos(angle) * rx, ey = cy + std::sin(angle) * ry;
        pointer tip{ ex + std::cos(angle) * (notch + t * 0.5f), ey + std::sin(angle) * (notch + t * 0.5f), angle,
            notch * 1.5f, notch, t, col, outline, outline_width };
        detail::arrowhead(l, tip, 0.0f, glow);
    }
}
} // namespace features::esp::oof_shapes
