#pragma once
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace features::changer {
    // A generated glove material copies g_flWearAmount into g_fWearProgress.
    // Use that per-generation key to carry its palette across resource workers.
    // Material/output addresses are never retained for dereferencing or writing.
    class glove_tint_registry {
        // color[channel] valido quando mask bit channel esta setado
        struct palette { std::array<std::uint32_t, 8> color{}; std::uint8_t mask{}; };
        std::mutex mutex;
        std::unordered_map<std::uint32_t, palette> generations;
        std::unordered_map<std::uintptr_t, palette> materials;
    public:
        void publish(float wear, const std::array<std::uint32_t, 8>& colors, std::uint8_t mask) {
            if (!std::isfinite(wear) || wear < 0.f || wear > 1.f) return;
            std::lock_guard lock{mutex};
            const auto key=std::bit_cast<std::uint32_t>(wear);
            if (generations.size() >= 512 && !generations.contains(key)) generations.clear();
            generations[key]=palette{colors,mask};
        }
        bool observe(std::uintptr_t material, float wear) {
            if (!material) return false;
            std::lock_guard lock{mutex};
            const auto it=generations.find(std::bit_cast<std::uint32_t>(wear));
            if (it==generations.end()) {materials.erase(material);return false;}
            if (materials.size()>=1024 && !materials.contains(material)) materials.clear();
            materials[material]=it->second;
            return true;
        }
        // channel 0..7: g_vColorTint1..8 (legacy gloves/paints, csgo_customglove
        // with S_BACKWARDS_COMPATIBILITY=0 && S_TINT_ID=0) or g_vId1Color..8
        // (volatile_02 gloves: workshop glove_compositor, F_BACKWARDS_COMPATIBILITY=1
        // && F_TINT_ID=1). Which one the shader reads was checked per static combo
        // in csgo_customglove_pc_50_ps.vcs (2026-10-01).
        std::optional<std::array<float,3>> tint(std::uintptr_t material, int channel) {
            if (channel<0 || channel>7) return {};
            std::lock_guard lock{mutex};
            const auto it=materials.find(material);
            if (it==materials.end()) return {};
            if (!(it->second.mask & (1u << channel))) return {};
            const auto color=it->second.color[channel];
            return std::array<float,3>{float(color&255)/255.f,float((color>>8)&255)/255.f,float((color>>16)&255)/255.f};
        }
        void clear() {std::lock_guard lock{mutex};materials.clear();generations.clear();}
    };
    inline glove_tint_registry g_glove_tints;
    inline std::atomic_int g_glove_trace_remaining{0};
}
