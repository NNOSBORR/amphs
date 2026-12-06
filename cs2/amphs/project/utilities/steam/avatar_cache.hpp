#pragma once
#include "steam.hpp"

namespace steam {
    // Present-thread cache. Pending Steam images are retried; no network waits
    // or repeated RGBA conversions in the player drawing loop.
    class avatar_cache {
        using clock = std::chrono::steady_clock;
        struct entry {
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture{};
            clock::time_point retry{}, used{};
        };
        std::unordered_map<std::uint64_t, entry> m_entries;
        ID3D11Device* m_device{};
        clock::time_point m_next_request{};
    public:
        void clear() { m_entries.clear(); m_next_request = {}; }

        ID3D11ShaderResourceView* get(std::uint64_t steam_id, clock::time_point now = clock::now()) {
            if (!steam_id || !xdraw::device()) return nullptr;
            if (m_device != xdraw::device()) { clear(); m_device = xdraw::device(); }
            auto it = m_entries.find(steam_id);
            if (it == m_entries.end()) {
                if (m_entries.size() >= 128) {
                    auto oldest = std::min_element(m_entries.begin(), m_entries.end(),
                        [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
                    m_entries.erase(oldest);
                }
                it = m_entries.try_emplace(steam_id).first;
            }
            auto& e = it->second;
            e.used = now;
            if (e.texture || now < e.retry || now < m_next_request) return e.texture.Get();
            m_next_request = now + std::chrono::milliseconds(25);
            e.retry = now + std::chrono::seconds(2);
            const auto handle = friends::get_medium_friend_avatar(steam_id);
            if (handle <= 0) return nullptr;
            std::uint32_t width{}, height{};
            if (!utils::get_image_size(handle, &width, &height) || !width || !height || width > 256 || height > 256)
                return nullptr;
            std::vector<std::uint8_t> pixels(width * height * 4);
            if (!utils::get_image_rgba(handle, pixels.data(), static_cast<int>(pixels.size()))) return nullptr;
            e.texture = xdraw::create_srv_from_rgba(pixels.data(), static_cast<int>(width), static_cast<int>(height));
            return e.texture.Get();
        }
    };
}
