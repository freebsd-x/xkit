#pragma once

#include "shared/protocol.h"
#include "xkit/application.h"

#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace fbx::xkit {

// "Open the apps from last time": an app says which files it has open, and is started with them
// again in the next session ("--again --open <path> [--open <path>…]"). The desktop keeps those
// the person opened in this app, and no others.
class OpenFilesNow {
public:
    // May be called with every frame: sent only when it's another list. What isn't a whole
    // path (nothing open, a picture that was pasted) isn't said.
    void say(const std::vector<std::string>& files) {
        std::string text;
        for (const auto& f : files)
            if (f.starts_with('/') && f.find('\n') == std::string::npos && text.size() + f.size() < shared::kMostOpenFilesText) text += f + '\n';
        XBusClient* const bus = XApplication::getBus();
        if (text == said_ || !bus) return;
        xserver::UniqueFd fd;
        if (!text.empty() && !(fd = beside(text))) return;
        const auto size = static_cast<uint32_t>(text.size());
        bus->Call("com.freebsdx.OpenFiles", static_cast<uint32_t>(shared::OpenFilesOpcode::Now),
                  {reinterpret_cast<const uint8_t*>(&size), sizeof(size)}, nullptr, std::move(fd));
        said_ = std::move(text);
    }

    // The text in a shared-memory file, to go with a message.
    [[nodiscard]] static xserver::UniqueFd beside(const std::string& text) {
        xserver::UniqueFd fd(::shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
        if (!fd || ::ftruncate(fd.get(), static_cast<off_t>(text.size())) != 0 ||
            ::pwrite(fd.get(), text.data(), text.size(), 0) != static_cast<ssize_t>(text.size()))
            return {};
        return fd;
    }

    // The files an app was started with, and whether that's the desktop bringing it back.
    struct Started { std::vector<std::string> files; bool again = false; };
    [[nodiscard]] static Started from(int argc, char** argv) {
        Started s;
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--again") == 0) s.again = true;
            else if (std::strcmp(argv[i], "--open") == 0 && i + 1 < argc) s.files.emplace_back(argv[++i]);
        }
        return s;
    }

private:
    std::string said_;
};

}  // namespace fbx::xkit
