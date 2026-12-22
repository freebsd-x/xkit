#pragma once

#include <ctime>
#include <string>

namespace fbx::xkit {

// A time or a day in the desktop's language. In English it is what `english`
// (a strftime format) makes, as each place has always shown it; in Korean the
// parts asked for, in Korean order: "2026년 12월 22일 화요일 오후 6:18".
enum LocalParts : unsigned {
    kYear      = 1u << 0,   // 2026년
    kMonthDay  = 1u << 1,   // 12월 22일
    kWeekday   = 1u << 2,   // 화요일
    kShortDay  = 1u << 3,   // (화), after the day
    kClock     = 1u << 4,   // 오후 6:18, or 18:18 with a 24-hour clock
};
std::string localTime(const std::tm& tm, const char* english, unsigned korean_parts, bool hour12) noexcept;

// The same, for any language ("ko" or not): for tests.
std::string localTimeIn(bool korean, const std::tm& tm, const char* english, unsigned korean_parts, bool hour12) noexcept;

}  // namespace fbx::xkit
