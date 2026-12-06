#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <numbers>

// Offline test for core/features/movement/blockbot_prediction.hpp (pure math).
namespace math {
struct vector3 { float x{}, y{}, z{}; };
}
#include "../project/core/features/movement/blockbot_prediction.hpp"

namespace d = features::movement::detail;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

constexpr float tick = 1.0f / 64.0f;

static bool finite(const math::vector3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
static float dist2d(const math::vector3& a, const math::vector3& b) { return std::hypot(a.x - b.x, a.y - b.y); }

static void straight_line() {
    d::blockbot_history h;
    for (int i = 0; i < 20; ++i) {
        const float t = i * tick;
        h.push({t, {100.f + 200.f * t, 50.f, 0.f}, {200.f, 0.f, 0.f}, true});
    }
    CHECK(h.size() == 20);
    const auto a = h.acceleration();
    CHECK(std::fabs(a.x) < 1.f && std::fabs(a.y) < 1.f);
    CHECK(h.strafe_period() == 0.f);
    const auto p = d::predict(h, 0.1f, 250.f);
    const float t_last = 19 * tick;
    const math::vector3 expect{100.f + 200.f * (t_last + 0.1f), 50.f, 0.f};
    std::printf("straight: predicted (%.2f, %.2f) expected (%.2f, %.2f)\n", p.origin.x, p.origin.y, expect.x, expect.y);
    CHECK(dist2d(p.origin, expect) < 0.5f);
    CHECK(std::fabs(p.velocity.x - 200.f) < 0.5f);
    // Duplicate (same time) is ignored.
    h.push({t_last, {999.f, 0.f, 0.f}, {200.f, 0.f, 0.f}, true});
    CHECK(h.size() == 20);
    CHECK(h.latest()->origin.x != 999.f);
}

static void accelerating() {
    // Starting from rest, accelerating at 800 u/s^2 along +y; ground cap 250.
    d::blockbot_history h;
    const float acc = 800.f;
    for (int i = 0; i < 10; ++i) {
        const float t = i * tick;
        h.push({t, {0.f, 0.5f * acc * t * t, 0.f}, {0.f, acc * t, 0.f}, true});
    }
    const auto a = h.acceleration();
    std::printf("accel: estimate (%.1f, %.1f)\n", a.x, a.y);
    CHECK(std::fabs(a.y - acc) < 5.f && std::fabs(a.x) < 1.f);
    const float t_last = 9 * tick, lead = 0.1f;
    const auto p = d::predict(h, lead, 250.f);
    const float v0 = acc * t_last;
    const float expect_y = 0.5f * acc * t_last * t_last + v0 * lead + 0.5f * acc * lead * lead;
    const float naive_y = 0.5f * acc * t_last * t_last + v0 * lead;
    std::printf("accel: predicted y %.2f expected %.2f (constant-velocity would be %.2f)\n", p.origin.y, expect_y, naive_y);
    CHECK(std::fabs(p.origin.y - expect_y) < 1.0f);
    CHECK(p.velocity.y <= 250.f + 0.01f);
    // Long lead must respect the 250 cap.
    const auto far = d::predict(h, 0.5f, 250.f);
    CHECK(std::hypot(far.velocity.x, far.velocity.y) <= 250.01f);
    // Decelerating to a stop must not reverse.
    d::blockbot_history s;
    for (int i = 0; i < 10; ++i) {
        const float t = i * tick;
        const float v = std::max(0.f, 100.f - 1500.f * t);
        s.push({t, {t * 100.f, 0.f, 0.f}, {v, 0.f, 0.f}, true});
    }
    const auto stop = d::predict(s, 0.25f, 250.f);
    CHECK(stop.velocity.x >= 0.f);
}

static void strafing() {
    // Forward at 150 u/s along +x, A/D lateral velocity 180*sin(w t) along y,
    // half period (flip interval) 0.2 s. Mean path is the line y = c.
    d::blockbot_history h;
    const float half = 0.2f, w = std::numbers::pi_v<float> / half, A = 180.f, fwd = 150.f;
    const float y_center = 300.f;
    float t_last{};
    for (int i = 0; i < 48; ++i) {
        const float t = 1.0f + i * tick;
        // y displacement integrates to -(A/w) cos(w t) about the centreline.
        const float y = y_center - (A / w) * std::cos(w * t);
        h.push({t, {fwd * t, y, 0.f}, {fwd, A * std::sin(w * t), 0.f}, true});
        t_last = t;
    }
    const float period = h.strafe_period(), amp = h.strafe_amplitude();
    std::printf("strafe: period %.3f (true %.3f) amplitude %.1f (true mean|l| %.1f)\n", period, half, amp, A * 2.f / std::numbers::pi_v<float>);
    CHECK(std::fabs(period - half) < 0.02f);
    CHECK(std::fabs(amp - A * 2.f / std::numbers::pi_v<float>) < 15.f);
    const float lead = 0.08f;
    const auto p = d::predict(h, lead, 250.f);
    const math::vector3 mean_path{fwd * (t_last + lead), y_center, 0.f};
    const auto& last = *h.latest();
    const math::vector3 naive{last.origin.x + last.velocity.x * lead, last.origin.y + last.velocity.y * lead, 0.f};
    std::printf("strafe: predicted (%.2f, %.2f) mean path (%.2f, %.2f) naive (%.2f, %.2f)\n",
                p.origin.x, p.origin.y, mean_path.x, mean_path.y, naive.x, naive.y);
    CHECK(dist2d(p.origin, mean_path) < 3.f);
    CHECK(dist2d(p.origin, mean_path) < dist2d(naive, mean_path));
    CHECK(std::fabs(p.velocity.x - fwd) < 5.f && std::fabs(p.velocity.y) < 5.f);

    // ADAD in place: mean path is the standing centre.
    d::blockbot_history s;
    for (int i = 0; i < 48; ++i) {
        const float t = 2.0f + i * tick;
        s.push({t, {-(A / w) * std::cos(w * t), 10.f, 0.f}, {A * std::sin(w * t), 0.f, 0.f}, true});
    }
    const auto q = d::predict(s, 0.1f, 250.f);
    std::printf("adad in place: predicted (%.2f, %.2f) period %.3f\n", q.origin.x, q.origin.y, s.strafe_period());
    CHECK(s.strafe_period() > 0.f);
    CHECK(dist2d(q.origin, {0.f, 10.f, 0.f}) < 3.f);
}

static void teleport_reset() {
    d::blockbot_history h;
    for (int i = 0; i < 12; ++i) {
        const float t = i * tick;
        h.push({t, {100.f * t, 0.f, 0.f}, {100.f, 0.f, 0.f}, true});
    }
    CHECK(h.size() == 12);
    // Respawn 1000u away: window restarts at the new sample.
    h.push({12 * tick, {1000.f, 1000.f, 0.f}, {0.f, 0.f, 0.f}, true});
    CHECK(h.size() == 1);
    const auto a = h.acceleration();
    CHECK(a.x == 0.f && a.y == 0.f);
    const auto p = d::predict(h, 0.1f, 250.f);
    CHECK(dist2d(p.origin, {1000.f, 1000.f, 0.f}) < 0.01f);
    // Long time gap also restarts the window.
    h.push({13 * tick, {1000.f, 1000.f, 0.f}, {0.f, 0.f, 0.f}, true});
    h.push({5.0f, {1001.f, 1000.f, 0.f}, {0.f, 0.f, 0.f}, true});
    CHECK(h.size() == 1);
    // Small backwards step (< max gap) is a duplicate: ignored.
    h.push({5.0f + tick, {1001.f, 1000.f, 0.f}, {0.f, 0.f, 0.f}, true});
    CHECK(h.size() == 2);
    h.push({5.0f - 0.1f, {1002.f, 1000.f, 0.f}, {0.f, 0.f, 0.f}, true});
    CHECK(h.size() == 2 && h.latest()->time == 5.0f + tick);
    // Large backwards jump (map change / reconnect clock): restart and keep the new sample.
    h.push({1.0f, {1003.f, 1000.f, 0.f}, {0.f, 0.f, 0.f}, true});
    CHECK(h.size() == 1 && h.latest()->time == 1.0f && h.latest()->origin.x == 1003.f);
    // ... and the history grows normally from the new clock.
    h.push({1.0f + tick, {1003.5f, 1000.f, 0.f}, {32.f, 0.f, 0.f}, true});
    CHECK(h.size() == 2);
    h.reset();
    CHECK(h.size() == 0 && h.latest() == nullptr);
    const auto empty = d::predict(h, 0.1f, 250.f);
    CHECK(finite(empty.origin) && finite(empty.velocity));
}

static void nan_input() {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    d::blockbot_history h;
    h.push({nan, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, true});
    h.push({0.f, {nan, 0.f, 0.f}, {0.f, 0.f, 0.f}, true});
    h.push({0.f, {0.f, 0.f, 0.f}, {0.f, inf, 0.f}, true});
    CHECK(h.size() == 0);
    for (int i = 0; i < 8; ++i)
        h.push({i * tick, {10.f * i, 0.f, 64.f}, {640.f, 0.f, 0.f}, false});
    h.push({8 * tick, {nan, nan, nan}, {nan, 0.f, 0.f}, false});
    CHECK(h.size() == 8);
    const float leads[] = {nan, inf, -1.f, 0.f, 0.1f, 1e30f};
    const float speeds[] = {nan, -5.f, 0.f, 250.f, inf};
    for (float lead : leads)
        for (float speed : speeds) {
            const auto p = d::predict(h, lead, speed);
            CHECK(finite(p.origin) && finite(p.velocity));
        }
    CHECK(finite(h.acceleration()));
    CHECK(std::isfinite(h.strafe_period()) && std::isfinite(h.strafe_amplitude()));
    // Airborne with no known floor falls ballistically; with floor it is clamped.
    d::blockbot_history air;
    air.push({0.f, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, true});
    air.push({tick, {0.f, 0.f, 5.f}, {0.f, 0.f, 300.f}, false});
    const auto j = d::predict(air, 0.5f, 250.f);
    CHECK(j.origin.z >= 0.f);
}

static void lead_time() {
    CHECK(std::fabs(d::blockbot_compose_lead_time(0.015625f, 0.030f, tick) - (0.015625f + 0.030f + tick)) < 1e-6f);
    CHECK(d::blockbot_compose_lead_time(0.1f, 0.5f, tick) == 0.25f);
    CHECK(d::blockbot_compose_lead_time(0.f, 0.f, tick) == tick);
    CHECK(d::blockbot_compose_lead_time(std::nanf(""), -1.f, tick) == 2.f * tick);
    CHECK(std::fabs(d::blockbot_compose_lead_time(std::nanf(""), 0.02f, tick) - (0.02f + tick)) < 1e-6f);
}

int main() {
    straight_line();
    accelerating();
    strafing();
    teleport_reset();
    nan_input();
    lead_time();
    if (g_failures) {
        std::printf("blockbot_prediction_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("PASS: blockbot_prediction_test\n");
    return 0;
}
