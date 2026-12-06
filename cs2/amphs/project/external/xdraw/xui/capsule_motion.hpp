#pragma once
#include "liquid_motion.hpp"
namespace amphs_concept {
inline float smooth(float v) { v = std::clamp(v, 0.f, 1.f); return v * v * (3.f - 2.f * v); }

// Painel flutuante glass (popups, bind, user popup — 2026-10-29): vidro
// desfocado tingido, sombra larga e macia, filete claro com brilho no topo.
// O painel cresce de 96% a 100% (ancorado no topo) com um leve overshoot
// enquanto aparece; o retorno e a fase do conteudo (0..1), que comeca um pouco
// depois para o texto nao aparecer antes do vidro.
inline float capsule_shell(xdraw::draw_list& dl, float x, float y, float w, float h,
                           float progress, xdraw::color bg, xdraw::color /*accent*/) {
    const float p = std::clamp(progress, 0.f, 1.f);
    const float shell = smooth(p / 0.45f);
    const float content = smooth((p - 0.12f) / 0.55f);
    if (shell <= 0.f) return 0.f;

    // mola amortecida (resposta ao degrau): passa um fio do tamanho final e
    // assenta. p anda linear em ~0.22 s -> assenta em ~160 ms.
    const float spring = static_cast<float>(liquid::step_response(static_cast<double>(p) * 0.30, 30.0, 0.6));
    const float sc = 0.96f + 0.04f * spring;
    const float sw = w * sc, sh = h * sc;
    x += (w - sw) * 0.5f;
    w = sw;
    h = sh;

    constexpr float r = 12.f;
    for (int i = 1; i <= 6; ++i) {
        const float g = static_cast<float>(i) * 3.f;
        dl.rect_filled(x - g, y - g + 6.f, w + g * 2.f, h + g * 2.f,
            xdraw::color{0, 0, 0, static_cast<std::uint8_t>((22.f - i * 3.2f) * shell)}, xdraw::corner_radius{r + g});
    }
    // vidro liquido: a lente comeca forte e "assenta" junto com a escala
    const auto fx_base = xdraw::current_glass_fx();
    auto fx = fx_base;
    fx.lens = fx_base.lens * (1.f + 1.2f * (1.f - smooth(p / 0.85f)));
    xdraw::set_glass_fx(fx);
    dl.rect_filled_blurred(x, y, w, h, xdraw::corner_radius{r},
        xdraw::color{255, 255, 255, static_cast<std::uint8_t>(255.f * shell)});
    dl.rect_filled(x, y, w, h, bg.alpha(static_cast<std::uint8_t>(bg.a * shell)), xdraw::corner_radius{r});
    xdraw::set_glass_fx(fx_base);
    // brilho do vidro: luz caindo de cima, some antes da metade
    dl.rect_filled_gradient(x, y, w, std::min(h, 34.f),
        xdraw::color{255, 255, 255, static_cast<std::uint8_t>(10.f * shell)}, xdraw::color{255, 255, 255, static_cast<std::uint8_t>(10.f * shell)},
        xdraw::color{255, 255, 255, 0}, xdraw::color{255, 255, 255, 0}, xdraw::corner_radius{r, r, 0.f, 0.f});
    dl.rect(x, y, w, h, xdraw::color{255, 255, 255, static_cast<std::uint8_t>(26.f * shell)}, xdraw::corner_radius{r}, 1.f);
    dl.rect_filled(x + r, y + 0.5f, w - r * 2.f, 1.f, xdraw::color{255, 255, 255, static_cast<std::uint8_t>(34.f * shell)});
    return content;
}
}
