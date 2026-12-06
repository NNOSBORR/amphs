#pragma once
#include <core/settings.hpp>
#include <charconv>

namespace features::changer::synchronization {
    using skin_map = settings::changer::skin_map_field::map_type;
    // Head fit order on the wire: scale, height, forward, side, pitch, yaw, roll.
    struct accessory_fit {
        float scale{1.f}, height{}, forward{}, side{}, pitch{}, yaw{}, roll{};
        bool operator==(const accessory_fit&) const = default;
    };
    struct accessories {
        int hat{}, eyewear{};
        accessory_fit hat_fit, eyewear_fit;
        bool any() const {return hat>0 || eyewear>0;}
        bool operator==(const accessories&) const = default;
    };
    struct loadout {
        skin_map ct, t;
        std::int16_t ct_agent{}, t_agent{};
        accessories acc;
        const skin_map& for_team(int team) const { return team == 2 ? t : ct; }
        std::int16_t agent(int team) const { return team == 2 ? t_agent : ct_agent; }
    };

    // Runtime code must never throw (manual-mapped DLL): every access below is
    // type-checked first, so nlohmann never raises.
    inline bool is_int(const nlohmann::json& j) {return j.is_number_integer();}
    inline bool is_num(const nlohmann::json& j) {return j.is_number();}
    inline bool keys_in(const nlohmann::json& j, std::initializer_list<std::string_view> allowed) {
        for (const auto& [key, value] : j.items())
            if (std::find(allowed.begin(), allowed.end(), std::string_view{key}) == allowed.end()) return false;
        return true;
    }
    inline bool has(const nlohmann::json& j, const char* key, bool(*check)(const nlohmann::json&)) {
        const auto it = j.find(key); return it != j.end() && check(*it);
    }
    inline bool skin_shape_valid(const nlohmann::json& s) {
        if (!s.is_object() || !keys_in(s, {"p","w","s","t","cc","c0","c1","c2","c3","c4","c5","c6","c7","st","kc"})) return false;
        if (!has(s,"p",is_int) || !has(s,"w",is_num) || !has(s,"s",is_int)) return false;
        for (const char* b : {"t","cc"}) {const auto it=s.find(b); if (it==s.end() || !it->is_boolean()) return false;}
        for (const char* c : {"c0","c1","c2","c3","c4","c5","c6","c7"}) {
            const auto it = s.find(c);
            if (it != s.end() && (!it->is_number_integer() || it->get<std::int64_t>() < 0 || it->get<std::int64_t>() > 0xFFFFFFFFll)) return false;
        }
        if (const auto st = s.find("st"); st != s.end()) {
            if (!st->is_array() || st->size() > 5) return false;
            for (const auto& e : *st)
                if (!e.is_object() || e.size() != 7 || !has(e,"sl",is_int) || !has(e,"k",is_int) || !has(e,"w",is_num) ||
                    !has(e,"sc",is_num) || !has(e,"r",is_num) || !has(e,"x",is_num) || !has(e,"y",is_num)) return false;
        }
        if (const auto kc = s.find("kc"); kc != s.end()) {
            if (!kc->is_object() || kc->size() != 5 || !has(*kc,"id",is_int) || !has(*kc,"sd",is_int) ||
                !has(*kc,"x",is_num) || !has(*kc,"y",is_num) || !has(*kc,"z",is_num)) return false;
        }
        return true;
    }

    // Unset colors (0xFFFFFFFF, also the decode default) stay off the wire. The
    // host's edge WAF answers 403 to bodies repeating UINT_MAX ~20 times, which a
    // full inventory (4 colors x 17 items) always did.
    inline nlohmann::json encode_map(const skin_map& skins) {
        auto j = settings::changer::skin_map_field::encode(skins);
        // c4..c7 follow the same rule, so a 4-colour skin still produces the
        // exact packet older builds accept. "ck" (local UI init marker) never
        // goes on the wire.
        for (auto& [def, s] : j.items()) {
            for (const char* c : {"c0","c1","c2","c3","c4","c5","c6","c7"})
                if (s.contains(c) && s[c].is_number_unsigned() && s[c].get<std::uint32_t>() == 0xFFFFFFFFu) s.erase(c);
            s.erase("ck");
        }
        return j;
    }
    inline bool decode_map(const nlohmann::json& j, skin_map& out) {
        if (!j.is_object() || j.size() > 96) return false;
        for (const auto& [key, value] : j.items()) {
            int def{};
            const auto [end, error] = std::from_chars(key.data(), key.data()+key.size(), def);
            if (error != std::errc{} || end != key.data()+key.size() || def <= 0 || def > 32767 ||
                key != std::to_string(def) || !skin_shape_valid(value)) return false;
        }
        settings::changer::skin_map_field::decode(j,out);
        // Network packets use one canonical representation. Partial config recovery,
        // duplicate sticker slots, narrowed IDs and unknown fields are rejected.
        if (encode_map(out) != j && settings::changer::skin_map_field::encode(out) != j) return false;
        for (const auto& [def,s] : out) {
            if (s.paint_kit_id < 0 || s.paint_kit_id > 1000000 || s.seed < 0 || s.seed > 1000 ||
                !std::isfinite(s.wear) || s.wear < 0 || s.wear > 1) return false;
            for (const auto& st : s.stickers) if (st.active()) {
                if (st.kit > 1000000 || !std::isfinite(st.wear) || st.wear < 0 || st.wear > 1 ||
                    !std::isfinite(st.scale) || st.scale < .1f || st.scale > 5 ||
                    !std::isfinite(st.rotation) || std::abs(st.rotation) > 180 ||
                    !std::isfinite(st.offset_x) || std::abs(st.offset_x) > .5f ||
                    !std::isfinite(st.offset_y) || std::abs(st.offset_y) > .5f) return false;
            }
            const auto& k=s.keychain;
            if (k.active() && (k.id>1000000 || k.seed<0 || k.seed>100000 ||
                !std::isfinite(k.offset_x) || std::abs(k.offset_x)>10 ||
                !std::isfinite(k.offset_y) || std::abs(k.offset_y)>10 ||
                !std::isfinite(k.offset_z) || std::abs(k.offset_z)>10)) return false;
        }
        return true;
    }

    inline nlohmann::json encode_fit(const accessory_fit& f) {
        return nlohmann::json::array({f.scale,f.height,f.forward,f.side,f.pitch,f.yaw,f.roll});
    }
    inline bool decode_fit(const nlohmann::json& j, accessory_fit& out) {
        if (!j.is_array() || j.size() != 7) return false;
        float v[7]{};
        for (std::size_t i = 0; i < 7; ++i) {
            if (!j[i].is_number()) return false;
            v[i] = j[i].get<float>();
            const float limit = i == 0 ? 3.f : i < 4 ? 15.f : 180.f;
            if (!std::isfinite(v[i]) || std::abs(v[i]) > limit || (i == 0 && v[i] < .25f)) return false;
        }
        out = {v[0],v[1],v[2],v[3],v[4],v[5],v[6]};
        return true;
    }
    inline nlohmann::json encode_accessories(const accessories& a) {
        return {{"h",a.hat},{"e",a.eyewear},{"hf",encode_fit(a.hat_fit)},{"ef",encode_fit(a.eyewear_fit)}};
    }
    inline bool decode_accessories(const nlohmann::json& j, accessories& out) {
        if (!j.is_object() || j.size() != 4 || !has(j,"h",is_int) || !has(j,"e",is_int)) return false;
        const auto hat = j.find("h")->get<std::int64_t>(), eyewear = j.find("e")->get<std::int64_t>();
        if (hat < 0 || hat > 63 || eyewear < 0 || eyewear > 63) return false;
        accessories next{static_cast<int>(hat), static_cast<int>(eyewear)};
        const auto hf = j.find("hf"), ef = j.find("ef");
        if (hf == j.end() || ef == j.end() || !decode_fit(*hf,next.hat_fit) || !decode_fit(*ef,next.eyewear_fit)) return false;
        out = next; return true;
    }

    inline bool decode_loadout(const nlohmann::json& j, loadout& out) {
        if (!j.is_object() || !keys_in(j, {"ct","t","agents","acc"})) return false;
        const auto ct = j.find("ct"), t = j.find("t");
        loadout next;
        if (ct == j.end() || t == j.end() || !decode_map(*ct,next.ct) || !decode_map(*t,next.t)) return false;
        if (const auto a = j.find("agents"); a != j.end()) {
            if(!a->is_object() || a->size()!=2) return false;
            for(const char* team:{"ct","t"}) {
                const auto value=a->find(team);
                if(value==a->end() || !value->is_number_integer() || value->get<std::int64_t>()<0 || value->get<std::int64_t>()>32767) return false;
            }
            next.ct_agent=a->find("ct")->get<std::int16_t>();
            next.t_agent=a->find("t")->get<std::int16_t>();
        }
        if (const auto acc = j.find("acc"); acc != j.end() && !decode_accessories(*acc,next.acc)) return false;
        out=std::move(next); return true;
    }
    inline std::uint64_t steam_id(std::string_view s) {
        std::uint64_t id{};
        auto [end,error]=std::from_chars(s.data(),s.data()+s.size(),id);
        return error==std::errc{} && end==s.data()+s.size() && s.size()==17 &&
            id>76561197960265728ull && id<=76561202255233023ull ? id : 0;
    }
}
