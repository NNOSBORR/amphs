#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace features::esp::projectile_state {
// Configuration order differs from the legacy indicator registration order.
inline constexpr std::array<unsigned, 5> indicator_ids{0, 3, 4, 1, 5};

inline std::optional<float> remaining(int start_tick, float game_time, float lifetime)
{
    if (start_tick <= 0 || !std::isfinite(game_time) || !std::isfinite(lifetime) || lifetime <= 0)
        return std::nullopt;
    const float elapsed = game_time - static_cast<float>(start_tick) / 64.0f;
    if (elapsed < -0.25f) return std::nullopt;
    return std::clamp(lifetime - elapsed, 0.0f, lifetime);
}

template<class Toggle> void copy_toggle(Toggle& to, const Toggle& from)
{
    // Keep the destination registration, keybind and name intact.
    to.value = from.value;
    to.armed = from.armed;
}

template<class Overlay> void apply_to_all(Overlay& overlay, unsigned source)
{
    if (source >= indicator_ids.size()) return;
    const auto& src = overlay.get_group(source);
    const auto& indicator = overlay.m_indicator.get_group(indicator_ids[source]);
    for (unsigned i=0; i<indicator_ids.size(); ++i) {
        auto& dst = overlay.get_group(i);
        copy_toggle(overlay.group_toggle(i), overlay.group_toggle(source));
        dst.display.value = src.display.value;
        dst.max_distance.value = src.max_distance.value;
        dst.text_color.value = src.text_color.value;
        dst.icon_color.value = src.icon_color.value;
    }
    for (auto& dst : overlay.m_indicator.groups) {
        copy_toggle(dst.enabled, indicator.enabled);
        copy_toggle(dst.timer, indicator.timer);
        copy_toggle(dst.effect_timer, indicator.effect_timer);
        copy_toggle(dst.effect_icon, indicator.effect_icon);
        copy_toggle(dst.offscreen, indicator.offscreen);
        copy_toggle(dst.glow, indicator.glow);
        copy_toggle(dst.damage_self, indicator.damage_self);
        copy_toggle(dst.damage_enemy, indicator.damage_enemy);
        copy_toggle(dst.compact_damage, indicator.compact_damage);
        dst.offscreen_radius_x.value=indicator.offscreen_radius_x.value;
        dst.offscreen_radius_y.value=indicator.offscreen_radius_y.value;
        dst.offscreen_size.value=indicator.offscreen_size.value;
        dst.arrow_width.value=indicator.arrow_width.value;
        dst.arrow_height.value=indicator.arrow_height.value;
        dst.arc_color.value = indicator.arc_color.value;
        dst.icon_color.value = indicator.icon_color.value;
        dst.background_color.value = indicator.background_color.value;
        dst.glow_strength.value = indicator.glow_strength.value;
        copy_toggle(dst.show_distance, indicator.show_distance);
        dst.style.value = indicator.style.value;
        dst.pointer.value = indicator.pointer.value;
        dst.ring_thickness.value = indicator.ring_thickness.value;
        dst.danger_pulse.value = indicator.danger_pulse.value;
        dst.damage_color.value = indicator.damage_color.value;
        dst.self_color.value = indicator.self_color.value;
    }
}
}
