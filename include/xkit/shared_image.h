#pragma once

// An image on the GPU that something else draws in (a page's WebGL), shown in the app's
// window without a copy: its memory is exported, to be imported by whatever draws.

#include <cstdint>
#include <memory>
#include <unistd.h>

namespace fbx::xkit {

struct SharedImage {
    SharedImage() = default;
    SharedImage(const SharedImage&) = delete;
    SharedImage& operator=(const SharedImage&) = delete;
    virtual ~SharedImage() {
        if (fd >= 0) ::close(fd);
    }

    uint32_t width = 0, height = 0;
    uint64_t bytes = 0;                  // of its memory
    int fd = -1;                         // that memory (who imports it takes it: -1 then)
    uint8_t device[16]{}, driver[16]{};  // the GPU it's on, and that's driver (their UUIDs)
    // What ImageData::texture_id_ shows it by (its pixel_ptr_ null). A new one
    // (nextImageId()) each time what's in it changes: a frame drawn as the one before
    // was isn't drawn again.
    uint32_t id = 0;
    bool premultiplied = false;          // its colours, by its alpha
    // Whoever draws in it calls waitForWindow() before the GPU does. Otherwise the window
    // waits for the GPU after each frame that shows it, also for what others gave the GPU.
    bool drawer_waits = false;
};

// RGBA, optimal tiling, its own allocation. Null with no window, or when it's the CPU that
// draws. Nothing may draw in one while the window's being painted with it; let go of, it's
// freed. On the thread that paints.
[[nodiscard]] std::shared_ptr<SharedImage> makeSharedImage(uint32_t width, uint32_t height);
// Until the GPU has drawn the window's last frame: it reads none of the images any more.
void waitForWindow() noexcept;

}  // namespace fbx::xkit
