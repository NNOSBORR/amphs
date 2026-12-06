#include <pch/pch.hpp>
#include <utilities/memory/memory.hpp>
#include <utilities/addresses/addresses.hpp>
#include <core/systems/systems.hpp>
#include <core/settings.hpp>
#include <protection/game_addresses.hpp>
#include "../world.hpp"
#include "../weather_controls.hpp"
#include "../sky_lightning.hpp"
#include "../rain_audio.hpp"

namespace features::world {
    namespace {
        struct particle_transform {
            float px{}, py{}, pz{}, pw{};
            float qx{}, qy{}, qz{}, qw{1.0f};
        };
        static_assert(sizeof(particle_transform) == 0x20);

        // Keep SEH in leaf wrappers: no C++ objects requiring unwind inside __try.
        // An engine fault suspends only that effect; it is never retried every frame.
        template <typename... A>
        bool invoke(std::uintptr_t address, A... args) {
            if (!address) return false;
            __try { memory::call<void>(address, args...); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        template <typename... A>
        bool invoke_bool(std::uintptr_t address, A... args) {
            if (!address) return false;
            __try { return memory::call<bool>(address, args...); }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }
        bool finite(const math::vector3& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }
        float bounded(float value, float fallback, float low, float high) {
            return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
        }

        bool set_cp(std::uintptr_t manager, std::uint32_t handle, int index, const math::vector3& value) {
            return invoke_bool(PATTERN(patterns::particle_set_control_point), manager, handle, index, &value, 0);
        }

        // rain_fx_v4 (tools/rainfx/generate.py, desenho da chuva da neverwin RE 10-28).
        // quantity 10..300% -> density 10..100 (100% = 50), speed 0.1..3x -> 10..100
        // (1x = 50), size 0.25..3x -> espessura 20..100 (1x = 45), as escalas do vpcf.
        bool update_rain(std::uintptr_t manager, std::uint32_t handle, const math::vector3& origin,
                         const world_weather::controls& controls, const xdraw::color& color) {
            const auto& config = settings::g_world.m_weather;
            const float density = std::clamp(controls.quantity * 50.0f, 10.0f, 100.0f);
            const float speed = std::clamp(controls.speed * 50.0f, 10.0f, 100.0f);
            const float size = std::clamp(controls.size * 45.0f, 20.0f, 100.0f);

            // CP3 gravidade (speed-10)*5+450, inclinada pelo vento ate max tilt; CP8.x balanco.
            const float gravity = (speed - 10.0f) * 5.0f + 450.0f;
            math::vector3 fall{0.0f, 0.0f, -gravity};
            float sway = 0.0f;
            if (config.wind.value) {
                const auto direction = bounded(config.wind_direction.value, 0, 0, 360) * std::numbers::pi_v<float> / 180.0f;
                const auto strength = bounded(config.wind_strength.value, 0, 0, 5) / 5.0f;
                const auto turbulence = bounded(config.wind_turbulence.value, 0, 0, 5) / 5.0f;
                float vx = strength * std::cos(direction), vy = strength * std::sin(direction);
                const auto t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() * 0.6;
                vx += turbulence * 0.9f * static_cast<float>(0.60 * std::sin(t * .90 + .3) + .30 * std::sin(t * 2.30 + 1.7) + .15 * std::sin(t * 5.10 + 4.2));
                vy += turbulence * 0.9f * static_cast<float>(0.60 * std::sin(t * 1.10 + 2) + .30 * std::sin(t * 2.70 + .5) + .15 * std::sin(t * 4.60 + 3.1));
                const float magnitude = std::sqrt(vx * vx + vy * vy);
                if (magnitude > 1e-4f) {
                    const float tilt = std::min(magnitude, 1.0f) * bounded(config.rain_max_tilt.value, 80, 0, 85)
                        * std::numbers::pi_v<float> / 180.0f;
                    const float lateral = std::sin(tilt) * gravity;
                    fall = {vx / magnitude * lateral, vy / magnitude * lateral, -std::cos(tilt) * gravity};
                    sway = (turbulence * 0.65f + 0.35f) * std::min(magnitude, 1.0f);
                }
            }

            // CP10 taxa dos aneis (dentro 0..450, meio ..850, fora ..1350): center bias
            // tira dos de fora e soma no de dentro.
            const float d = (density - 10.0f) / 90.0f;
            const float bias = bounded(config.rain_center_bias.value, 35, 0, 100) * 0.01f;
            const float middle = d * 209.0f + 26.0f, outer = d * 140.0f + 15.0f;
            const math::vector3 rates{(middle * 0.9f + outer * 0.98f) * bias + (d * 259.0f + 31.0f),
                (1.0f - bias * 0.9f) * middle, (1.0f - bias * 0.98f) * outer};

            // CP5 (splash, ripples, mist): sem "rain effects" fica o padrao da neverwin
            // (respingo + anel, sem nevoa); com ele, os amounts do popup.
            const bool fx = config.rain_fx.value;
            const math::vector3 impact{fx ? bounded(config.rain_splash.value, 1, 0, 2) : 1.0f,
                fx ? bounded(config.rain_ripples.value, 1, 0, 2) : 1.0f, fx ? bounded(config.rain_mist.value, .6f, 0, 2) : 0.0f};
            // CP6 = olho + 10000 pra cima (EYE_CP/EYE_LIFT em tools/rainfx): impacto acima
            // do olho some — e gota morrendo em clip invisivel / teto do ceu (anel no ar).
            const math::vector3 eye_lift{origin.x, origin.y, origin.z + 64.0f + 10000.0f};
            const auto& glow = config.rain_glow_color.value;
            const math::vector3 glow_rgb{static_cast<float>(glow.r), static_cast<float>(glow.g), static_cast<float>(glow.b)};
            const math::vector3 motion{sway, config.rain_glow.value ? static_cast<float>(glow.a) : 0.0f, 0.0f};

            return set_cp(manager, handle, 3, fall)
                && set_cp(manager, handle, 4, {static_cast<float>(color.a), size, speed})
                && set_cp(manager, handle, 5, impact)
                && set_cp(manager, handle, 6, eye_lift)
                && set_cp(manager, handle, 7, glow_rgb)
                && set_cp(manager, handle, 8, motion)
                && set_cp(manager, handle, 10, rates);
        }
    }

    void weather::on_frame_stage_notify() {
        diag::probe_scope probe;
        auto& config = settings::g_world.m_weather;
        config.migrate_selection();
        config.migrate_controls();
        rain_audio::tick_thunder();
        if (!config.enabled.value && !config.lightning.value) { release(); return; }
        if (!systems::g_local.get().is_valid() || !systems::g_view.has_camera()) {
            release();
            return;
        }
        const auto rules = memory::safe_read<std::uintptr_t>(addresses::globals::game_rules).value_or(0);
        const auto manager = memory::safe_read<std::uintptr_t>(addresses::globals::particle_manager).value_or(0);
        const auto pawn = systems::g_local.get().view_pawn();
        if (!rules || !manager || !pawn) { release(); return; }
        const auto round = memory::safe_read<float>(rules + SCHEMA("C_CSGameRules", "m_fRoundStartTime"_hash));
        const auto node = memory::safe_read<std::uintptr_t>(pawn + SCHEMA("C_BaseEntity", "m_pGameSceneNode"_hash)).value_or(0);
        if (!round || !std::isfinite(*round) || !node) { release(); return; }
        const auto origin = memory::safe_read<math::vector3>(node + SCHEMA("CGameSceneNode", "m_vecAbsOrigin"_hash));
        if (!origin || !finite(*origin)) { release(); return; }
        if (*round != m_last_round_start_time) {
            release();
            m_last_round_start_time = *round;
        }
        for (std::size_t i = 0; i < m_particles.size(); ++i) {
            auto& state = m_particles[i];
            const bool selected = config.enabled.value && config.effects[i];
            if (state.selected != selected) {
                release_particle(state);
                state = {};
                state.selected = selected;
            }
            if (!state.selected) continue;
            if (state.effect_index != invalid_effect_index && state.manager != manager) {
                // Never send an old map's handle to its replacement manager.
                state.effect_index = invalid_effect_index;
                state.manager = 0;
                state.faulted = true;
            }
            if (!state.faulted && state.failures < 3)
                update_particles(state, i, manager, *origin);
        }
        update_lightning(manager, *origin);
        // som so com a chuva de particulas viva (mesma regra do splash/ripple)
        const auto rain = static_cast<std::size_t>(world_weather::index(world_weather::type::rain));
        const bool rain_alive = config.enabled.value && config.effects[rain] && m_particles[rain].effect_index != invalid_effect_index;
        rain_audio::update(rain_alive && config.rain_fx.value && config.rain_sound.value, config.rain_sound_volume.value, *origin, pawn);
    }

    void weather::release() {
        diag::probe_scope probe;
        rain_audio::stop();
        for (auto& state : m_particles) {
            release_particle(state);
            state = {};
        }
        m_last_round_start_time = 0.0f;
        release_particle(m_lightning);
        m_lightning = {};
        m_lightning_event = ~std::uint64_t{};
    }

    void weather::create_particle(particle_state& state, const char* path, std::uintptr_t manager) {
        const auto now = std::chrono::steady_clock::now();
        if (now < state.next_attempt || state.faulted || state.failures >= 3) return;
        state.next_attempt = now + std::chrono::seconds(1);
        ++state.failures;
        const auto init = PATTERN(patterns::init_particle_path_buffer_alt);
        const auto load = PATTERN(patterns::resource_system_load);
        const auto create = PATTERN(patterns::particle_create_effect);
        if (!init || !load || !create || !PATTERN(patterns::particle_set_control_point) ||
            !PATTERN(patterns::particle_set_transform) || !PATTERN(patterns::particle_destroy_effect) ||
            !addresses::globals::resource_system) {
            diag::writef(diag::level::warning, "[weather] unavailable dependency; type=%s attempt=%u", path, state.failures);
            return;
        }
        struct buffer_string {
            std::uint32_t unknown1{};
            std::uint32_t unknown2{0xc00000c8};
            union { std::uintptr_t pointer; std::uint8_t data[0xc8]; } storage{};
            std::uintptr_t unknown3{}, unknown4{};
        } buffer{};
        if (!invoke(init, &buffer, path)) { diag::write(diag::level::error, "[weather] path initialization fault"); state.faulted = true; return; }
        buffer.unknown4 = 'fcpv';
        if (!invoke(load, addresses::globals::resource_system, &buffer, "")) { diag::write(diag::level::error, "[weather] resource load call fault"); state.faulted = true; return; }
        auto effect = invalid_effect_index;
        if (!invoke(create, manager, &effect, path, 8, 0ll, 0ll, 0ll, 0)) {
            diag::writef(diag::level::error, "[weather] create fault; path=%s", path);
            state.faulted = true;
            return;
        }
        if (effect == invalid_effect_index) {
            diag::writef(diag::level::warning, "[weather] create returned invalid handle; path=%s attempt=%u", path, state.failures);
            return;
        }
        state.effect_index = effect;
        state.manager = manager;
        // Failures reset after a successful parameter update, not merely allocation.
    }

    void weather::update_particles(particle_state& state, std::size_t index, std::uintptr_t manager, const math::vector3& origin) {
        if (state.effect_index == invalid_effect_index) create_particle(state, world_weather::effects[index].path, manager);
        if (state.effect_index == invalid_effect_index || state.faulted) return;
        const auto& config = settings::g_world.m_weather;
        bool ok = true;
        const bool is_rain = world_weather::effects[index].id == world_weather::type::rain;
        if (is_rain) {
            // rain_fx_v4: o sistema fica sempre reto no player (identidade); o vento
            // inclina a gravidade (CP3) e balanca as gotas (CP8) em update_rain.
            const particle_transform transform{origin.x, origin.y, origin.z};
            ok = invoke_bool(PATTERN(patterns::particle_set_transform), manager, state.effect_index, 0, &transform, 0);
        } else {
            ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, state.effect_index, 0, &origin, 0);
        }
        const auto& effect = config.per_effect[index];
        const math::vector3 color{static_cast<float>(effect.color.value.r), static_cast<float>(effect.color.value.g), static_cast<float>(effect.color.value.b)};
        if (ok) ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, state.effect_index, 1, &color, 0);
        const auto controls = world_weather::sanitize_controls(effect.quantity.value, effect.speed.value, effect.size.value);
        // Rain and snow retain their original collision; the toggle extends it to decorations.
        const auto id = world_weather::effects[index].id;
        const bool collide = config.collision.value || id == world_weather::type::rain || id == world_weather::type::snow;
        const math::vector3 parameters{controls.quantity, controls.speed, collide ? 1.0f : 0.0f};
        if (ok) ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, state.effect_index, 2, &parameters, 0);
        if (is_rain) {
            if (ok) ok = update_rain(manager, state.effect_index, origin, controls, effect.color.value);
        } else {
            math::vector3 acceleration{0, 0, id == world_weather::type::snow ? -50.0f : 0.0f};
            // Gusts act as real acceleration, so they move live particles, not just new spawns.
            if (config.wind.value) {
                const float direction = bounded(config.wind_direction.value, 0, 0, 360) * std::numbers::pi_v<float> / 180;
                const float strength = bounded(config.wind_strength.value, 0, 0, 5) * 6;
                const float turbulence = bounded(config.wind_turbulence.value, 0, 0, 5) * 2;
                const auto t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
                acceleration.x = strength * std::cos(direction) + turbulence * static_cast<float>(std::sin(t*.7));
                acceleration.y = strength * std::sin(direction) + turbulence * static_cast<float>(std::sin(t*.93+1.7));
            }
            if (ok) ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, state.effect_index, 3, &acceleration, 0);
            const math::vector3 appearance{controls.size, 0, 0};
            if (ok) ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, state.effect_index, 4, &appearance, 0);
        }
        if (!ok) {
            diag::writef(diag::level::error, "[weather] control-point update rejected/faulted; handle=%u path=%s", state.effect_index, world_weather::effects[index].path);
            release_particle(state);
            state.faulted = true; // restart after selection/enable changes or level teardown
        } else state.failures = 0;
    }

    void weather::update_lightning(std::uintptr_t manager, const math::vector3& /*origin*/) {
        const auto& config = settings::g_world.m_weather;
        const float intensity = bounded(config.lightning_intensity.value, 1, 0, 3);
        if (!config.lightning.value || intensity <= 0) {
            release_particle(m_lightning); m_lightning = {}; m_lightning_event = ~std::uint64_t{};
            return;
        }
        if (m_lightning.effect_index != invalid_effect_index && m_lightning.manager != manager) {
            m_lightning.effect_index = invalid_effect_index; m_lightning.manager = 0; m_lightning.faulted = true;
        }
        if (m_lightning.faulted || m_lightning.failures >= 3) return;
        const auto now = sky_lightning::seconds_now();
        const auto frequency = sky_lightning::frequency_for_interval(config.lightning_interval.value);
        const auto strike = sky_lightning::event_at(now, frequency);
        if (strike.age < 0 || strike.age > .70) { release_particle(m_lightning); return; }
        if (m_lightning_event != strike.cycle && strike.age < .30) {
            release_particle(m_lightning);
            m_lightning_event = strike.cycle;
            const auto angles = systems::g_view.angles();
            const auto camera = systems::g_view.origin();
            if (!finite(angles) || !finite(camera)) return;
            const float yaw = (angles.y + (static_cast<float>((strike.seed >> 24) & 255) / 255 - .5f) * 32) * std::numbers::pi_v<float> / 180;
            const float elevation = std::clamp(-angles.x + 12, 32.0f, 70.0f) * std::numbers::pi_v<float> / 180;
            // A world-space cloud bolt within the local sky volume, not a sprite
            // 5000 units away (often beyond a map's sky geometry). Endpoints stay
            // fixed after birth; native depth testing still occludes structures.
            constexpr float distance = 1000.0f;
            const math::vector3 center{camera.x + distance * std::cos(elevation) * std::cos(yaw),
                camera.y + distance * std::cos(elevation) * std::sin(yaw), camera.z + distance * std::sin(elevation)};
            const math::vector3 right{-std::sin(yaw), std::cos(yaw), 0};
            const float slant = (static_cast<float>((strike.seed >> 32) & 255) / 255 - .5f) * 200;
            m_lightning_points[0] = {center.x - right.x * slant, center.y - right.y * slant, center.z + 280};
            m_lightning_points[1] = {center.x + right.x * slant, center.y + right.y * slant, center.z - 230};
            for (int branch = 0; branch < 3; ++branch) {
                const float t = .24f + branch * .22f;
                const auto& top = m_lightning_points[0]; const auto& bottom = m_lightning_points[1];
                auto& root = m_lightning_points[2 + branch * 2];
                root = {top.x + (bottom.x-top.x)*t, top.y + (bottom.y-top.y)*t, top.z + (bottom.z-top.z)*t};
                const float side = (branch == 1 ? -1.0f : 1.0f) * (120 + branch * 30);
                m_lightning_points[3 + branch * 2] = {root.x + right.x * side, root.y + right.y * side, root.z - 110 - branch * 15};
            }
            m_lightning_center = center;
            m_lightning_natural = config.lightning_style.value == 0;
            if (config.thunder_sound.value)
                rain_audio::on_lightning(strike.seed, config.thunder_sound_volume.value, intensity);
            if (m_lightning_natural) {
                // Gerador procedural do motor (C_OP_LightningSnapshotGenerator),
                // a mesma receita do raio do pet/galinha escalada ~6x: CP0 e o
                // centro, CP1/CP2 (topo/base) saem dos operadores da propria
                // particula. Zigue-zague e galhos mudam a cada raio.
                create_particle(m_lightning, "particles/embedded/lightning_sky_v4.vpcf", manager);
                if (m_lightning.effect_index != invalid_effect_index)
                    diag::writef(diag::level::info, "[weather] natural lightning created; handle=%u", m_lightning.effect_index);
            } else {
                create_particle(m_lightning, "particles/embedded/lightning_native_v3.vpcf", manager);
                if (m_lightning.effect_index != invalid_effect_index)
                    diag::writef(diag::level::info, "[weather] native lightning created; handle=%u points=8", m_lightning.effect_index);
            }
        }
        if (m_lightning.effect_index == invalid_effect_index) return;
        if (m_lightning_natural) {
            // so o centro: CP1/CP2 sao dos operadores (nao sobrescrever)
            if (!invoke_bool(PATTERN(patterns::particle_set_control_point), manager, m_lightning.effect_index, 0, &m_lightning_center, 0)) {
                diag::write(diag::level::error, "[weather] natural lightning control-point update rejected/faulted");
                release_particle(m_lightning); m_lightning.faulted = true;
            } else m_lightning.failures = 0;
            return;
        }
        const float flash = sky_lightning::intensity_at(now, true, frequency, intensity);
        const math::vector3 color{205, 225, 255};
        const float fade = static_cast<float>(std::clamp((.70 - strike.age) / .20, 0.0, 1.0));
        const math::vector3 appearance{std::min(1.0f, intensity * .30f + flash * 1.5f) * fade, 0, 0};
        bool ok = true;
        for (int cp = 0; cp < static_cast<int>(m_lightning_points.size()) && ok; ++cp)
            ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, m_lightning.effect_index, cp, &m_lightning_points[cp], 0);
        if (ok) ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, m_lightning.effect_index, 8, &appearance, 0);
        if (ok) ok = invoke_bool(PATTERN(patterns::particle_set_control_point), manager, m_lightning.effect_index, 9, &color, 0);
        if (!ok) {
            diag::write(diag::level::error, "[weather] native lightning control-point update rejected/faulted");
            release_particle(m_lightning); m_lightning.faulted = true;
        } else m_lightning.failures = 0;
    }

    void weather::release_particle(particle_state& state) {
        const auto effect = state.effect_index;
        const auto owner = state.manager;
        // Invalidate first: cleanup must be idempotent even if the engine rejects destruction.
        state.effect_index = invalid_effect_index;
        state.manager = 0;
        if (effect == invalid_effect_index) return;
        const auto manager = memory::safe_read<std::uintptr_t>(addresses::globals::particle_manager).value_or(0);
        if (manager && manager == owner && !invoke(PATTERN(patterns::particle_destroy_effect), manager, effect, true, true))
            state.faulted = true;
    }
}
