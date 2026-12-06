#pragma once
#include <chrono>
#include <string>
#include <string_view>

namespace session {
// Calendar-day countdown, matching the loader's local-date convention.
inline std::string subscription_label(std::string_view expiry, bool unlimited,
                                      std::chrono::year_month_day today) {
    if (unlimited) return "Unlimited";
    if (expiry.size() < 10 || expiry[4] != '-' || expiry[7] != '-') return "Sub: --";
    const auto number = [&](size_t start, size_t count) {
        int result = 0;
        for (size_t i = start; i < start + count; ++i) {
            if (expiry[i] < '0' || expiry[i] > '9') return -1;
            result = result * 10 + expiry[i] - '0';
        }
        return result;
    };
    const int y = number(0, 4), m = number(5, 2), d = number(8, 2);
    if (y < 1 || m < 1 || d < 1) return "Sub: --";
    const std::chrono::year_month_day end{std::chrono::year{y},
        std::chrono::month{static_cast<unsigned>(m)}, std::chrono::day{static_cast<unsigned>(d)}};
    if (!end.ok() || !today.ok()) return "Sub: --";
    const auto days = (std::chrono::sys_days{end} - std::chrono::sys_days{today}).count();
    if (days < 0) return "Expired";
    if (days == 0) return "Ends today";
    return "Sub: " + std::to_string(days) + "d";
}
}
