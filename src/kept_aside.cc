#include "xkit/kept_aside.h"

#include "shared/app_data.h"
#include "shared/logger.h"

#include <xserver/unique_fd.h>

#include <dirent.h>
#include <fcntl.h>
#include <sys/capsicum.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <set>

// root/<window>/<number>.<tries>: a folder for each window, locked while it's there.

namespace fbx::xkit {

using xserver::UniqueFd;

namespace {

constexpr std::string_view kFirst = "FBX unsaved 1\n";
constexpr const char* kHalf = "half";            // the one being written

std::vector<std::string> namesIn(int folder) {
    std::vector<std::string> out;
    const int fd = ::openat(folder, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR* d = fd < 0 ? nullptr : ::fdopendir(fd);
    if (!d) {
        if (fd >= 0) ::close(fd);
        return out;
    }
    while (const dirent* e = ::readdir(d))
        if (e->d_name[0] != '.') out.emplace_back(e->d_name);
    ::closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

std::string pack(const Unsaved& u) {
    std::string out(kFirst);
    for (const std::string* s : {&u.name, &u.place, &u.note, &u.text}) out += std::to_string(s->size()) + "\n";
    for (const std::string* s : {&u.name, &u.place, &u.note, &u.text}) out += *s;
    return out;
}

// Nothing: it isn't whole.
std::optional<Unsaved> unpack(std::string_view in) {
    if (!in.starts_with(kFirst)) return std::nullopt;
    in.remove_prefix(kFirst.size());
    size_t sizes[4]{};
    for (size_t& n : sizes) {
        const size_t end = in.find('\n');
        if (end == std::string_view::npos) return std::nullopt;
        const auto [p, ec] = std::from_chars(in.data(), in.data() + end, n);
        if (ec != std::errc{} || p != in.data() + end) return std::nullopt;
        in.remove_prefix(end + 1);
    }
    Unsaved u;
    std::string* const into[4] = {&u.name, &u.place, &u.note, &u.text};
    for (int i = 0; i < 4; ++i) {
        if (sizes[i] > in.size()) return std::nullopt;
        into[i]->assign(in.substr(0, sizes[i]));
        in.remove_prefix(sizes[i]);
    }
    if (!in.empty()) return std::nullopt;
    return u;
}

bool writeWhole(int folder, const std::string& name, const std::string& data) {
    {
        const UniqueFd fd(::openat(folder, kHalf, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!fd) return false;
        for (size_t done = 0; done < data.size();) {
            const ssize_t n = ::write(fd.get(), data.data() + done, data.size() - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                const int why = errno;
                (void)::unlinkat(folder, kHalf, 0);
                errno = why;
                return false;
            }
            done += static_cast<size_t>(n);
        }
    }
    // (Not made to reach the disk first: the window would wait for it, every few seconds. The
    // system does in half a minute, which only a power cut is quicker than.)
    return ::renameat(folder, kHalf, folder, name.c_str()) == 0;
}

std::optional<std::string> readWhole(int folder, const std::string& name) {
    const UniqueFd fd(::openat(folder, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat st{};
    if (!fd || ::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > static_cast<off_t>(KeptAside::kMost + 65536)) return std::nullopt;
    std::string out(static_cast<size_t>(st.st_size), '\0');
    for (size_t at = 0; at < out.size();) {
        const ssize_t n = ::read(fd.get(), out.data() + at, out.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return std::nullopt;
        at += static_cast<size_t>(n);
    }
    return out;
}

// "3.1": the third, brought back once.
std::optional<std::pair<int, int>> numbersOf(const std::string& name) {
    int number = 0, tries = 0;
    const char* const end = name.data() + name.size();
    const auto a = std::from_chars(name.data(), end, number);
    if (a.ec != std::errc{} || a.ptr == end || *a.ptr != '.') return std::nullopt;
    const auto b = std::from_chars(a.ptr + 1, end, tries);
    if (b.ec != std::errc{} || b.ptr != end || number < 0 || number > 1'000'000 || tries < 0) return std::nullopt;
    return std::pair(number, tries);
}

std::string fileOf(const std::string& number, int tries) { return number + "." + std::to_string(tries); }
std::pair<std::string, std::string> partsOf(const std::string& id) {
    const size_t slash = id.find('/');
    return {id.substr(0, slash), slash == std::string::npos ? "" : id.substr(slash + 1)};
}

// The folder of a window goes, if nothing's in it. What has something in it stays.
void removeEmpty(int root, int fd, const std::string& name) {
    (void)::unlinkat(fd, kHalf, 0);
    (void)::unlinkat(root, name.c_str(), AT_REMOVEDIR);
}

// One program at a time looks for what's left, or begins a folder.
struct Alone {
    int fd;
    bool ok;
    explicit Alone(int f) : fd(f), ok(::flock(f, LOCK_EX) == 0) {}
    ~Alone() { if (ok) (void)::flock(fd, LOCK_UN); }
    Alone(const Alone&) = delete;
    Alone& operator=(const Alone&) = delete;
};

}  // namespace

KeptAside::~KeptAside() {
    while (!folders_.empty()) letGo(folders_.begin()->first);
    if (root_ >= 0) ::close(root_);
}

bool KeptAside::open(std::string_view app_id) {
    return shared::appdata::fits(app_id) && openAt(shared::appdata::dirOf(app_id, false) + "/unsaved");
}

bool KeptAside::openAt(const std::string& folder) {
    if (root_ >= 0) return true;
    shared::appdata::makeAll(folder);
    root_ = ::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (root_ < 0) {
        LOG_WARN("What isn't saved can't be kept aside: {}", std::strerror(errno));
        return false;
    }
    (void)::fchmod(root_, 0700);
    cap_rights_t rights;
    cap_rights_init(&rights, CAP_LOOKUP, CAP_CREATE, CAP_READ, CAP_WRITE, CAP_SEEK, CAP_FTRUNCATE, CAP_FSTAT, CAP_FSTATAT, CAP_FCNTL,
                    CAP_FLOCK, CAP_MKDIRAT, CAP_RENAMEAT_SOURCE, CAP_RENAMEAT_TARGET, CAP_UNLINKAT);
    (void)cap_rights_limit(root_, &rights);
    return true;
}

std::string KeptAside::mine() {
    if (!mine_.empty() || root_ < 0) return mine_;
    const Alone alone(root_);
    if (!alone.ok) return {};
    for (int i = 0; i < 100; ++i) {
        const std::string name = "w" + std::to_string(::arc4random());
        if (::mkdirat(root_, name.c_str(), 0700) != 0) {
            if (errno == EEXIST) continue;
            return {};
        }
        const int fd = ::openat(root_, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0 || ::flock(fd, LOCK_EX | LOCK_NB) != 0) {
            if (fd >= 0) ::close(fd);
            (void)::unlinkat(root_, name.c_str(), AT_REMOVEDIR);
            return {};
        }
        folders_[name] = {fd, 0};
        return mine_ = name;
    }
    return {};
}

void KeptAside::letGo(std::string name) {
    const auto it = folders_.find(name);
    if (it == folders_.end()) return;
    removeEmpty(root_, it->second.fd, name);     // (while it's still locked)
    ::close(it->second.fd);
    folders_.erase(it);
    if (mine_ == name) mine_.clear();
}

bool KeptAside::keep(Aside& a, const Unsaved& u) {
    const auto later = [&a] {
        a.changed = a.since = Aside::Clock::now();
        a.due = true;
        return false;
    };
    if (root_ < 0 || u.text.size() > kMost || u.name.size() + u.place.size() + u.note.size() > 60000) {
        drop(a);                                 // (an old one would bring back less than there was)
        return false;
    }
    std::string id = a.id;
    if (id.empty()) {
        const std::string folder = mine();
        if (folder.empty()) return later();
        id = folder + "/" + std::to_string(folders_[folder].next++);
    }
    const auto [folder, number] = partsOf(id);
    const auto it = folders_.find(folder);
    if (it == folders_.end()) return later();
    if (!writeWhole(it->second.fd, fileOf(number, 0), pack(u))) {
        LOG_WARN("What isn't saved couldn't be kept aside: {}", std::strerror(errno));
        return later();
    }
    int& tries = tries_[id];
    if (tries > 0) (void)::unlinkat(it->second.fd, fileOf(number, tries).c_str(), 0);
    tries = 0;
    a.id = id;
    a.due = false;
    return true;
}

void KeptAside::drop(Aside& a) {
    a.due = false;
    const std::string id = std::exchange(a.id, {});
    if (id.empty()) return;
    const std::string folder = partsOf(id).first, number = partsOf(id).second;
    const auto tries = tries_.find(id);
    if (const auto it = folders_.find(folder); it != folders_.end())
        (void)::unlinkat(it->second.fd, fileOf(number, tries == tries_.end() ? 0 : tries->second).c_str(), 0);
    if (tries != tries_.end()) tries_.erase(tries);
    // The last one of its folder: that isn't held for nothing.
    if (std::ranges::none_of(tries_, [&](const auto& t) { return partsOf(t.first).first == folder; })) letGo(folder);
}

std::vector<KeptAside::Lost> KeptAside::take(const std::function<bool(const Unsaved&)>& wanted) {
    std::vector<Lost> out;
    if (root_ < 0) return out;
    const Alone alone(root_);
    if (!alone.ok) return out;
    for (const std::string& name : namesIn(root_)) {
        const auto held = folders_.find(name);
        const bool mine = held != folders_.end();
        const int fd = mine ? held->second.fd : ::openat(root_, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) continue;
        if (!mine && ::flock(fd, LOCK_EX | LOCK_NB) != 0) {   // another window's
            ::close(fd);
            continue;
        }
        std::vector<std::pair<int, int>> there;
        int next = 0;
        for (const std::string& f : namesIn(fd))
            if (const auto n = numbersOf(f)) there.push_back(*n), next = std::max(next, n->first + 1);
        std::sort(there.begin(), there.end());
        std::set<int> seen;
        bool took = false;
        for (const auto& [number, tries] : there) {
            const std::string n = std::to_string(number), id = name + "/" + n;
            if (!seen.insert(number).second) {           // (written again, and ended before the old one went)
                if (!tries_.contains(id)) (void)::unlinkat(fd, fileOf(n, tries).c_str(), 0);
                continue;
            }
            if (tries_.contains(id) || tries >= kTries) continue;
            const auto bytes = readWhole(fd, fileOf(n, tries));
            auto u = bytes ? unpack(*bytes) : std::nullopt;
            if (!u || !wanted(*u)) continue;
            // Counted before it's shown: that may be what brings the app down.
            const bool counted = ::renameat(fd, fileOf(n, tries).c_str(), fd, fileOf(n, tries + 1).c_str()) == 0;
            tries_[id] = counted ? tries + 1 : tries;
            Lost l;
            l.unsaved = std::move(*u);
            l.aside.id = id;
            out.push_back(std::move(l));
            took = true;
        }
        if (mine) continue;
        if (took) {
            folders_[name] = {fd, next};
        } else {
            removeEmpty(root_, fd, name);
            ::close(fd);
        }
    }
    if (!out.empty()) taken_ = Aside::Clock::now();
    return out;
}

void KeptAside::settle(Aside::Clock::time_point now) {
    if (taken_ == Aside::Clock::time_point{} || now - taken_ < std::chrono::seconds(10)) return;
    taken_ = {};
    for (auto& [id, tries] : tries_) {
        if (tries == 0) continue;
        const auto [folder, number] = partsOf(id);
        const auto it = folders_.find(folder);
        if (it != folders_.end() && ::renameat(it->second.fd, fileOf(number, tries).c_str(), it->second.fd, fileOf(number, 0).c_str()) == 0) tries = 0;
    }
}

}  // namespace fbx::xkit
