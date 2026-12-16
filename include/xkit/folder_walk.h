#pragma once
// The files below a folder the app was given (media_folder.h), through its descriptor.
// Hidden ones are passed over, links not followed.

#include "xkit/natural_order.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fbx::xkit {

struct FoundFile {
    std::string path;          // from the folder: "Album/Song.flac"
    int64_t size = 0, mtime = 0;
};

namespace detail {
template <typename Wanted>
void walk(int top, const std::string& under, int depth, size_t limit, const Wanted& wanted, const std::atomic<bool>* stop, std::vector<FoundFile>& out) {
    if (depth > 12) return;
    const int fd = ::openat(top, under.empty() ? "." : under.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;
    DIR* d = ::fdopendir(fd);
    if (!d) { ::close(fd); return; }
    std::vector<std::string> files, folders;
    while (const dirent* e = ::readdir(d)) {
        const std::string_view name = e->d_name;
        if (name.empty() || name.front() == '.') continue;
        struct stat st{};
        uint8_t type = e->d_type;
        if (type == DT_UNKNOWN && ::fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0) type = S_ISDIR(st.st_mode) ? DT_DIR : S_ISREG(st.st_mode) ? DT_REG : DT_LNK;
        if (type == DT_DIR) folders.emplace_back(name);
        else if (type == DT_REG && wanted(name)) files.emplace_back(name);
    }
    std::sort(files.begin(), files.end(), nameBefore);
    std::sort(folders.begin(), folders.end(), nameBefore);
    for (const auto& n : files) {
        if (out.size() >= limit) break;
        struct stat st{};
        if (::fstatat(fd, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        out.push_back({under.empty() ? n : under + "/" + n, static_cast<int64_t>(st.st_size), static_cast<int64_t>(st.st_mtime)});
    }
    ::closedir(d);
    for (const auto& n : folders) {
        if (out.size() >= limit || (stop && stop->load())) return;
        walk(top, under.empty() ? n : under + "/" + n, depth + 1, limit, wanted, stop, out);
    }
}
}  // namespace detail

// Those `wanted(name)`, a folder's own before those of the folders in it, in order.
template <typename Wanted>
[[nodiscard]] std::vector<FoundFile> walkFolder(int folder, const Wanted& wanted, size_t limit, const std::atomic<bool>* stop = nullptr) {
    std::vector<FoundFile> out;
    detail::walk(folder, {}, 0, limit, wanted, stop, out);
    return out;
}

}  // namespace fbx::xkit
