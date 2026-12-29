#pragma once
// A time of day as the user has chosen to see it (Settings > Date & Time: 12 or 24 hours),
// and one read as it's typed.
//
//     fbx::xkit::clockText(870, XApplication::hour12())   // "2:30 PM", "오후 2:30", "14:30"
#include "xkit/translator.h"
#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace fbx::xkit {

inline std::string clockTextIn(bool korean, int minutes, bool hour12) {
    const int all = (minutes % 1440 + 1440) % 1440, h = all / 60, m = all % 60;
    char b[32];
    if (!hour12) std::snprintf(b, sizeof(b), "%02d:%02d", h, m);
    else if (korean) std::snprintf(b, sizeof(b), "%s %d:%02d", h < 12 ? "오전" : "오후", h % 12 ? h % 12 : 12, m);
    else std::snprintf(b, sizeof(b), "%d:%02d %s", h % 12 ? h % 12 : 12, m, h < 12 ? "AM" : "PM");
    return b;
}
// (Minutes from midnight; in the desktop's language.)
inline std::string clockText(int minutes, bool hour12) { return clockTextIn(korean(), minutes, hour12); }

// "7:30", "730", "9 30", "7", "19:05", "2:30 pm", "2 PM", "오후 2:30" → minutes from midnight.
inline std::optional<int> clockFrom(std::string_view typed) {
    std::string s;
    for (const char c : typed) s += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    int half = 0;                                     // 1 before noon, 2 after
    for (const auto& [word, which] : {std::pair<std::string_view, int>{"오전", 1}, {"오후", 2}, {"a.m.", 1}, {"p.m.", 2}, {"am", 1}, {"pm", 2}})
        if (const size_t at = s.find(word); !half && at != s.npos) { half = which; s.replace(at, word.size(), " "); }
    const size_t from = s.find_first_not_of(' ');
    if (from == s.npos) return std::nullopt;
    s = s.substr(from, s.find_last_not_of(' ') - from + 1);
    std::string hour, minute;
    if (const size_t cut = s.find_first_of(":. "); cut != s.npos) {
        hour = s.substr(0, cut);
        minute = s.substr(cut + 1);
        minute.erase(0, std::min(minute.find_first_not_of(' '), minute.size()));
        if (minute.size() != 2) return std::nullopt;
    } else if (s.size() > 2) {
        hour = s.substr(0, s.size() - 2);
        minute = s.substr(s.size() - 2);
    } else hour = s;
    if (hour.empty() || hour.size() > 2 || (hour + minute).find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
    int h = std::stoi(hour);
    const int m = minute.empty() ? 0 : std::stoi(minute);
    if (h > 23 || m > 59) return std::nullopt;
    if (half && h <= 12) h = h % 12 + (half == 2 ? 12 : 0);
    else if (half == 1) return std::nullopt;          // ("14:30 am")
    return h * 60 + m;
}

}  // namespace fbx::xkit
