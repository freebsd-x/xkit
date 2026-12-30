// Our own readers of media files: what's in a file (its tracks), and its packets one after
// another, for a decoder to be given. No decoding here. MIT, as FreeBSD-X is; each written
// from the format's own specification.
//
// A media file comes from anywhere: every size, count and place in it is checked against
// the file before it's used, and what a file may make us keep in memory has a limit.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fbx::media {

using Bytes = std::vector<uint8_t>;

// Where the bytes come from: a file, or anything else that can be read at a place.
class Source {
public:
    virtual ~Source() = default;
    virtual uint64_t size() const = 0;
    // `n` bytes at `at`, all of them or false.
    virtual bool read(uint64_t at, uint8_t* to, size_t n) = 0;
    std::optional<Bytes> bytes(uint64_t at, size_t n) {
        if (at > size() || n > size() - at) return std::nullopt;
        Bytes b(n);
        if (n && !read(at, b.data(), n)) return std::nullopt;
        return b;
    }
};

class FileSource : public Source {
public:
    explicit FileSource(const char* path) : fd_(::open(path, O_RDONLY | O_CLOEXEC)) {
        struct stat sb{};
        if (fd_ >= 0 && ::fstat(fd_, &sb) == 0 && S_ISREG(sb.st_mode)) size_ = static_cast<uint64_t>(sb.st_size);
    }
    ~FileSource() override { if (fd_ >= 0) ::close(fd_); }
    bool ok() const { return fd_ >= 0; }
    uint64_t size() const override { return size_; }
    bool read(uint64_t at, uint8_t* to, size_t n) override {
        if (at > size_ || n > size_ - at) return false;
        for (size_t done = 0; done < n;) {
            const ssize_t got = ::pread(fd_, to + done, n - done, static_cast<off_t>(at + done));
            if (got <= 0) return false;
            done += static_cast<size_t>(got);
        }
        return true;
    }
private:
    int fd_;
    uint64_t size_ = 0;
};

class MemorySource : public Source {
public:
    explicit MemorySource(Bytes b) : b_(std::move(b)) {}
    uint64_t size() const override { return b_.size(); }
    bool read(uint64_t at, uint8_t* to, size_t n) override {
        if (at > b_.size() || n > b_.size() - at) return false;
        std::memcpy(to, b_.data() + at, n);
        return true;
    }
private:
    Bytes b_;
};

struct Track {
    enum Kind { Audio, Video, Other, Subtitle } kind = Other;
    std::string codec;          // "aac", "mp3", "pcm_s16le", "h264", "hevc", "av1", "vp9", "mpeg4", "opus", "flac", "alac", ...; "" unknown
    uint32_t timescale = 1;     // a packet's times are in 1/timescale seconds
    int64_t  duration = 0;      // in timescale; 0 not known
    int width = 0, height = 0;                  // video
    int sample_rate = 0, channels = 0, bits = 0;   // sound
    bool is_protected = false;  // its packets are encrypted (the keys are someone else's business)
    Bytes extra;                // what the decoder is set up with (avcC, the AAC configuration, ...)
};

struct Packet {
    int      track = 0;
    int64_t  pts = 0, dts = 0;  // when shown, when decoded (in the track's timescale)
    uint64_t at = 0;            // where its bytes are
    uint32_t size = 0;
    bool     key = false;       // decodable by itself
};

class Reader {
public:
    virtual ~Reader() = default;
    virtual const std::vector<Track>& tracks() const = 0;
    // The next packet, in the order to be read; false at the end.
    virtual bool next(Packet& p) = 0;
    // Go to `time` (in seconds): the next packets are, for video, from the last one decodable
    // by itself that's shown at or before then, and for the other tracks from about there.
    // False if this reader can't (it then stays where it was).
    virtual bool seek(double time) { (void)time; return false; }
    // The last packet's bytes, where they don't lie in one piece in the file (Ogg cuts a
    // packet over pages); nothing where `at` and `size` say it all.
    virtual const Bytes* held() const { return nullptr; }
};

inline uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
inline uint32_t be32(const uint8_t* p) { return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | p[3]; }
inline uint64_t be64(const uint8_t* p) { return uint64_t{be32(p)} << 32 | be32(p + 4); }
inline uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
inline uint32_t le32(const uint8_t* p) { return uint32_t{p[0]} | uint32_t{p[1]} << 8 | uint32_t{p[2]} << 16 | uint32_t{p[3]} << 24; }

constexpr int64_t kNoTime = INT64_MIN;           // a packet whose time the file doesn't say
constexpr size_t kMostSamples = 20'000'000;      // packets a file may make us index
constexpr size_t kMostHeader = 256u << 20;       // bytes of a file's index held in memory

}  // namespace fbx::media
