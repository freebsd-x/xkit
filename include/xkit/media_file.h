#pragma once
// Read media from a descriptor. A sandboxed app can't open a path, so what it has
// is the descriptor it was handed (XFileDialog::pickToOpen) or opened before the
// sandbox; FFmpeg gets at it through a custom reader.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct AVFormatContext;

namespace fbx::xkit {

// Open an FFmpeg input on `fd`. The caller keeps `fd` open and owned until
// closeMediaFd. Reads use pread, so several inputs may share one descriptor.
// `name` is only a hint for detecting the format. Null on failure.
[[nodiscard]] AVFormatContext* openMediaFd(int fd, const std::string& name = {}) noexcept;
void closeMediaFd(AVFormatContext*& ctx) noexcept;

// Decode the first frame of an image file to RGBA8. Anything FFmpeg reads: PNG,
// JPEG, GIF, WebP, BMP, TIFF and so on. Larger images are scaled down to fit
// max_dim. On failure, returns false and says why in `error`.
[[nodiscard]] bool decodeImageFd(int fd, const std::string& name, std::vector<uint8_t>& rgba,
                                 uint32_t& width, uint32_t& height, std::string& error,
                                 uint32_t max_dim = 4096) noexcept;

// All the pictures of a moving one (GIF, WebP, PNG), each with how long it's shown; a
// still one gives one. Stops when they're `max_bytes` together. `whole`: how large it is in the
// file, upright, if they've been scaled down to fit max_dim.
struct ImageFrame { std::vector<uint8_t> rgba; int ms = 100; };
[[nodiscard]] bool decodeMovingImageFd(int fd, const std::string& name, std::vector<ImageFrame>& frames,
                                       uint32_t& width, uint32_t& height, std::string& error,
                                       uint32_t max_dim = 2048, size_t max_bytes = 384u << 20,
                                       uint32_t* whole_width = nullptr, uint32_t* whole_height = nullptr) noexcept;

// A picture turned and mirrored as its file says to show it (a phone's photo or video,
// taken sideways): `matrix` is FFmpeg's display matrix. Quarter turns and mirrorings
// only; anything else leaves it as it is. True if width and height changed places.
bool applyDisplayMatrix(const int32_t* matrix, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height);
// Whether it would change places of width and height.
[[nodiscard]] bool displayMatrixTurns(const int32_t* matrix) noexcept;

// A sound file's bytes, all of it as samples at `rate` a second, each speaker's by itself
// (one, or left and right: more are mixed to those). Anything FFmpeg reads: MP3, AAC, Ogg,
// WAV, FLAC and so on. On failure, false, and why in `error`: also for more than
// kMostSoundBytes, or what comes to more than kMostSoundSamples, all speakers together (some
// 19 minutes in stereo at 44100: 400 MB), as anybody's file may be given; for a rate outside
// 3000 to 768000; and with no memory for it.
constexpr size_t kMostSoundBytes = 256u << 20, kMostSoundSamples = 100'000'000;
[[nodiscard]] bool decodeSound(std::string_view bytes, int rate, std::vector<std::vector<float>>& channels, std::string& error) noexcept;

// The whole file; false on a read error. Stops at max_bytes and fails.
[[nodiscard]] bool readAllFd(int fd, std::string& out, size_t max_bytes = 256u << 20) noexcept;

} // namespace fbx::xkit
