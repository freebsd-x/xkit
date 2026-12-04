#include "xkit/video_decoder.h"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace fbx::xkit {

struct VideoDecoder::Ff {
    int fd = -1;
    Source read;
    int64_t total = 0, pos = 0;
    AVIOContext* io = nullptr;
    AVFormatContext* fmt = nullptr;
    AVCodecContext* codec = nullptr;
    SwsContext* sws = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    int stream = -1;
    double tb = 0;
    double start = 0;   // the stream's first timestamp, which is 0 to a page
    ~Ff() {
        if (sws) sws_freeContext(sws);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (codec) avcodec_free_context(&codec);
        if (fmt) avformat_close_input(&fmt);
        if (io) {
            av_freep(&io->buffer);
            avio_context_free(&io);
        }
        if (fd >= 0) ::close(fd);
    }
    static int readPacket(void* opaque, uint8_t* buf, int size) {
        auto* f = static_cast<Ff*>(opaque);
        if (f->pos >= f->total) return AVERROR_EOF;
        const int64_t n = f->read(f->pos, buf, std::min<int64_t>(size, f->total - f->pos));
        if (n == 0) return AVERROR_EOF;
        if (n < 0) return AVERROR(EIO);
        f->pos += n;
        return static_cast<int>(n);
    }
    static int64_t seekTo(void* opaque, int64_t offset, int whence) {
        auto* f = static_cast<Ff*>(opaque);
        if (whence & AVSEEK_SIZE) return f->total;
        switch (whence & ~AVSEEK_FORCE) {
        case SEEK_SET: f->pos = offset; break;
        case SEEK_CUR: f->pos += offset; break;
        case SEEK_END: f->pos = f->total + offset; break;
        default: return AVERROR(EINVAL);
        }
        return f->pos;
    }
};

VideoDecoder::VideoDecoder() noexcept = default;

VideoDecoder::~VideoDecoder() noexcept {
    quit_ = true;
    if (thread_.joinable()) thread_.join();
}

bool VideoDecoder::open(int fd, const std::string& name) noexcept {
    struct stat st{};
    const int own = ::dup(fd);
    if (own < 0) return false;
    if (::fstat(own, &st) != 0 || st.st_size <= 0) {
        ::close(own);
        return false;
    }
    const bool ok = open([own](int64_t offset, uint8_t* out, int64_t size) -> int64_t {
        ssize_t n;
        do n = ::pread(own, out, static_cast<size_t>(size), offset);
        while (n < 0 && errno == EINTR);
        return n;
    }, st.st_size, name);
    if (ok) ff_->fd = own;   // closed with the rest
    else ::close(own);
    return ok;
}

bool VideoDecoder::open(Source read, int64_t total, const std::string& name) noexcept {
    if (ff_ || !read || total <= 0) return false;   // once
    auto ff = std::make_unique<Ff>();
    ff->read = std::move(read);
    ff->total = total;
    constexpr int kBufferSize = 64 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
    if (!buffer) return false;
    ff->io = avio_alloc_context(buffer, kBufferSize, 0, ff.get(), &Ff::readPacket, nullptr, &Ff::seekTo);
    if (!ff->io) {
        av_free(buffer);
        return false;
    }
    ff->fmt = avformat_alloc_context();
    if (!ff->fmt) return false;
    ff->fmt->pb = ff->io;
    ff->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (avformat_open_input(&ff->fmt, name.c_str(), nullptr, nullptr) < 0) return false;   // (it freed fmt)
    if (avformat_find_stream_info(ff->fmt, nullptr) < 0) return false;
    const AVCodec* codec = nullptr;
    ff->stream = av_find_best_stream(ff->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (ff->stream < 0 || !codec) return false;
    AVStream* st = ff->fmt->streams[ff->stream];
    ff->codec = avcodec_alloc_context3(codec);
    if (!ff->codec || avcodec_parameters_to_context(ff->codec, st->codecpar) < 0) return false;
    ff->codec->thread_count = 0;
    if (avcodec_open2(ff->codec, codec, nullptr) < 0 || ff->codec->width <= 0 || ff->codec->height <= 0) return false;
    ff->tb = av_q2d(st->time_base);
    ff->start = st->start_time != AV_NOPTS_VALUE ? static_cast<double>(st->start_time) * ff->tb : 0;
    if (ff->fmt->duration != AV_NOPTS_VALUE) duration_ = static_cast<double>(ff->fmt->duration) / AV_TIME_BASE;
    else if (st->duration != AV_NOPTS_VALUE) duration_ = static_cast<double>(st->duration) * ff->tb;
    width_ = static_cast<uint32_t>(ff->codec->width);
    height_ = static_cast<uint32_t>(ff->codec->height);
    // (A sample aspect ratio other than square: the width it's shown at.)
    const AVRational sar = av_guess_sample_aspect_ratio(ff->fmt, st, nullptr);
    if (sar.num > 0 && sar.den > 0 && sar.num != sar.den) width_ = static_cast<uint32_t>(static_cast<double>(width_) * sar.num / sar.den);
    if (width_ > kMaxWidth) {
        height_ = std::max<uint32_t>(1, static_cast<uint32_t>(static_cast<uint64_t>(height_) * kMaxWidth / width_));
        width_ = kMaxWidth;
    }
    ff->sws = sws_getContext(ff->codec->width, ff->codec->height, ff->codec->pix_fmt, static_cast<int>(width_), static_cast<int>(height_),
                             AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    ff->frame = av_frame_alloc();
    ff->pkt = av_packet_alloc();
    if (!ff->sws || !ff->frame || !ff->pkt) return false;
    ff_ = std::move(ff);
    double at = 0;
    if (!next(at)) {   // the first frame, shown before it plays
        ff_.reset();
        return false;
    }
    publish(at);
    try {
        thread_ = std::thread([this] { run(); });
    } catch (...) {
        ff_.reset();
        return false;
    }
    return true;
}

void VideoDecoder::play() noexcept {
    if (ended_.load()) position_ = 0;   // (rewound when it ended)
    ended_ = false;
    playing_ = true;
}

void VideoDecoder::pause() noexcept { playing_ = false; }

void VideoDecoder::seek(double seconds) noexcept {
    seek_to_ = std::max(0.0, seconds);
    ended_ = false;
}

bool VideoDecoder::frame(uint64_t& version, std::vector<uint8_t>& rgba) noexcept {
    std::lock_guard lk(mu_);
    if (version_ == version || pixels_.empty()) return false;
    version = version_;
    rgba = pixels_;
    return true;
}

// The next frame into ff_->frame (and its time into `at`): false at the end, or broken.
bool VideoDecoder::next(double& at) noexcept {
    Ff& f = *ff_;
    av_frame_unref(f.frame);
    for (;;) {
        const int got = avcodec_receive_frame(f.codec, f.frame);
        if (got == 0) break;
        if (got != AVERROR(EAGAIN)) return false;   // the end (drained) or broken
        if (av_read_frame(f.fmt, f.pkt) < 0) {
            avcodec_send_packet(f.codec, nullptr);   // the end of the file: what's left
            continue;
        }
        if (f.pkt->stream_index == f.stream) avcodec_send_packet(f.codec, f.pkt);
        av_packet_unref(f.pkt);
    }
    const int64_t ts = f.frame->best_effort_timestamp;
    at = ts != AV_NOPTS_VALUE ? std::max(0.0, static_cast<double>(ts) * f.tb - f.start) : position_.load();
    return true;
}

// That frame, shown: what frame() gives from now on.
void VideoDecoder::publish(double at) noexcept {
    Ff& f = *ff_;
    std::vector<uint8_t> out(static_cast<size_t>(width_) * height_ * 4);
    uint8_t* dst[4] = {out.data(), nullptr, nullptr, nullptr};
    const int stride[4] = {static_cast<int>(width_ * 4), 0, 0, 0};
    sws_scale(f.sws, f.frame->data, f.frame->linesize, 0, f.codec->height, dst, stride);
    {
        std::lock_guard lk(mu_);
        pixels_ = std::move(out);
        ++version_;
    }
    position_ = at;
    if (on_frame) on_frame();
}

// Back to the start of the file.
void VideoDecoder::rewind() noexcept {
    av_seek_frame(ff_->fmt, -1, static_cast<int64_t>(ff_->start * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(ff_->codec);
}

void VideoDecoder::run() noexcept {
    using clock = std::chrono::steady_clock;
    Ff& f = *ff_;
    // Playing: a frame at `at` is due at wall_start + (at - pts_start) / rate.
    clock::time_point wall_start = clock::now();
    double pts_start = position_.load();
    bool was_playing = false;
    while (!quit_.load()) {
        if (const double to = seek_to_.exchange(-1); to >= 0) {
            av_seek_frame(f.fmt, -1, static_cast<int64_t>((to + f.start) * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(f.codec);
            // From the key frame before it to the frame at that time, shown.
            double at = 0;
            bool ok = false;
            while (!quit_.load() && next(at)) {
                ok = true;
                if (at + 0.001 >= to) break;
            }
            if (ok) publish(at);
            position_ = to;
            was_playing = false;
            continue;
        }
        if (!playing_.load()) {
            was_playing = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (!was_playing) {
            wall_start = clock::now();
            pts_start = position_.load();
            was_playing = true;
        }
        double at = 0;
        if (!next(at)) {
            rewind();
            if (loop_.load()) {
                position_ = 0;
                was_playing = false;
                continue;
            }
            playing_ = false;
            ended_ = true;
            position_ = duration_ > 0 ? duration_ : position_.load();
            if (on_ended) on_ended();
            continue;
        }
        // Wait until it's due (one that's late is shown at once).
        const double due = std::max(0.0, at - pts_start) / rate_.load();
        const auto when = wall_start + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(due));
        while (!quit_.load() && clock::now() < when && seek_to_.load() < 0 && playing_.load())
            std::this_thread::sleep_for(std::min<clock::duration>(when - clock::now(), std::chrono::milliseconds(20)));
        if (seek_to_.load() < 0) publish(at);
    }
}

}  // namespace fbx::xkit
