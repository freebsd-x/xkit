#pragma once
#include <array>

// VideoDecoder: a video's frames, decoded off the caller's thread, for something that
// draws them itself (the web engine's <video>). No widget and no sound: frames at the
// video's own size (at most kMaxWidth wide), in time, as RGBA with a version that moves
// on with each new one.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "xkit/time_stretch.h"

namespace fbx::xkit {

class VideoDecoder {
public:
    static constexpr uint32_t kMaxWidth = 1920;
    // For the tests: every picture by swscale, to hold our own colour conversion against.
    static inline std::atomic<bool> swscale_only{false};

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
    // A `total` below 0: a stream still coming (a page's MediaSource), read straight
    // through as it comes (`read` waits for it), its times as the stream has them rather
    // than from 0, and sought by decoding on to the time (not back).
    using Source = std::function<int64_t(int64_t offset, uint8_t* out, int64_t size)>;
    bool open(Source read, int64_t total, const std::string& name) noexcept;
    // (A file with sound and no pictures opens too, for a page's <audio>: width() and
    // height() are 0, frame() gives nothing, and on_frame says its time has moved on.)
    // Before open(): its sound comes from another stream (read as a stream, as above),
    // not from the video's own: a MediaSource with sound and pictures in buffers apart.
    void setAudioSource(Source read) noexcept { audio_source_ = std::move(read); }
    // Before open(), for a stream: how to read it (and the sound apart) from a time on,
    // as seek() then does (else a stream is sought by decoding on to the time).
    using SeekSource = std::function<Source(double seconds)>;
    void setStreamSeek(SeekSource video, SeekSource audio = nullptr) noexcept {
        seek_video_ = std::move(video);
        seek_audio_ = std::move(audio);
    }
    // Before open(), for a stream whose pictures come in parts, each with an initialization
    // segment of its own (a page changing the quality as it plays): a part's source ends
    // where the next begins, and this is asked for that one, to go on from `seconds`. No
    // source: it was the stream's end.
    void setStreamNext(SeekSource next) noexcept { next_part_ = std::move(next); }

    // Protected media (ISO Common Encryption, `cenc`: what DASH and a page's Encrypted Media
    // Extensions carry). Before open(): the keys there are for it, each by its key ID. A
    // protected file or stream without its key doesn't open; keysWanted() then says which
    // key IDs it's locked with, for whoever gets keys (a licence) to ask for them.
    struct MediaKey {
        std::array<uint8_t, 16> id{}, key{};
    };
    void setKeys(std::vector<MediaKey> keys) noexcept;
    std::vector<std::array<uint8_t, 16>> keysWanted() const noexcept;

    void play() noexcept;
    void pause() noexcept;
    void seek(double seconds) noexcept;
    void setLoop(bool loop) noexcept { loop_ = loop; }
    // Its sound too, at its own pitch, from kSoundRates[0] to [1].
    static constexpr double kSoundRates[2] = {0.5, 3.0};
    void setRate(double rate) noexcept {
        const double to = rate > 0.0625 && rate < 16 ? rate : 1.0;
        if (rate_.exchange(to) != to) resync_ = true;
    }

    // A file's sound tracks and its subtitles (those that are text), to choose from.
    struct Track {
        int stream = -1;
        std::string language, title;   // as the file says; either may be ""
    };
    [[nodiscard]] const std::vector<Track>& audioTracks() const noexcept { return audio_tracks_; }
    [[nodiscard]] const std::vector<Track>& subtitleTracks() const noexcept { return subtitle_tracks_; }
    [[nodiscard]] int audioTrack() const noexcept { return audio_track_.load(); }
    void setAudioTrack(int stream) noexcept { want_audio_ = stream; }
    // -1: none. Each line of it, as it's come to: from and until when, on the decoding thread.
    void setSubtitleTrack(int stream) noexcept { subtitle_track_ = stream; }
    std::function<void(double from, double to, const std::string& text)> on_subtitle;

    // Sound: a ring for the audio service (com.freebsdx.Audio OpenStream with
    // kAudioStreamClocked: 44100 Hz, 2 channels, 16 bits), made now; the descriptor to send
    // it with (the caller's to close), or -1 if the video has no sound or it couldn't be
    // made. From then on its sound is written there as it plays, and its pictures keep time
    // with what's heard. The size to give OpenStream is audioRingBytes().
    int attachAudio() noexcept;
    [[nodiscard]] size_t audioRingBytes() const noexcept;
    [[nodiscard]] bool hasAudio() const noexcept;
    void setMuted(bool muted) noexcept;
    void setVolume(double volume) noexcept { volume_ = std::clamp(volume, 0.0, 1.0); }

    [[nodiscard]] bool playing() const noexcept { return playing_.load(); }
    [[nodiscard]] bool ended() const noexcept { return ended_.load(); }
    [[nodiscard]] double position() const noexcept { return position_.load(); }
    [[nodiscard]] double duration() const noexcept { return duration_; }
    // (Its size now: a stream may change size as it goes.)
    [[nodiscard]] uint32_t width() const noexcept { return width_.load(); }
    [[nodiscard]] uint32_t height() const noexcept { return height_.load(); }

    // The latest frame, if it's newer than `version` (which is then moved on): handed over,
    // not copied (asked again before a newer one comes, there's none).
    bool frame(uint64_t& version, std::vector<uint8_t>& rgba) noexcept;
    // And its size.
    bool frame(uint64_t& version, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height) noexcept;

    // Called on the decoding thread: a new frame is ready; playback came to the end
    // (not when looping).
    std::function<void()> on_frame;
    std::function<void()> on_ended;

private:
    struct Ff;
    void run() noexcept;
    bool next(double& at, bool with_audio = false) noexcept;
    void writeAudio() noexcept;          // the audio frame decoded, into the ring
    void silenceAhead() noexcept;        // the ring from where playing is on: silent
    [[nodiscard]] uint64_t played() const noexcept;
    void publish(double at) noexcept;
    void rewind() noexcept;
    void openAudioApart(Ff& f, Source read) noexcept;
    bool openSoundOnly(std::unique_ptr<Ff> ff) noexcept;
    bool openWith(Source read, int64_t total, const std::string& name) noexcept;
    void noteKeys(Source read, int64_t total, const std::string& name) noexcept;

    std::unique_ptr<Ff> ff_;
    Source audio_source_;
    std::vector<MediaKey> keys_;
    mutable std::mutex wanted_mutex_;
    std::vector<std::array<uint8_t, 16>> keys_wanted_;   // (written where packets are read)
    friend struct KeyNote;
    SeekSource seek_video_, seek_audio_, next_part_;
    bool goOn() noexcept;        // with the stream's next part, if there is one (the decoding thread's)
    double frame_at_ = 0, frame_lasts_ = 0;   // the last picture decoded
    double not_before_ = -1;     // pictures before this have been shown, from the last part
    bool reopenStream(Source read) noexcept;   // (the decoding thread's)
    void pumpAudio(double until) noexcept;   // the sound apart decoded (and written) up to `until`
    std::thread thread_;
    std::atomic<bool> quit_{false}, playing_{false}, ended_{false}, loop_{false};
    std::atomic<double> position_{0}, seek_to_{-1}, rate_{1}, volume_{1};
    std::atomic<bool> muted_{true}, resync_{false};
    std::vector<Track> audio_tracks_, subtitle_tracks_;
    std::atomic<int> audio_track_{-1}, want_audio_{-1}, subtitle_track_{-1};
    void readTracks() noexcept;
    void changeAudio(int stream) noexcept;
    void readSubtitle() noexcept;
    // At another speed than its own: the sound made to fit, and where the next of it goes.
    TimeStretch stretch_;
    double play_rate_ = 1;       // since the clock last started
    int64_t stretched_to_ = -1;
    // The ring (once attached): its header, then its samples.
    std::atomic<void*> ring_{nullptr};
    size_t ring_bytes_ = 0;
    uint64_t audio_base_ = 0;    // the ring sample index the clock's start (pts_start_) is at
    double pts_start_ = 0;
    bool audio_clock_ = false;   // pictures follow the sound now
    uint64_t audio_seen_ = 0;    // the played count last seen, and when it was
    std::chrono::steady_clock::time_point audio_seen_at_{};
    double duration_ = 0;
    std::atomic<uint32_t> width_{0}, height_{0};
    std::mutex mu_;
    std::vector<uint8_t> pixels_;
    uint32_t pixels_w_ = 0, pixels_h_ = 0;   // (with mu_)
    uint64_t version_ = 0;
};

}  // namespace fbx::xkit
