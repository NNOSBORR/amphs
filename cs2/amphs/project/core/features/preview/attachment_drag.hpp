#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace features::preview::attachment_drag {

struct delta { float x{}, y{}, z{}; };

// Keep the last consumed pointer coordinate, independently of texture readiness.
// Missed render frames therefore cannot discard motion or make release lose its final delta.
struct pointer_tracker {
    float x{}, y{};
    bool active{};
    void begin(float px,float py) { x=px; y=py; active=true; }
    delta consume(float px,float py) {
        if (!active || !std::isfinite(px) || !std::isfinite(py)) return {};
        const delta result{px-x,py-y,0.f}; x=px; y=py; return result;
    }
};


// Screen motion is measured in the visible part of the source texture. Zooming
// in must make placement finer, not multiply the attachment's apparent speed.
inline delta texture_delta(float dx, float dy, float width, float height,
                           float visible_u, float visible_v) {
    if (!std::isfinite(dx) || !std::isfinite(dy) || width < 8.f || height < 8.f)
        return {};
    return {dx / width * visible_u, dy / height * visible_v, 0.f};
}

inline delta charm_delta(delta screen, float yaw, float pitch, bool depth) {
    constexpr float radians = 0.017453292519943295f;
    const float cy = std::cos(yaw * radians), sy = std::sin(yaw * radians);
    const float cp = std::cos(pitch * radians), sp = std::sin(pitch * radians);
    // Default inspect plane: weapon X runs horizontally and Z runs upwards.
    // Inverse camera rotation keeps drag direction consistent after rotating.
    const float right = depth ? 0.f : screen.x * 20.f;
    const float up = depth ? 0.f : -screen.y * 20.f;
    const float forward = depth ? -screen.y * 20.f : 0.f;
    return {right * cy + up * sy * sp + forward * sy * cp,
            -right * sy + up * cy * sp + forward * cy * cp,
            up * cp - forward * sp};
}

template<class Skin> struct draft {
    Skin original{}, value{};
    std::int16_t def{};
    int team{};
    bool active{};

    bool matches(std::int16_t item, int side) const { return active && def == item && team == side; }
    void begin(const Skin& skin, std::int16_t item, int side) {
        original = value = skin;
        def = item;
        team = side;
        active = true;
    }
    bool changed() const { return active && value != original; }
    // A game-inventory equip or profile change during a drag takes precedence.
    bool can_commit(const Skin& current) const { return changed() && current == original; }
};

}
