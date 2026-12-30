#pragma once

// XVideoSurface — Software-decoded video widget for FreeBSD-X
//
// Decodes video files with FFmpeg (libavcodec/libavformat) on a background
// thread, scales each frame to RGBA via libswscale, and presents it to the
// compositor through the standard DrawImage path (pixel_ptr_ → server-side
// texture upload).  Audio is forwarded to AudioService via SHM ring + XBus.
//
// Usage:
//   auto video = std::make_shared<XVideoSurface>(800, 450, &xbus);
//   video->open("/path/to/movie.mp4");
//   video->play();
//   // Use as a Widget inside any FlexColumn / FlexRow layout.

#include "xkit/widget.h"
#include "xkit/xbus_client.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <memory>
#include <sys/mman.h>
#include <unistd.h>
#include <fcntl.h>

namespace fbx::xkit {

// Shared pixel buffer between decode thread and render node.
struct VideoFrameBuffer {
    std::mutex              mtx;
    std::vector<uint8_t>    pixels;
    uint32_t                width{0};
    uint32_t                height{0};
    std::atomic<bool>       dirty{false};
};

class XVideoSurface : public Widget {
public:
    XVideoSurface(uint32_t view_w, uint32_t view_h,
                  XBusClient* xbus = nullptr) noexcept;
    ~XVideoSurface() noexcept;

    XVideoSurface(const XVideoSurface&) = delete;
    XVideoSurface& operator=(const XVideoSurface&) = delete;

    // Sound goes through the audio service on this bus; without one, video only.
    void setBus(XBusClient* xbus) noexcept { xbus_ = xbus; }

    // Open a media file. Returns false on failure.
    bool open(const std::string& path) noexcept;
    // The same from a descriptor (what a sandboxed app has); keeps its own copy.
    // `name` is for display and format detection.
    bool open(int fd, const std::string& name) noexcept;
    void close() noexcept;

    // Live pictures instead of a file: whole RGBA frames of w × h, one after the other,
    // read from a pipe until it ends (a camera's preview). `ended` is told then, on the
    // reading thread, unless close() ended it.
    bool openFrames(xserver::UniqueFd pipe, uint32_t w, uint32_t h, std::function<void()> ended = {}) noexcept;

    // Playback control
    void play()            noexcept;
    void pause()           noexcept;
    void togglePlayPause() noexcept;
    void seek(double seconds) noexcept;

    // State queries
    [[nodiscard]] bool        isPlaying()  const noexcept { return playing_.load();  }
    [[nodiscard]] bool        isOpen()     const noexcept { return open_.load();     }
    [[nodiscard]] double      duration()   const noexcept { return duration_;        }
    [[nodiscard]] double      position()   const noexcept { return position_.load(); }
    [[nodiscard]] const std::string& filePath() const noexcept { return file_path_; }

    // Volume 0.0–1.0
    void  setVolume(float v) noexcept;
    [[nodiscard]] float volume() const noexcept { return volume_.load(); }

    // Callbacks (invoked on decode thread)
    void setOnPositionChanged(std::function<void(double pos, double dur)> cb) noexcept;
    void setOnEndOfStream(std::function<void()> cb) noexcept;
    void setOnOpened(std::function<void(double duration)> cb) noexcept;

    // Widget interface
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    // The picture now showing (for the tests to look at).
    [[nodiscard]] std::shared_ptr<VideoFrameBuffer> frameBuffer() const noexcept { return frame_buf_; }

    // Exposed to VideoElement (same TU via friend)
    uint32_t view_w_, view_h_;

private:
    void decodeLoop() noexcept;
    void stopDecode() noexcept;
    void startDecode() noexcept;

    XBusClient* xbus_;

    // Shared frame buffer — owned by Widget, referenced by RenderVideoFrame
    std::shared_ptr<VideoFrameBuffer> frame_buf_;

    // Playback state
    std::atomic<bool>   open_{false};
    std::atomic<bool>   running_{false};
    std::atomic<bool>   playing_{false};
    std::atomic<bool>   seek_requested_{false};
    std::atomic<double> seek_target_{0.0};
    std::atomic<double> position_{0.0};
    double              duration_{0.0};
    std::atomic<float>  volume_{1.0f};
    std::string         file_path_;

    std::thread decode_thread_;

    // Callbacks
    std::function<void(double, double)> on_position_changed_;
    std::function<void()>               on_end_of_stream_;
    std::function<void(double)>         on_opened_;

    // Opaque FFmpeg state
    struct FfCtx;
    bool attach(std::unique_ptr<FfCtx> ff, const std::string& path) noexcept;
    std::unique_ptr<FfCtx> ff_;
};

} // namespace fbx::xkit
