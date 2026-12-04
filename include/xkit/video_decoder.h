#pragma once

// VideoDecoder: a video's frames, decoded off the caller's thread, for something that
// draws them itself (the web engine's <video>). No widget and no sound: frames at the
// video's own size (at most kMaxWidth wide), in time, as RGBA with a version that moves
// on with each new one.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fbx::xkit {

class VideoDecoder {
public:
    static constexpr uint32_t kMaxWidth = 1920;

    VideoDecoder() noexcept;
    ~VideoDecoder() noexcept;
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    // Opens the media in `fd` (a copy is kept) and shows its first frame. False if it has
    // no video FFmpeg can decode.
    bool open(int fd, const std::string& name) noexcept;
    // The same, read through `read` (up to `size` bytes at `offset` into `out`; how many,
    // 0 at the end, negative on an error), of `total` bytes: a video read from the network
    // a part at a time. Called on the decoding thread (and on this one, while opening).
    using Source = std::function<int64_t(int64_t offset, uint8_t* out, int64_t size)>;
    bool open(Source read, int64_t total, const std::string& name) noexcept;

    void play() noexcept;
    void pause() noexcept;
    void seek(double seconds) noexcept;
    void setLoop(bool loop) noexcept { loop_ = loop; }
    void setRate(double rate) noexcept { rate_ = rate > 0.0625 && rate < 16 ? rate : 1.0; }

    [[nodiscard]] bool playing() const noexcept { return playing_.load(); }
    [[nodiscard]] bool ended() const noexcept { return ended_.load(); }
    [[nodiscard]] double position() const noexcept { return position_.load(); }
    [[nodiscard]] double duration() const noexcept { return duration_; }
    [[nodiscard]] uint32_t width() const noexcept { return width_; }
    [[nodiscard]] uint32_t height() const noexcept { return height_; }

    // The latest frame, if it's newer than `version` (which is then moved on).
    bool frame(uint64_t& version, std::vector<uint8_t>& rgba) noexcept;

    // Called on the decoding thread: a new frame is ready; playback came to the end
    // (not when looping).
    std::function<void()> on_frame;
    std::function<void()> on_ended;

private:
    struct Ff;
    void run() noexcept;
    bool next(double& at) noexcept;
    void publish(double at) noexcept;
    void rewind() noexcept;

    std::unique_ptr<Ff> ff_;
    std::thread thread_;
    std::atomic<bool> quit_{false}, playing_{false}, ended_{false}, loop_{false};
    std::atomic<double> position_{0}, seek_to_{-1}, rate_{1};
    double duration_ = 0;
    uint32_t width_ = 0, height_ = 0;
    std::mutex mu_;
    std::vector<uint8_t> pixels_;
    uint64_t version_ = 0;
};

}  // namespace fbx::xkit
