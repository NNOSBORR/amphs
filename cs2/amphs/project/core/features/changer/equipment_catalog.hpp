#pragma once

#include <charconv>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace features::changer::equipment {
enum class category { music, medal, graffiti };
struct entry {
    category type{};
    int def{}, kit{}, rarity{3};
    std::string name, token, image, search;
    std::string key() const { return std::to_string(def) + ":" + std::to_string(kit); }
};

namespace kv {
struct node {
    std::string value;
    std::unordered_map<std::string, node> children;
    const node& at(const std::string& key) const {
        static const node empty;
        const auto it = children.find(key);
        return it == children.end() ? empty : it->second;
    }
};
class reader {
    std::string_view source;
    std::size_t pos{}, count{};
    bool failed{};
    bool next(std::string& token) {
        token.clear();
        while (pos < source.size()) {
            if (std::isspace(static_cast<unsigned char>(source[pos]))) { ++pos; continue; }
            if (source.substr(pos, 2) == "//") {
                pos = source.find('\n', pos);
                if (pos == std::string_view::npos) pos = source.size();
                continue;
            }
            break;
        }
        if (pos == source.size()) return false;
        if (source[pos] == '{' || source[pos] == '}') { token += source[pos++]; return true; }
        if (source[pos] == '"') {
            ++pos;
            while (pos < source.size()) {
                const char ch = source[pos++];
                if (ch == '"') return true;
                if (ch == '\\' && pos < source.size() && (source[pos] == '"' || source[pos] == '\\'))
                    token += source[pos++];
                else token += ch;
            }
            failed = true;
            return false;
        }
        while (pos < source.size() && !std::isspace(static_cast<unsigned char>(source[pos])) &&
               source[pos] != '{' && source[pos] != '}') token += source[pos++];
        return !token.empty();
    }
    bool read(node& out, unsigned depth) {
        if (depth > 64) return false;
        std::string key, value;
        while (next(key)) {
            if (key == "}") return depth != 0;
            if (key == "{" || !next(value) || ++count > 1000000) return false;
            if (value == "{") {
                // Repeated schema sections merge, including later operations.
                if (!read(out.children[key], depth + 1)) return false;
            } else if (value == "}") return false;
            else out.children[key].value = value;
        }
        return depth == 0 && !failed;
    }
public:
    explicit reader(std::string_view text) : source(text) {}
    bool parse(node& out) { return source.size() <= 32 * 1024 * 1024 && read(out, 0); }
};
inline int integer(std::string_view value) {
    int result{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    return error == std::errc{} && end == value.data() + value.size() ? result : 0;
}
inline std::string inherited(const node& item, const node& prefabs, const std::string& field, unsigned depth = 0) {
    if (depth > 16) return {};
    if (const auto it = item.children.find(field); it != item.children.end()) return it->second.value;
    const auto& names = item.at("prefab").value;
    std::string result;
    for (std::size_t start = 0; start < names.size();) {
        const auto end = names.find(' ', start);
        const auto name = names.substr(start, end == std::string::npos ? end : end - start);
        auto candidate = inherited(prefabs.at(name), prefabs, field, depth + 1);
        if (!candidate.empty()) result = std::move(candidate);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return result;
}
}

inline std::vector<entry> parse_catalog(std::string_view text) {
    kv::node document;
    if (!kv::reader(text).parse(document)) return {};
    const auto& root = document.at("items_game");
    const auto& prefabs = root.at("prefabs");
    int music_def{}, spray_def{};
    std::vector<entry> out;
    for (const auto& [id, item] : root.at("items").children) {
        const int def = kv::integer(id);
        if (def <= 0 || def > 32767) continue;
        const auto slot = kv::inherited(item, prefabs, "flexible_loadout_slot");
        if (slot == "musickit" && item.at("baseitem").value != "1") music_def = def;
        if (slot == "spray0") spray_def = def;
        if (slot != "flair0") continue;
        const auto image = kv::inherited(item, prefabs, "image_inventory");
        if (!image.empty() && !image.starts_with("econ/")) continue;
        out.push_back({category::medal, def, 0, 6, item.at("name").value,
            kv::inherited(item, prefabs, "item_name"), image, {}});
    }
    if (music_def) for (const auto& [id, item] : root.at("music_definitions").children) {
        const auto kit = kv::integer(id);
        const auto& image = item.at("image_inventory").value;
        if (kit > 0 && image.starts_with("econ/")) out.push_back({category::music, music_def, kit, 3,
            item.at("name").value, item.at("loc_name").value, image, {}});
    }
    if (spray_def) for (const auto& [id, item] : root.at("sticker_kits").children) {
        const auto kit = kv::integer(id);
        const auto& token = item.at("item_name").value;
        const auto& material = item.at("sticker_material").value;
        if (kit > 0 && (token.starts_with("#SprayKit_") || item.at("name").value.starts_with("spray_")) && !material.empty())
            out.push_back({category::graffiti, spray_def, kit, 1, item.at("name").value,
                token, "econ/stickers/" + material, {}});
    }
    return out;
}
}
