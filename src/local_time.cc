#include "xkit/local_time.h"
#include "xkit/translator.h"

#include <cstdio>

namespace fbx::xkit {

std::string localTimeIn(bool korean, const std::tm& tm, const char* english, unsigned parts, bool hour12) noexcept {
    if (!korean) {
        char b[128];
        return std::strftime(b, sizeof(b), english, &tm) ? std::string(b) : std::string();
    }
    static constexpr const char* kDays[] = {"일", "월", "화", "수", "목", "금", "토"};
    const char* day = kDays[(tm.tm_wday % 7 + 7) % 7];
    std::string out;
    const auto add = [&out](const std::string& s) { out += (out.empty() ? "" : " ") + s; };
    if (parts & kYear) add(std::to_string(tm.tm_year + 1900) + "년");
    if (parts & kMonthDay) add(std::to_string(tm.tm_mon + 1) + "월 " + std::to_string(tm.tm_mday) + "일");
    if (parts & kWeekday) add(std::string(day) + "요일");
    if (parts & kShortDay) add("(" + std::string(day) + ")");
    if (parts & kClock) {
        char b[32];
        if (hour12) {
            const int h = tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12;
            std::snprintf(b, sizeof(b), "%s %d:%02d", tm.tm_hour < 12 ? "오전" : "오후", h, tm.tm_min);
        } else {
            std::snprintf(b, sizeof(b), "%02d:%02d", tm.tm_hour, tm.tm_min);
        }
        add(b);
    }
    return out;
}

std::string localTime(const std::tm& tm, const char* english, unsigned parts, bool hour12) noexcept {
    return localTimeIn(korean(), tm, english, parts, hour12);
}

}  // namespace fbx::xkit
