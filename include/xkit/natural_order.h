#pragma once
// Names in the order people expect: "Episode 2" before "Episode 10", capitals or not, and a
// Korean one from a Mac (written letter by letter) where it would be if it were typed here.

#include "shared/hangul_names.h"

#include <string_view>

namespace fbx::xkit {

[[nodiscard]] inline int compareNames(std::string_view a, std::string_view b) noexcept {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    const auto by_letters = [](std::string_view s) {
        for (size_t at = 0; (at = s.find('\xE1', at)) != std::string_view::npos && at + 1 < s.size(); ++at)
            if (s[at + 1] >= '\x84' && s[at + 1] <= '\x87') return true;
        return false;
    };
    if (by_letters(a) || by_letters(b)) {
        const std::string x = fbx::shared::wholeSyllables(a), y = fbx::shared::wholeSyllables(b);
        if (x != a || y != b) {
            const int c = compareNames(x, y);
            return c != 0 ? c : a.compare(b);
        }
    }
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            while (i < a.size() && a[i] == '0') ++i;
            while (j < b.size() && b[j] == '0') ++j;
            size_t m = i, n = j;
            while (m < a.size() && digit(a[m])) ++m;
            while (n < b.size() && digit(b[n])) ++n;
            if (m - i != n - j) return m - i < n - j ? -1 : 1;
            if (const int c = a.substr(i, m - i).compare(b.substr(j, n - j)); c != 0) return c;
            i = m;
            j = n;
            continue;
        }
        const auto x = static_cast<unsigned char>(lower(a[i++])), y = static_cast<unsigned char>(lower(b[j++]));
        if (x != y) return x < y ? -1 : 1;
    }
    if (i < a.size() || j < b.size()) return j < b.size() ? -1 : 1;
    return a.compare(b);
}
[[nodiscard]] inline bool nameBefore(std::string_view a, std::string_view b) noexcept { return compareNames(a, b) < 0; }

}  // namespace fbx::xkit
