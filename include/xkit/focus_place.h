#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

// Where the keyboard was, for when the control that had it is gone: a list made anew has
// other controls in the same places. Only the choosing, with no window (and so tested alone).
namespace fbx::xkit::focus_place {

struct Stop {
    std::string role, label;
    float x{0}, y{0}, w{0}, h{0};
    [[nodiscard]] bool named(const Stop& o) const noexcept { return role == o.role && label == o.label; }
};

inline float apart(const Stop& a, const Stop& b) noexcept {
    return std::hypot(a.x + a.w / 2 - b.x - b.w / 2, a.y + a.h / 2 - b.y - b.h / 2);
}

// Is it the same page still, one list of it made anew? Half of what was there is there
// (`at`, which may be what was removed, doesn't count). Another page starts from its top.
inline bool samePage(const std::vector<Stop>& before, size_t at, const std::vector<Stop>& now) {
    size_t others = 0, there = 0;
    for (size_t i = 0; i < before.size(); ++i) {
        if (i == at) continue;
        ++others;
        there += std::any_of(now.begin(), now.end(), [&](const Stop& s) { return s.named(before[i]); });
    }
    return others > 0 && there * 2 >= others;
}

// The one that is what `was` was: of its name and kind, the nearest.
inline std::optional<size_t> same(const Stop& was, const std::vector<Stop>& now) {
    std::optional<size_t> best;
    for (size_t i = 0; i < now.size(); ++i)
        if (now[i].named(was) && (!best || apart(now[i], was) < apart(now[*best], was))) best = i;
    return best;
}

// The one that's now where `was` was, or nearest to it.
inline std::optional<size_t> nearest(const Stop& was, const std::vector<Stop>& now) {
    std::optional<size_t> best;
    for (size_t i = 0; i < now.size(); ++i)
        if (!best || apart(now[i], was) < apart(now[*best], was)) best = i;
    return best;
}

}  // namespace fbx::xkit::focus_place
