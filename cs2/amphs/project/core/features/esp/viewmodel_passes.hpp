#pragma once
#include <core/settings.hpp>
#include <unordered_map>

namespace features::esp::detail {
    // `extra` cobre as layers que nao moram na chams_config do viewmodel (glow
    // legado, chams/overlay de luva): sem isso o pass nem roda e a layer da luva
    // sozinha nao pintava nada.
    inline bool viewmodel_active(const settings::esp::chams_config& cfg,bool extra) {
        return cfg.primary.enabled.value || cfg.overlay.enabled.value || extra;
    }
    template<class Base,class Overlay,class Original>
    void viewmodel_passes(const settings::esp::chams_config& cfg,
        const settings::esp::glow_target* glow,Base base,Overlay overlay,Original original) {
        if(cfg.primary.enabled.value)base(cfg.primary.color.value,settings::esp::to_visible_cham(cfg.primary.material.value));
        else original();
        if(cfg.overlay.enabled.value)overlay(cfg.overlay.color.value,settings::esp::to_visible_cham(cfg.overlay.material.value));
        if(glow)overlay(glow->color.value,settings::esp::cham_ids::fresnel_glow);
    }
    // Current objects only: never dereference a retained scene pointer on reset.
    // Owner handles include the engine serial, protecting against address reuse.
    class viewmodel_prepass {
        struct saved {std::uint32_t owner{};bool bit{};};
        std::unordered_map<std::uintptr_t,saved> objects;
    public:
        std::uint8_t update(std::uintptr_t object,std::uint32_t owner,std::uint8_t flags,bool active) {
            auto it=objects.find(object);
            if(it!=objects.end() && it->second.owner!=owner) {objects.erase(it);it=objects.end();}
            if(active) {
                if(it==objects.end()) {
                    if(objects.size()>=128)return flags;
                    objects.emplace(object,saved{owner,(flags&8)!=0});
                }
                return flags&~8u;
            }
            if(it==objects.end())return flags;
            const auto restored=static_cast<std::uint8_t>((flags&~8u)|(it->second.bit?8:0));
            objects.erase(it);return restored;
        }
        void clear(){objects.clear();}
    };
}
