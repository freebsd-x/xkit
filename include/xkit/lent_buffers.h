#pragma once
// Which of a window's two buffers the compositor may still be reading
// (protocol.h's BufferReleased). A buffer is lent when its FrameReady goes out and
// back when the compositor releases it; the app doesn't draw into a lent one. Until
// the compositor has said it sends releases (or sent one), it's taken not to (an older
// one), and nothing is waited for.

#include <cstdint>

namespace fbx::xkit {

struct LentBuffers {
    // A FrameReady naming this buffer (buffer_index_: pair count << 1 | buffer) went out.
    void sent(uint32_t index) noexcept {
        renew(index);
        lent_[index & 1] = true;
    }
    // The compositor released it. Releases of an older pair (a resized window's) count
    // as hearing from it, and free nothing.
    void released(uint32_t index) noexcept {
        heard_ = true;
        if ((index >> 1) == generation_) lent_[index & 1] = false;
    }
    // The compositor says it sends releases (protocol.h's kReleases).
    void compositorReleases() noexcept { heard_ = true; }
    // Whether drawing into this buffer must wait for its release.
    [[nodiscard]] bool mustWait(uint32_t index) noexcept {
        renew(index);
        return heard_ && lent_[index & 1];
    }
    [[nodiscard]] bool heard() const noexcept { return heard_; }

private:
    // New buffers (a new pair count) aren't anyone's yet.
    void renew(uint32_t index) noexcept {
        if ((index >> 1) == generation_) return;
        generation_ = index >> 1;
        lent_[0] = lent_[1] = false;
    }
    uint32_t generation_{0};
    bool lent_[2]{false, false};
    bool heard_{false};
};

} // namespace fbx::xkit
