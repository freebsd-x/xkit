#include "xkit/media_file.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include "xkit/sound_shape.h"
#include "xkit/video_decoder.h"
#include "picture_scaler.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <new>
#include <sys/stat.h>
#include <unistd.h>

namespace fbx::xkit {
namespace {

struct Reader {
    int     fd;
    int64_t pos = 0;
    std::string_view bytes{};   // these, not a descriptor's, if fd is -1
};

int readPacket(void* opaque, uint8_t* buf, int size) {
    auto* r = static_cast<Reader*>(opaque);
    if (r->fd < 0) {
        if (r->pos < 0 || static_cast<size_t>(r->pos) >= r->bytes.size()) return AVERROR_EOF;
        const size_t some = std::min(static_cast<size_t>(size), r->bytes.size() - static_cast<size_t>(r->pos));
        std::memcpy(buf, r->bytes.data() + r->pos, some);
        r->pos += static_cast<int64_t>(some);
        return static_cast<int>(some);
    }
    ssize_t n;
    do {
        n = ::pread(r->fd, buf, static_cast<size_t>(size), r->pos);
    } while (n < 0 && errno == EINTR);
    if (n == 0) return AVERROR_EOF;
    if (n < 0) return AVERROR(errno);
    r->pos += n;
    return static_cast<int>(n);
}

int64_t seekTo(void* opaque, int64_t offset, int whence) {
    auto* r = static_cast<Reader*>(opaque);
    struct stat st{};
    if (r->fd < 0) {
        const auto size = static_cast<int64_t>(r->bytes.size());
        if (whence & AVSEEK_SIZE) return size;
        switch (whence & ~AVSEEK_FORCE) {
        case SEEK_SET: r->pos = offset; break;
        case SEEK_CUR: r->pos += offset; break;
        case SEEK_END: r->pos = size + offset; break;
        default: return AVERROR(EINVAL);
        }
        return r->pos;
    }
    if (whence & AVSEEK_SIZE)
        return ::fstat(r->fd, &st) == 0 ? static_cast<int64_t>(st.st_size) : AVERROR(errno);
    switch (whence & ~AVSEEK_FORCE) {
    case SEEK_SET: r->pos = offset; break;
    case SEEK_CUR: r->pos += offset; break;
    case SEEK_END:
        if (::fstat(r->fd, &st) != 0) return AVERROR(errno);
        r->pos = st.st_size + offset;
        break;
    default: return AVERROR(EINVAL);
    }
    return r->pos;
}

AVFormatContext* openReader(const Reader& what, const std::string& name) noexcept {
    constexpr int kBufferSize = 64 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
    if (!buffer) return nullptr;
    auto* reader = new (std::nothrow) Reader(what);
    AVIOContext* io = reader ? avio_alloc_context(buffer, kBufferSize, 0, reader, readPacket, nullptr, seekTo)
                             : nullptr;
    AVFormatContext* ctx = io ? avformat_alloc_context() : nullptr;
    if (!ctx) {
        if (io) { av_freep(&io->buffer); avio_context_free(&io); } else { av_free(buffer); }
        delete reader;
        return nullptr;
    }
    ctx->pb = io;
    ctx->flags |= AVFMT_FLAG_CUSTOM_IO;
    // On failure this frees ctx, but a custom reader stays ours to free.
    if (avformat_open_input(&ctx, name.c_str(), nullptr, nullptr) < 0) {
        av_freep(&io->buffer);
        avio_context_free(&io);
        delete reader;
        return nullptr;
    }
    return ctx;
}

} // namespace

AVFormatContext* openMediaFd(int fd, const std::string& name) noexcept { return openReader(Reader{fd}, name); }

void closeMediaFd(AVFormatContext*& ctx) noexcept {
    if (!ctx) return;
    AVIOContext* io = ctx->pb;
    avformat_close_input(&ctx);
    if (io) {
        delete static_cast<Reader*>(io->opaque);
        av_freep(&io->buffer);
        avio_context_free(&io);
    }
}

static bool takePicture(const AVFrame* frame, uint32_t& width, uint32_t& height, std::string& error, uint32_t max_dim, AVRational base,
                        const std::function<bool(std::vector<uint8_t>&&, int64_t ms)>& each, bool& more, uint32_t (&whole)[2]) {
    if (frame->width <= 0 || frame->height <= 0) { error = "the image data is damaged"; return false; }
    const auto src_w = static_cast<uint32_t>(frame->width);
    const auto src_h = static_cast<uint32_t>(frame->height);
    whole[0] = src_w;
    whole[1] = src_h;
    const double scale = std::min(1.0, static_cast<double>(max_dim) / std::max(src_w, src_h));
    width  = std::max(1u, static_cast<uint32_t>(src_w * scale));
    height = std::max(1u, static_cast<uint32_t>(src_h * scale));

    std::vector<uint8_t> rgba;
    const size_t image_bytes = static_cast<size_t>(width) * height * 4;
    // Our own scaling and colour conversion (xkit/media) where the picture is of a usual kind:
    // JPEG's and video's Y'CbCr in planes of 8 bits (or deeper, at its own size). swscale's
    // otherwise: with transparency, RGB, a palette.
    // Room past the image: swscale's vector loops may write beyond a line's end, and
    // its last line's overrun went into whatever the heap had next (a page's script
    // values, overwritten by a row of a 34-pixel avatar: tistory.com's crashes).
    rgba.assign(image_bytes + scalerRoom(width), 0);
    fbx::media::Planes planes, sized;
    fbx::media::ToBgra colours;
    PlaneScaler resize;
    bool ours = !VideoDecoder::swscale_only && planesToRgba(*frame, false, planes);
    if (ours && (width != src_w || height != src_h)) {
        ours = resize.scale(planes, static_cast<int>(width), static_cast<int>(height), sized, true);
        planes = sized;
    }
    if (!(ours && colours.convert(planes, rgba.data(), static_cast<int>(width * 4)))) {
        SwsContext* sws = scalerToRgba(PictureKind::of(*frame), static_cast<int>(width), static_cast<int>(height), false);
        if (!sws) { error = "unsupported pixel format"; return false; }
        uint8_t* dst[4] = {rgba.data(), nullptr, nullptr, nullptr};
        int dst_stride[4] = {static_cast<int>(width * 4), 0, 0, 0};
        const int rows = sws_scale(sws, frame->data, frame->linesize, 0, static_cast<int>(src_h), dst, dst_stride);
        sws_freeContext(sws);
        if (rows <= 0) { error = "unsupported pixel format"; return false; }
    }
    rgba.resize(image_bytes);
    if (const AVFrameSideData* side = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX); side && side->size >= 9 * sizeof(int32_t))
        if (applyDisplayMatrix(reinterpret_cast<const int32_t*>(side->data), rgba, width, height)) std::swap(whole[0], whole[1]);
    const int64_t ticks = frame->duration;
    more = each(std::move(rgba), ticks > 0 && base.den > 0 ? av_rescale_q(ticks, base, AVRational{1, 1000}) : 0);
    return true;
}

// Every picture in the file up to what `each` lets through (false: enough).
static bool decodePictures(int fd, const std::string& name, uint32_t& width, uint32_t& height, std::string& error, uint32_t max_dim,
                           uint32_t (&whole)[2], const std::function<bool(std::vector<uint8_t>&&, int64_t ms)>& each) noexcept {
    AVFormatContext* fmt = openMediaFd(fd, name);
    if (!fmt) { error = "not a readable image"; return false; }
    struct Done {
        AVFormatContext*& fmt;
        AVCodecContext* codec = nullptr;
        AVFrame* frame = av_frame_alloc();
        AVPacket* packet = av_packet_alloc();
        ~Done() {
            av_packet_free(&packet);
            av_frame_free(&frame);
            avcodec_free_context(&codec);
            closeMediaFd(fmt);
        }
    } done{fmt};

    const AVCodec* decoder = nullptr;
    if (avformat_find_stream_info(fmt, nullptr) < 0 || !done.frame || !done.packet) {
        error = "not a readable image";
        return false;
    }
    const int stream = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (stream < 0 || !decoder) { error = "no decoder for this image format"; return false; }
    done.codec = avcodec_alloc_context3(decoder);
    if (!done.codec || avcodec_parameters_to_context(done.codec, fmt->streams[stream]->codecpar) < 0 ||
        avcodec_open2(done.codec, decoder, nullptr) < 0) {
        error = "no decoder for this image format";
        return false;
    }

    bool have = false, flushed = false, more = true;
    while (more) {
        const int rc = avcodec_receive_frame(done.codec, done.frame);
        if (rc == 0) {
            // (One damaged after others: those before it are what there is.)
            if (!takePicture(done.frame, width, height, error, max_dim, fmt->streams[stream]->time_base, each, more, whole)) return have;
            have = true;
            continue;
        }
        if (rc != AVERROR(EAGAIN) || flushed) break;
        if (av_read_frame(fmt, done.packet) < 0) {
            avcodec_send_packet(done.codec, nullptr);
            flushed = true;
            continue;
        }
        if (done.packet->stream_index == stream) avcodec_send_packet(done.codec, done.packet);
        av_packet_unref(done.packet);
    }
    if (!have) error = "the image data is damaged";
    return have;
}

bool decodeImageFd(int fd, const std::string& name, std::vector<uint8_t>& rgba, uint32_t& width,
                   uint32_t& height, std::string& error, uint32_t max_dim) noexcept {
    uint32_t whole[2] = {};
    return decodePictures(fd, name, width, height, error, max_dim, whole, [&](std::vector<uint8_t>&& p, int64_t) { rgba = std::move(p); return false; });
}

bool decodeMovingImageFd(int fd, const std::string& name, std::vector<ImageFrame>& frames, uint32_t& width, uint32_t& height,
                         std::string& error, uint32_t max_dim, size_t max_bytes, uint32_t* whole_width, uint32_t* whole_height) noexcept {
    frames.clear();
    size_t bytes = 0;
    uint32_t w = 0, h = 0, whole[2] = {};
    return decodePictures(fd, name, w, h, error, max_dim, whole, [&](std::vector<uint8_t>&& p, int64_t ms) {
        if (frames.empty()) {
            width = w;
            height = h;
            if (whole_width) *whole_width = whole[0];
            if (whole_height) *whole_height = whole[1];
        }
        else if (p.size() != frames.front().rgba.size()) return false;
        bytes += p.size();
        if (bytes > max_bytes && !frames.empty()) return false;
        // (What says nothing, or too little to be seen, goes at ten a second, as browsers do.)
        frames.push_back({std::move(p), ms > 10 ? static_cast<int>(std::min<int64_t>(ms, 60000)) : 100});
        return true;
    });
}

bool displayMatrixTurns(const int32_t* m) noexcept {
    // (x, y) goes to (m0 x + m3 y, m1 x + m4 y).
    return m[0] == 0 && m[4] == 0 && m[1] != 0 && m[3] != 0;
}

bool applyDisplayMatrix(const int32_t* m, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height) {
    const bool turns = displayMatrixTurns(m);
    if (!turns && !(m[1] == 0 && m[3] == 0 && m[0] != 0 && m[4] != 0)) return false;
    const size_t w = width, h = height;
    if (rgba.size() < w * h * 4) return false;
    // Which way across and down the picture runs, shown.
    const bool mirror_x = (turns ? m[3] : m[0]) < 0, mirror_y = (turns ? m[1] : m[4]) < 0;
    if (!turns && !mirror_x && !mirror_y) return false;
    const size_t ow = turns ? h : w, oh = turns ? w : h;
    std::vector<uint8_t> out(w * h * 4);
    for (size_t y = 0; y < oh; ++y) {
        const size_t v = mirror_y ? oh - 1 - y : y;
        for (size_t x = 0; x < ow; ++x) {
            const size_t u = mirror_x ? ow - 1 - x : x;
            const size_t from = turns ? u * w + v : v * w + u;   // (across shown is down the picture, turned)
            std::memcpy(&out[(y * ow + x) * 4], &rgba[from * 4], 4);
        }
    }
    rgba = std::move(out);
    width = static_cast<uint32_t>(ow);
    height = static_cast<uint32_t>(oh);
    return turns;
}

static bool decodeSoundInto(std::string_view bytes, int rate, std::vector<std::vector<float>>& channels, std::string& error) {
    if (rate < 3000 || rate > 768000) { error = "not a rate for sound"; return false; }
    if (bytes.size() > kMostSoundBytes) { error = "too large"; return false; }
    AVFormatContext* fmt = openReader(Reader{-1, 0, bytes}, {});
    if (!fmt) { error = "not a readable sound"; return false; }
    struct Done {
        AVFormatContext*& fmt;
        AVCodecContext* codec = nullptr;
        AVFrame* frame = av_frame_alloc();
        AVPacket* packet = av_packet_alloc();
        ~Done() {
            av_packet_free(&packet);
            av_frame_free(&frame);
            avcodec_free_context(&codec);
            closeMediaFd(fmt);
        }
    } done{fmt};
    const AVCodec* decoder = nullptr;
    if (avformat_find_stream_info(fmt, nullptr) < 0 || !done.frame || !done.packet) { error = "not a readable sound"; return false; }
    const int stream = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
    if (stream < 0 || !decoder) { error = "no sound in it, or none that can be decoded"; return false; }
    done.codec = avcodec_alloc_context3(decoder);
    if (!done.codec || avcodec_parameters_to_context(done.codec, fmt->streams[stream]->codecpar) < 0 || avcodec_open2(done.codec, decoder, nullptr) < 0) {
        error = "no decoder for this sound";
        return false;
    }
    const bool one = done.codec->ch_layout.nb_channels == 1;
    channels.resize(one ? 1 : 2);
    const auto shape = SoundShape::make(rate, fbx::media::Resampler::Quality::Best);
    std::vector<int16_t> pcm;
    const auto take = [&] {
        for (size_t i = 0; i + 1 < pcm.size(); i += 2)
            for (size_t c = 0; c < channels.size(); ++c) channels[c].push_back(static_cast<float>(pcm[i + c]) / 32768.0f);
    };
    bool flushed = false;
    while (channels[0].size() * channels.size() <= kMostSoundSamples) {
        const int rc = avcodec_receive_frame(done.codec, done.frame);
        if (rc == 0) {
            if (shape->convert(*done.frame, pcm)) take();
            continue;
        }
        if (rc != AVERROR(EAGAIN) || flushed) break;
        if (av_read_frame(fmt, done.packet) < 0) {
            avcodec_send_packet(done.codec, nullptr);
            flushed = true;
            continue;
        }
        if (done.packet->stream_index == stream) avcodec_send_packet(done.codec, done.packet);   // (one that's damaged is passed over)
        av_packet_unref(done.packet);
    }
    if (channels[0].size() * channels.size() > kMostSoundSamples) {
        channels = {};
        error = "too long";
        return false;
    }
    if (shape->finish(pcm)) take();
    if (channels[0].empty()) {
        channels.clear();
        error = "the sound data is damaged";
        return false;
    }
    return true;
}

bool decodeSound(std::string_view bytes, int rate, std::vector<std::vector<float>>& channels, std::string& error) noexcept {
    channels.clear();
    try {
        return decodeSoundInto(bytes, rate, channels, error);
    } catch (const std::exception&) {   // (bad_alloc, length_error)
    }
    channels = {};
    error = "out of memory";   // (short enough to need none itself)
    return false;
}

bool readAllFd(int fd, std::string& out, size_t max_bytes) noexcept {
    out.clear();
    char buf[64 * 1024];
    for (off_t pos = 0;;) {
        const ssize_t n = ::pread(fd, buf, sizeof(buf), pos);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return false;
        if (n == 0) return true;
        if (out.size() + static_cast<size_t>(n) > max_bytes) return false;
        out.append(buf, static_cast<size_t>(n));
        pos += n;
    }
}

} // namespace fbx::xkit
