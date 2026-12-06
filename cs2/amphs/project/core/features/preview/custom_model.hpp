#pragma once
#include <string>
#include <string_view>

namespace features::preview::custom_model {
// Engine-relative compiled-model source names only. No traversal, JS controls,
// absolute paths or unbounded strings from imported configuration files.
[[nodiscard]] inline bool safe_path(std::string_view path) {
    if (path.empty() || path.size() > 240 || !path.ends_with(".vmdl") || path.front() == '/') return false;
    for (const unsigned char ch : path)
        if (ch < 32 || ch >= 127 || ch == ':' || ch == '\\') return false;
    std::size_t start{};
    while (start < path.size()) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == path.npos ? path.size() - start : end - start);
        if (part.empty() || part == "." || part == "..") return false;
        if (end == path.npos) break;
        start = end + 1;
    }
    return true;
}
// Contents for a single-quoted JS literal (quotes supplied by the script).
[[nodiscard]] inline std::string js_escape(std::string_view value) {
    std::string out;
    for (const unsigned char ch : value) {
        if (ch == '\\' || ch == '\'') { out += '\\'; out += static_cast<char>(ch); }
        else if (ch < 32 || ch >= 127) {
            constexpr char hex[] = "0123456789abcdef";
            out += "\\x"; out += hex[ch >> 4]; out += hex[ch & 15];
        } else out += static_cast<char>(ch);
    }
    return out;
}
}
