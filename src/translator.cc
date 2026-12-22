#include "xkit/translator.h"

#include <climits>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>
#include <unistd.h>
#if defined(__FreeBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

namespace fbx::xkit {

namespace {
std::string_view trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(b, e - b);
}
std::string unescape(std::string_view v) {
    std::string out;
    out.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '\\' && i + 1 < v.size()) {
            char n = v[i + 1];
            if (n == 'n')      { out += '\n'; ++i; continue; }
            if (n == 't')      { out += '\t'; ++i; continue; }
            if (n == '\\')     { out += '\\'; ++i; continue; }
            if (n == '=')      { out += '='; ++i; continue; }
        }
        out += v[i];
    }
    return out;
}
// Where the program is ("" if that can't be known).
std::string programDir() {
    char buf[PATH_MAX];
#if defined(__FreeBSD__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    size_t len = sizeof(buf);
    if (::sysctl(mib, 4, buf, &len, nullptr, 0) != 0 || len == 0) return {};
    std::string p(buf);
#else
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    std::string p(buf, static_cast<size_t>(n));
#endif
    const auto slash = p.find_last_of('/');
    return slash == std::string::npos ? std::string() : p.substr(0, slash);
}
}  // namespace

std::unordered_map<std::string, std::string>
Translator::parseCatalog(std::string_view text) noexcept {
    std::unordered_map<std::string, std::string> map;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos
                                                                              : nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() + 1 : nl + 1;

        std::string_view t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        size_t eq = 0;                                  // the first "=" that isn't "\="
        while ((eq = t.find('=', eq)) != std::string_view::npos && eq > 0 && t[eq - 1] == '\\') ++eq;
        if (eq == std::string_view::npos) continue;
        std::string_view key = trim(t.substr(0, eq));
        std::string_view val = trim(t.substr(eq + 1));
        if (key.empty()) continue;
        map[unescape(key)] = unescape(val);
    }
    return map;
}

std::string Translator::languageOf(std::string_view locale) noexcept {
    size_t end = 0;
    while (end < locale.size() && locale[end] != '_' && locale[end] != '.' &&
           locale[end] != '@')
        ++end;
    return std::string(locale.substr(0, end));
}

void Translator::loadFromText(std::string_view text) noexcept {
    catalog_ = parseCatalog(text);
}

void Translator::setLocale(std::string_view locale, std::string_view base_dir) noexcept {
    // The same language again (the compositor's answer, after the app was sandboxed and
    // can't open the file any more): the catalog it has stays.
    if (base_dir.empty() && languageOf(locale) == language_ && !catalog_.empty()) return;
    language_ = languageOf(locale);
    catalog_.clear();
    // The default/English locale ships no catalog — fallbacks are the source text.
    if (language_.empty() || language_ == "C" || language_ == "POSIX" ||
        language_ == "en")
        return;
    std::vector<std::string> dirs;
    if (!base_dir.empty()) dirs.emplace_back(base_dir);
    else {
        if (const char* own = std::getenv("FBX_LOCALE_DIR"); own && *own) dirs.emplace_back(own);
        if (const std::string exe = programDir(); !exe.empty())
            for (const char* d : {"/../share/freebsdx/locale", "/../sdk/xkit/locale", "/../../sdk/xkit/locale"})
                dirs.push_back(exe + d);
        dirs.emplace_back("/usr/local/share/freebsdx/locale");
    }
    std::ifstream f;
    for (const std::string& dir : dirs) {
        f.open(dir + "/" + language_ + ".lang");
        if (f.is_open()) break;
        f.clear();
    }
    if (!f.is_open()) return;   // no catalog → fallbacks
    std::stringstream ss;
    ss << f.rdbuf();
    catalog_ = parseCatalog(ss.str());
}

std::string Translator::tr(std::string_view key, std::string_view fallback) const noexcept {
    auto it = catalog_.find(std::string(key));
    if (it != catalog_.end()) return it->second;
    return fallback.empty() ? std::string(key) : std::string(fallback);
}

std::string Translator::fill(std::string_view text, std::initializer_list<std::string_view> values) noexcept {
    const std::vector<std::string_view> v(values);
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{') {
            const size_t close = text.find('}', i);
            if (close != std::string_view::npos && close - i <= 3) {
                const std::string_view in = text.substr(i + 1, close - i - 1);
                size_t n = next;
                bool ok = in.empty();
                if (!ok && in.find_first_not_of("0123456789") == std::string_view::npos) { n = std::stoul(std::string(in)); ok = true; }
                if (ok && n < v.size()) {
                    out += v[n];
                    if (in.empty()) ++next;
                    i = close;
                    continue;
                }
            }
        }
        out += text[i];
    }
    return out;
}

Translator& Translator::global() noexcept {
    static Translator instance = [] {
        Translator t;
        if (const char* l = std::getenv("FBX_LOCALE"); l && *l) t.setLocale(l);
        return t;
    }();
    return instance;
}

}  // namespace fbx::xkit
