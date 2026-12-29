#pragma once

// Files' names, sizes and dates, as Files and Archive show and sort them.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace files {

struct Entry {
    std::string name, path, origin;        // (the last two: in the Trash)
    uint8_t     kind = 0;                  // 0 file, 1 folder, 2 something else
    int64_t     size = 0, mtime = 0;       // (in the Trash: when it was put there)
    bool        locked = false;            // (in an archive: needs its password)
    [[nodiscard]] bool folder() const noexcept { return kind == 1; }
};

inline unsigned char lower(char c) { return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + 32 : c); }

// Names as people sort them: "File 2" before "file 10". Never 0 for two that differ.
inline int compareNames(const std::string& a, const std::string& b) {
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    size_t i = 0, k = 0;
    while (i < a.size() && k < b.size()) {
        if (digit(a[i]) && digit(b[k])) {
            size_t i0 = i, k0 = k;
            while (i0 < a.size() && a[i0] == '0') ++i0;
            while (k0 < b.size() && b[k0] == '0') ++k0;
            size_t i1 = i0, k1 = k0;
            while (i1 < a.size() && digit(a[i1])) ++i1;
            while (k1 < b.size() && digit(b[k1])) ++k1;
            if (i1 - i0 != k1 - k0) return i1 - i0 < k1 - k0 ? -1 : 1;
            if (const int c = a.compare(i0, i1 - i0, b, k0, k1 - k0)) return c < 0 ? -1 : 1;
            i = i1;
            k = k1;
            continue;
        }
        if (lower(a[i]) != lower(b[k])) return lower(a[i]) < lower(b[k]) ? -1 : 1;
        ++i;
        ++k;
    }
    if (i < a.size() || k < b.size()) return i < a.size() ? 1 : -1;
    const int c = a.compare(b);
    return c < 0 ? -1 : c > 0 ? 1 : 0;
}

// "2026-12-16 14:05", where the computer is.
inline std::string date(int64_t when) {
    if (when <= 0) return {};
    const auto t = static_cast<std::time_t>(when);
    std::tm tm{};
    if (!::localtime_r(&t, &tm)) return {};
    char out[32];
    return std::strftime(out, sizeof(out), "%Y-%m-%d %H:%M", &tm) ? out : "";
}

// A name as it can be shown: bytes that aren't text, and what would break its line, as "�".
inline std::string shown(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool good = n != 0 && i + n <= s.size() && c >= 0x20 && c != 0x7f && c != 0xC0 && c != 0xC1;
        for (size_t k = 1; good && k < n; ++k) good = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
        if (good) out += s.substr(i, n);
        else { out += "\xEF\xBF\xBD"; n = 1; }
        i += n;
    }
    return out;
}

// By its name: something Archive opens.
inline bool isArchive(std::string name) {
    for (char& c : name) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    for (const char* e : {".zip", ".tar", ".tgz", ".tbz2", ".txz", ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz4", ".7z", ".rar", ".cpio", ".iso", ".cab", ".jar"})
        if (name.size() > std::strlen(e) && name.ends_with(e)) return true;
    return false;
}

inline std::string size(uint64_t bytes) {
    static const char* unit[] = {"bytes", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (u < 4 && v >= (u == 0 ? 1000 : 999.5)) { v /= 1000; ++u; }   // (not "1000 KB")
    char out[32];
    std::snprintf(out, sizeof(out), u == 0 || v >= 99.95 ? "%.0f %s" : "%.1f %s", v, bytes == 1 ? "byte" : unit[u]);
    return out;
}

}  // namespace files
