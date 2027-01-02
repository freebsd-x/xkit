#include "xkit/video_decoder.h"

#include "xkit/media_file.h"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <condition_variable>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

#include <cmath>
#include <cstring>
#include <utility>
#include <fcntl.h>
#include <sys/mman.h>

#include "shared/protocol.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/encryption_info.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include "picture_scaler.h"
#include "xkit/sound_shape.h"

namespace fbx::xkit {

// Where a locked packet's key ID is noted (VideoDecoder::keysWanted()).
struct KeyNote {
    VideoDecoder* d;
    void operator()(const std::array<uint8_t, 16>& id) const {
        std::lock_guard lock(d->wanted_mutex_);
        if (std::find(d->keys_wanted_.begin(), d->keys_wanted_.end(), id) == d->keys_wanted_.end() && d->keys_wanted_.size() < 16) d->keys_wanted_.push_back(id);
    }
};

namespace {

// The next packet, as av_read_frame; but one that's still locked (protected media read
// without its key: FFmpeg hands it on as it is, saying what it's locked with) is an error,
// and its key ID is noted. Decoded, it would be smears and noise.
int readPacket(AVFormatContext* fmt, AVPacket* pkt, const KeyNote& note) {
    const int got = av_read_frame(fmt, pkt);
    if (got < 0) return got;
    size_t size = 0;
    const uint8_t* side = av_packet_get_side_data(pkt, AV_PKT_DATA_ENCRYPTION_INFO, &size);
    if (!side) return got;
    if (AVEncryptionInfo* info = av_encryption_info_get_side_data(side, size)) {
        std::array<uint8_t, 16> id{};
        if (info->key_id && info->key_id_size == id.size()) {
            std::memcpy(id.data(), info->key_id, id.size());
            try { note(id); } catch (...) {}
        }
        av_encryption_info_free(info);
    }
    av_packet_unref(pkt);
    return AVERROR(EACCES);
}

// The keys as FFmpeg's reader of MP4 takes them ("decryption_keys": id=key:id=key, in hex).
AVDictionary* keyOptions(const std::vector<VideoDecoder::MediaKey>& keys) {
    if (keys.empty()) return nullptr;
    static const char* const kHex = "0123456789abcdef";
    std::string all;
    for (const auto& k : keys) {
        if (!all.empty()) all += ':';
        for (const uint8_t b : k.id) { all += kHex[b >> 4]; all += kHex[b & 15]; }
        all += '=';
        for (const uint8_t b : k.key) { all += kHex[b >> 4]; all += kHex[b & 15]; }
    }
    AVDictionary* options = nullptr;
    av_dict_set(&options, "decryption_keys", all.c_str(), 0);
    std::fill(all.begin(), all.end(), '\0');
    return options;
}

// avformat_open_input with them.
int openInput(AVFormatContext** fmt, const char* name, const std::vector<VideoDecoder::MediaKey>& keys) {
    AVDictionary* options = keyOptions(keys);
    const int got = avformat_open_input(fmt, name, nullptr, &options);
    av_dict_free(&options);
    return got;
}

}  // namespace

void VideoDecoder::setKeys(std::vector<MediaKey> keys) noexcept { keys_ = std::move(keys); }

std::vector<std::array<uint8_t, 16>> VideoDecoder::keysWanted() const noexcept {
    try {
        std::lock_guard lock(wanted_mutex_);
        return keys_wanted_;
    } catch (...) {
        return {};
    }
}

struct VideoDecoder::Ff {
    int fd = -1;
    Source read;
    int64_t total = 0, pos = 0;
    AVIOContext* io = nullptr;
    AVFormatContext* fmt = nullptr;
    AVCodecContext* codec = nullptr;
    SwsContext* sws = nullptr;
    PictureKind sws_from;                     // what it was made to scale from
    uint32_t out_w = 0, out_h = 0;            // and to
    fbx::media::ToBgra colours;               // (ours: the colours, and for 8-bit pictures the size)
    PlaneScaler resize;
    AVStream* st = nullptr;
    // The scaler for pictures of this size, format and colours (made again when they change):
    // shown at their sample aspect ratio, no wider than kMaxWidth.
    bool scaleFrom(const PictureKind& from) noexcept {
        const auto [w, h, format, space, range] = from;
        if (sws && from == sws_from) return true;
        if (w <= 0 || h <= 0 || format < 0) return false;
        uint32_t ow = static_cast<uint32_t>(w), oh = static_cast<uint32_t>(h);
        const AVRational sar = av_guess_sample_aspect_ratio(fmt, st, nullptr);
        if (sar.num > 0 && sar.den > 0 && sar.num != sar.den) ow = static_cast<uint32_t>(static_cast<double>(ow) * sar.num / sar.den);
        if (ow > kMaxWidth) {
            oh = std::max<uint32_t>(1, static_cast<uint32_t>(static_cast<uint64_t>(oh) * kMaxWidth / ow));
            ow = kMaxWidth;
        }
        SwsContext* made = scalerToRgba(from, static_cast<int>(ow), static_cast<int>(oh), true);
        if (!made) return false;
        if (sws) sws_freeContext(sws);
        sws = made;
        sws_from = from;
        out_w = ow;
        out_h = oh;
        return true;
    }
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    int stream = -1;
    bool turned = false;       // to be turned or mirrored as matrix says
    int32_t matrix[9] = {};
    double tb = 0;
    // Its sound, if it has any: decoded and made 44100 Hz stereo 16-bit.
    int aud_stream = -1;
    AVCodecContext* aud = nullptr;
    std::unique_ptr<SoundShape> shape;        // (the sound decoded, to what's played)
    AVFrame* aud_frame = nullptr;
    double aud_tb = 0;
    AVCodecContext* sub = nullptr;   // of sub_stream
    int sub_stream = -1;
    // The sound's own stream, when it's apart (setAudioSource): read straight through.
    struct AudioIn {
        Source read;
        int64_t pos = 0;
        AVIOContext* io = nullptr;
        AVFormatContext* fmt = nullptr;
        AVPacket* pkt = nullptr;
        bool done = false;     // its end (or broken)
        double ahead = -1;     // the time of the last of it decoded
        ~AudioIn() {
            if (pkt) av_packet_free(&pkt);
            if (fmt) avformat_close_input(&fmt);
            if (io) {
                av_freep(&io->buffer);
                avio_context_free(&io);
            }
        }
        static int readPacket(void* opaque, uint8_t* buf, int size) {
            auto* a = static_cast<AudioIn*>(opaque);
            const int64_t n = a->read(a->pos, buf, size);
            if (n == 0) return AVERROR_EOF;
            if (n < 0) return AVERROR(EIO);
            a->pos += n;
            return static_cast<int>(n);
        }
    };
    std::unique_ptr<AudioIn> ain;
    double start = 0;   // the stream's first timestamp, which is 0 to a page
    bool streaming = false;   // still coming: no size, no seeking (see open())
    ~Ff() {
        if (aud_frame) av_frame_free(&aud_frame);
        if (aud) avcodec_free_context(&aud);
        if (sub) avcodec_free_context(&sub);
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
        if (!f->streaming && f->pos >= f->total) return AVERROR_EOF;
        const int64_t n = f->read(f->pos, buf, f->streaming ? size : std::min<int64_t>(size, f->total - f->pos));
        if (n == 0) return AVERROR_EOF;
        if (n < 0) return AVERROR(EIO);
        f->pos += n;
        return static_cast<int>(n);
    }
    static int64_t seekTo(void* opaque, int64_t offset, int whence) {
        auto* f = static_cast<Ff*>(opaque);
        if (whence & AVSEEK_SIZE) return f->streaming ? AVERROR(ENOSYS) : f->total;
        switch (whence & ~AVSEEK_FORCE) {
        case SEEK_SET: f->pos = offset; break;
        case SEEK_CUR: f->pos += offset; break;
        case SEEK_END: f->pos = f->total + offset; break;
        default: return AVERROR(EINVAL);
        }
        return f->pos;
    }
};

namespace {
// What ends a pause: play(), a seek, the end. One for every player (they're few, and it's
// rare), as play() may come while the file is still being opened, and the header is an app's too.
struct Resumed {
    std::mutex mu;
    std::condition_variable cv;
    void tell() {
        { std::lock_guard<std::mutex> lk(mu); }   // (not between a player's look and its wait)
        cv.notify_all();
    }
};
Resumed& resumed() {
    static auto* r = new Resumed;   // (kept: a player may end after main does)
    return *r;
}
}

VideoDecoder::VideoDecoder() noexcept = default;

VideoDecoder::~VideoDecoder() noexcept {
    quit_ = true;
    resumed().tell();
    if (thread_.joinable()) thread_.join();
    if (void* r = ring_.load()) ::munmap(r, ring_bytes_);
}

namespace {
constexpr int kRate = 44100;
constexpr double kAudioLead = 0.2;    // how far ahead of what's playing sound is written at the start
constexpr size_t kRingSeconds = 4;
constexpr double kSoundAhead = 0.5;   // how long before it's heard a sound-only file's sound is read
}

bool VideoDecoder::hasAudio() const noexcept { return ff_ && ff_->aud; }

size_t VideoDecoder::audioRingBytes() const noexcept { return sizeof(shared::AudioRingHeader) + kRate * 2 * sizeof(int16_t) * kRingSeconds; }

int VideoDecoder::attachAudio() noexcept {
    if (!hasAudio() || ring_.load()) return -1;
    const size_t bytes = audioRingBytes();
    const int fd = shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    void* map = ::ftruncate(fd, static_cast<off_t>(bytes)) == 0 ? ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (map == MAP_FAILED) {
        ::close(fd);
        return -1;
    }
    ring_bytes_ = bytes;
    ring_ = map;   // (zeroed: a new shm object is)
    resync_ = true;
    return fd;
}

void VideoDecoder::setMuted(bool muted) noexcept {
    if (muted_.exchange(muted) != muted) resync_ = true;
}

uint64_t VideoDecoder::played() const noexcept {
    auto* h = static_cast<shared::AudioRingHeader*>(ring_.load());
    return h ? __atomic_load_n(&h->played_samples, __ATOMIC_ACQUIRE) : 0;
}

void VideoDecoder::silenceAhead() noexcept {
    if (!ring_.load()) return;
    auto* samples = reinterpret_cast<int16_t*>(static_cast<uint8_t*>(ring_.load()) + sizeof(shared::AudioRingHeader));
    std::memset(samples, 0, ring_bytes_ - sizeof(shared::AudioRingHeader));
}

// The audio frame just decoded, resampled and written where its time falls in the ring
// (late: dropped; too far ahead to fit: dropped too).
void VideoDecoder::writeAudio() noexcept {
    Ff& f = *ff_;
    if (!ring_.load() || !audio_clock_) return;
    std::vector<int16_t> pcm;
    if (!f.shape || !f.shape->convert(*f.aud_frame, pcm)) return;
    const int got = static_cast<int>(pcm.size() / 2);
    if (got <= 0) return;
    const int64_t ts = f.aud_frame->best_effort_timestamp;
    if (ts == AV_NOPTS_VALUE) return;
    const double t = static_cast<double>(ts) * f.aud_tb - f.start;   // (the video's zero)
    int count = got;
    int64_t at = static_cast<int64_t>(audio_base_) + 2 * std::llround((t - pts_start_) / play_rate_ * kRate);
    if (play_rate_ != 1.0) {
        // (From the first of it that's wanted; then one piece after the other.)
        if (stretched_to_ < 0) {
            if (t + static_cast<double>(got) / kRate <= pts_start_) return;
            stretch_.reset(play_rate_);
            stretched_to_ = at;
        }
        std::vector<int16_t> fitted;
        stretch_.feed(pcm.data(), static_cast<size_t>(got), fitted);
        pcm = std::move(fitted);
        count = static_cast<int>(pcm.size() / 2);
        at = stretched_to_;
        stretched_to_ += static_cast<int64_t>(pcm.size());
    }
    const uint64_t now = played();
    const size_t ring_n = (ring_bytes_ - sizeof(shared::AudioRingHeader)) / sizeof(int16_t);
    auto* samples = reinterpret_cast<int16_t*>(static_cast<uint8_t*>(ring_.load()) + sizeof(shared::AudioRingHeader));
    const double vol = muted_.load() ? 0.0 : volume_.load();
    for (int i = 0; i < count * 2; ++i) {
        const int64_t idx = at + i;
        if (idx < static_cast<int64_t>(now) + 256) continue;                        // too late (or about to be read)
        if (static_cast<uint64_t>(idx) >= now + ring_n - 1024) break;               // past what the ring holds ahead
        samples[static_cast<size_t>(idx) % ring_n] = static_cast<int16_t>(std::clamp(pcm[static_cast<size_t>(i)] * vol, -32768.0, 32767.0));
    }
}

namespace {
// The sound decoder for `a` (stream `as` of `fmt`), made 44100 Hz stereo 16-bit: into `f`.
template <typename Ff>
bool openSound(Ff& f, AVFormatContext* fmt, int as, const AVCodec* acodec) {
    AVCodecContext* a = avcodec_alloc_context3(acodec);
    if (!a) return false;
    if (avcodec_parameters_to_context(a, fmt->streams[as]->codecpar) < 0 || avcodec_open2(a, acodec, nullptr) < 0) {
        avcodec_free_context(&a);
        return false;
    }
    auto shape = SoundShape::make(*a, kRate);
    if (!shape) {
        avcodec_free_context(&a);
        return false;
    }
    f.aud = a;
    f.shape = std::move(shape);
    f.aud_stream = as;
    f.aud_tb = av_q2d(fmt->streams[as]->time_base);
    f.aud_frame = av_frame_alloc();
    return true;
}
}  // namespace

// The sound from a stream of its own (as a stream: straight through, no seeking). Without
// it (none there, or not decodable), the video plays silent.
void VideoDecoder::openAudioApart(Ff& f, Source read) noexcept {
    auto in = std::make_unique<Ff::AudioIn>();
    in->read = std::move(read);
    constexpr int kBufferSize = 16 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
    if (!buffer) return;
    in->io = avio_alloc_context(buffer, kBufferSize, 0, in.get(), &Ff::AudioIn::readPacket, nullptr, nullptr);
    if (!in->io) {
        av_free(buffer);
        return;
    }
    in->io->seekable = 0;
    in->fmt = avformat_alloc_context();
    if (!in->fmt) return;
    in->fmt->pb = in->io;
    in->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    in->fmt->probesize = 16 * 1024;
    in->fmt->max_analyze_duration = 200'000;
    if (openInput(&in->fmt, "media.m4a", keys_) < 0) return;   // (it freed fmt)
    if (avformat_find_stream_info(in->fmt, nullptr) < 0) return;
    const AVCodec* acodec = nullptr;
    const int as = av_find_best_stream(in->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &acodec, 0);
    in->pkt = av_packet_alloc();
    if (as < 0 || !acodec || !in->pkt || !openSound(f, in->fmt, as, acodec)) return;
    f.ain = std::move(in);
}

// A stream read again from elsewhere (sought): its demuxer made again over `read`, the
// same decoders, flushed. False if it couldn't be (the old one's gone too: at its end).
bool VideoDecoder::reopenStream(Source read) noexcept {
    Ff& f = *ff_;
    if (f.fmt) avformat_close_input(&f.fmt);
    if (f.io) {
        av_freep(&f.io->buffer);
        avio_context_free(&f.io);
    }
    f.read = std::move(read);
    f.pos = 0;
    constexpr int kBufferSize = 64 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
    if (!buffer) return false;
    f.io = avio_alloc_context(buffer, kBufferSize, 0, &f, &Ff::readPacket, nullptr, nullptr);
    if (!f.io) {
        av_free(buffer);
        return false;
    }
    f.io->seekable = 0;
    f.fmt = avformat_alloc_context();
    if (!f.fmt) return false;
    f.fmt->pb = f.io;
    f.fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    f.fmt->probesize = 64 * 1024;
    f.fmt->max_analyze_duration = 500'000;
    if (openInput(&f.fmt, "media.mp4", keys_) < 0) return false;   // (it freed fmt)
    if (avformat_find_stream_info(f.fmt, nullptr) < 0) return false;
    const int stream = av_find_best_stream(f.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (stream < 0) return false;
    f.stream = stream;
    f.st = f.fmt->streams[stream];
    f.tb = av_q2d(f.st->time_base);
    // Its decoder made again from what this stream says: read from another initialization
    // segment (another quality, dash.js's, its SPS/PPS its own), the last one's parameters
    // decode it to smears.
    if (const AVCodec* codec = avcodec_find_decoder(f.st->codecpar->codec_id)) {
        AVCodecContext* c = avcodec_alloc_context3(codec);
        if (c && avcodec_parameters_to_context(c, f.st->codecpar) >= 0) {
            c->thread_count = 0;
            if (avcodec_open2(c, codec, nullptr) >= 0) {
                avcodec_free_context(&f.codec);
                f.codec = c;
                c = nullptr;
            }
        }
        if (c) avcodec_free_context(&c);
    }
    avcodec_flush_buffers(f.codec);
    if (f.aud && !f.ain) {   // its own sound, in the same stream
        const int as = av_find_best_stream(f.fmt, AVMEDIA_TYPE_AUDIO, -1, stream, nullptr, 0);
        f.aud_stream = as;
        if (as >= 0) f.aud_tb = av_q2d(f.fmt->streams[as]->time_base);
        avcodec_flush_buffers(f.aud);
    }
    return true;
}

// The sound apart: decoded on until `until` (and written where it falls, when it's heard).
void VideoDecoder::pumpAudio(double until) noexcept {
    Ff& f = *ff_;
    Ff::AudioIn* in = f.ain.get();
    if (!in || !f.aud) return;
    while (!in->done && in->ahead < until && !quit_.load()) {
        if (readPacket(in->fmt, in->pkt, KeyNote{this}) < 0) {
            in->done = true;
            break;
        }
        if (in->pkt->stream_index == f.aud_stream && avcodec_send_packet(f.aud, in->pkt) == 0)
            while (avcodec_receive_frame(f.aud, f.aud_frame) == 0) {
                if (const int64_t ts = f.aud_frame->best_effort_timestamp; ts != AV_NOPTS_VALUE)
                    in->ahead = static_cast<double>(ts) * f.aud_tb + static_cast<double>(f.aud_frame->nb_samples) / std::max(1, f.aud_frame->sample_rate);
                writeAudio();
                av_frame_unref(f.aud_frame);
            }
        av_packet_unref(in->pkt);
    }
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
    if (ff_ || !read || total == 0) return false;   // once
    Source again;
    try {
        if (!keys_.empty() && total > 0) again = read;
    } catch (...) {}
    if (openWith(std::move(read), total, name)) return true;
    // Keys were given and none was its own: FFmpeg then stops without saying which it
    // wanted. Read once more without any, for what it's locked with. (A file; a stream
    // has gone by.)
    if (again && keysWanted().empty()) noteKeys(std::move(again), total, name);
    return false;
}

void VideoDecoder::noteKeys(Source read, int64_t total, const std::string& name) noexcept {
    auto ff = std::make_unique<Ff>();
    ff->read = std::move(read);
    ff->total = total;
    constexpr int kBufferSize = 64 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
    if (!buffer) return;
    ff->io = avio_alloc_context(buffer, kBufferSize, 0, ff.get(), &Ff::readPacket, nullptr, &Ff::seekTo);
    if (!ff->io) {
        av_free(buffer);
        return;
    }
    ff->fmt = avformat_alloc_context();
    if (!ff->fmt) return;
    ff->fmt->pb = ff->io;
    ff->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (avformat_open_input(&ff->fmt, name.c_str(), nullptr, nullptr) < 0) return;   // (it freed fmt)
    ff->pkt = av_packet_alloc();
    if (!ff->pkt) return;
    // (Its first packets: one of each track is enough, and they come together.)
    for (int i = 0; i < 64; ++i) {
        const int got = readPacket(ff->fmt, ff->pkt, KeyNote{this});
        if (got == AVERROR(EACCES)) continue;
        if (got < 0) break;
        av_packet_unref(ff->pkt);
    }
}

bool VideoDecoder::openWith(Source read, int64_t total, const std::string& name) noexcept {
    auto ff = std::make_unique<Ff>();
    ff->read = std::move(read);
    ff->total = total;
    ff->streaming = total < 0;
    constexpr int kBufferSize = 64 * 1024;
    auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
    if (!buffer) return false;
    // (A stream has no seeking at all: given a way to seek, FFmpeg sought back in one it
    // was told wasn't seekable, and lost its place: "partial file" past the first 64 KB.)
    ff->io = avio_alloc_context(buffer, kBufferSize, 0, ff.get(), &Ff::readPacket, nullptr, total < 0 ? nullptr : &Ff::seekTo);
    if (!ff->io) {
        av_free(buffer);
        return false;
    }
    ff->fmt = avformat_alloc_context();
    if (!ff->fmt) return false;
    ff->fmt->pb = ff->io;
    ff->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (ff->streaming) {
        // Straight through; and no more read ahead to find what it is than it takes (what
        // hasn't come yet would be waited for).
        ff->io->seekable = 0;
        ff->fmt->probesize = 64 * 1024;
        ff->fmt->max_analyze_duration = 500'000;
    }
    if (openInput(&ff->fmt, name.c_str(), keys_) < 0) return false;   // (it freed fmt)
    if (avformat_find_stream_info(ff->fmt, nullptr) < 0) return false;
    const AVCodec* codec = nullptr;
    ff->stream = av_find_best_stream(ff->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    // (A song's cover is a "video" of one picture: not what's played.)
    if (ff->stream >= 0 && (ff->fmt->streams[ff->stream]->disposition & AV_DISPOSITION_ATTACHED_PIC)) ff->stream = -1;
    if (ff->stream < 0) return openSoundOnly(std::move(ff));
    if (!codec) return false;
    AVStream* st = ff->fmt->streams[ff->stream];
    ff->codec = avcodec_alloc_context3(codec);
    if (!ff->codec || avcodec_parameters_to_context(ff->codec, st->codecpar) < 0) return false;
    ff->codec->thread_count = 0;
    if (avcodec_open2(ff->codec, codec, nullptr) < 0 || ff->codec->width <= 0 || ff->codec->height <= 0) return false;
    ff->tb = av_q2d(st->time_base);
    ff->start = st->start_time != AV_NOPTS_VALUE && !ff->streaming ? static_cast<double>(st->start_time) * ff->tb : 0;
    if (ff->streaming) duration_ = 0;   // (the page's MediaSource says)
    else if (ff->fmt->duration != AV_NOPTS_VALUE) duration_ = static_cast<double>(ff->fmt->duration) / AV_TIME_BASE;
    else if (st->duration != AV_NOPTS_VALUE) duration_ = static_cast<double>(st->duration) * ff->tb;
    ff->st = st;
    // (A stream's first frame may not have come within the little that's read to find what
    // it is: its pixel format then isn't known yet. The usual one meanwhile; each frame's own
    // is taken as it's decoded.)
    const int pix_fmt = ff->codec->pix_fmt != AV_PIX_FMT_NONE ? ff->codec->pix_fmt : AV_PIX_FMT_YUV420P;
    if (!ff->scaleFrom({ff->codec->width, ff->codec->height, pix_fmt, ff->codec->colorspace, ff->codec->color_range})) return false;
    // (Taken sideways, by a phone: how to turn it, to show it.)
    if (const AVPacketSideData* side = av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        side && side->size >= sizeof ff->matrix) {
        std::memcpy(ff->matrix, side->data, sizeof ff->matrix);
        ff->turned = true;
    }
    const bool turns = ff->turned && displayMatrixTurns(ff->matrix);
    width_ = turns ? ff->out_h : ff->out_w;
    height_ = turns ? ff->out_w : ff->out_h;
    ff->frame = av_frame_alloc();
    ff->pkt = av_packet_alloc();
    if (!ff->frame || !ff->pkt) return false;
    // Its sound, if any (and decodable): ready for when it's wanted.
    const AVCodec* acodec = nullptr;
    const int as = av_find_best_stream(ff->fmt, AVMEDIA_TYPE_AUDIO, -1, ff->stream, &acodec, 0);
    if (as >= 0 && acodec) {
        AVCodecContext* a = avcodec_alloc_context3(acodec);
        if (a && avcodec_parameters_to_context(a, ff->fmt->streams[as]->codecpar) >= 0 && avcodec_open2(a, acodec, nullptr) >= 0) {
            if (auto shape = SoundShape::make(*a, kRate)) {
                ff->aud = a;
                ff->shape = std::move(shape);
                ff->aud_stream = as;
                ff->aud_tb = av_q2d(ff->fmt->streams[as]->time_base);
                ff->aud_frame = av_frame_alloc();
                a = nullptr;
            }
        }
        if (a) avcodec_free_context(&a);
    }
    if (!ff->aud && audio_source_) openAudioApart(*ff, std::move(audio_source_));
    ff_ = std::move(ff);
    if (!ff_->streaming) readTracks();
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

// A file with sound and no pictures (a page's <audio>): played the same way, its sound
// written kSoundAhead before it's heard, and no frame to show.
bool VideoDecoder::openSoundOnly(std::unique_ptr<Ff> ff) noexcept {
    if (ff->streaming) return false;
    const AVCodec* acodec = nullptr;
    const int as = av_find_best_stream(ff->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &acodec, 0);
    if (as < 0 || !acodec || !openSound(*ff, ff->fmt, as, acodec)) return false;
    AVStream* st = ff->fmt->streams[as];
    ff->start = st->start_time != AV_NOPTS_VALUE ? static_cast<double>(st->start_time) * ff->aud_tb : 0;
    if (ff->fmt->duration != AV_NOPTS_VALUE) duration_ = static_cast<double>(ff->fmt->duration) / AV_TIME_BASE;
    else if (st->duration != AV_NOPTS_VALUE) duration_ = static_cast<double>(st->duration) * ff->aud_tb;
    ff->pkt = av_packet_alloc();
    if (!ff->pkt) return false;
    ff_ = std::move(ff);
    double at = 0;
    if (!next(at)) {   // (something of it decodes)
        ff_.reset();
        return false;
    }
    rewind();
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
    resumed().tell();
}

void VideoDecoder::pause() noexcept { playing_ = false; }

void VideoDecoder::seek(double seconds) noexcept {
    seek_to_ = std::max(0.0, seconds);
    position_ = seek_to_.load();   // (where it is from now on, as a page's currentTime has it)
    ended_ = false;
    resumed().tell();
}

bool VideoDecoder::frame(uint64_t& version, std::vector<uint8_t>& rgba) noexcept {
    uint32_t w = 0, h = 0;
    return frame(version, rgba, w, h);
}

bool VideoDecoder::frame(uint64_t& version, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height) noexcept {
    std::lock_guard lk(mu_);
    if (version_ == version || pixels_.empty()) return false;
    version = version_;
    rgba = std::move(pixels_);
    pixels_.clear();
    width = pixels_w_;
    height = pixels_h_;
    return true;
}

// The next frame into ff_->frame (and its time into `at`): false at the end, or broken.
void VideoDecoder::readTracks() noexcept {
    const auto named = [](const AVStream* s, const char* key) {
        const AVDictionaryEntry* e = av_dict_get(s->metadata, key, nullptr, 0);
        return std::string(e && e->value ? e->value : "");
    };
    for (unsigned i = 0; i < ff_->fmt->nb_streams; ++i) {
        const AVStream* s = ff_->fmt->streams[i];
        Track t{static_cast<int>(i), named(s, "language"), named(s, "title")};
        if (t.language == "und") t.language.clear();
        if (s->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && avcodec_find_decoder(s->codecpar->codec_id)) audio_tracks_.push_back(std::move(t));
        else if (s->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            const AVCodecDescriptor* d = avcodec_descriptor_get(s->codecpar->codec_id);
            if (d && (d->props & AV_CODEC_PROP_TEXT_SUB) && avcodec_find_decoder(s->codecpar->codec_id)) subtitle_tracks_.push_back(std::move(t));
        }
    }
    audio_track_ = ff_->aud ? ff_->aud_stream : -1;
}

// Another of the file's sound tracks, from here on.
void VideoDecoder::changeAudio(int stream) noexcept {
    Ff& f = *ff_;
    if (f.streaming || f.ain || stream == f.aud_stream || stream < 0 || stream >= static_cast<int>(f.fmt->nb_streams)) return;
    const AVCodecParameters* par = f.fmt->streams[stream]->codecpar;
    const AVCodec* codec = par->codec_type == AVMEDIA_TYPE_AUDIO ? avcodec_find_decoder(par->codec_id) : nullptr;
    if (!codec) return;
    AVCodecContext* old = std::exchange(f.aud, nullptr);
    std::unique_ptr<SoundShape> old_shape = std::move(f.shape);
    AVFrame* old_frame = std::exchange(f.aud_frame, nullptr);
    if (!openSound(f, f.fmt, stream, codec)) {   // (stays with the one it has)
        f.aud = old;
        f.shape = std::move(old_shape);
        f.aud_frame = old_frame;
        return;
    }
    if (old_frame) av_frame_free(&old_frame);
    if (old) avcodec_free_context(&old);
    audio_track_ = stream;
    resync_ = true;
}

// The packet just read is one of the subtitles being shown.
void VideoDecoder::readSubtitle() noexcept {
    Ff& f = *ff_;
    const AVStream* s = f.fmt->streams[f.pkt->stream_index];
    if (f.sub_stream != f.pkt->stream_index) {
        if (f.sub) avcodec_free_context(&f.sub);
        f.sub_stream = f.pkt->stream_index;
        const AVCodec* codec = avcodec_find_decoder(s->codecpar->codec_id);
        f.sub = codec ? avcodec_alloc_context3(codec) : nullptr;
        if (f.sub) f.sub->pkt_timebase = s->time_base;
        if (f.sub && (avcodec_parameters_to_context(f.sub, s->codecpar) < 0 || avcodec_open2(f.sub, codec, nullptr) < 0)) avcodec_free_context(&f.sub);
    }
    if (!f.sub || f.pkt->pts == AV_NOPTS_VALUE) return;
    AVSubtitle got{};
    int any = 0;
    if (avcodec_decode_subtitle2(f.sub, &got, &any, f.pkt) < 0 || !any) return;
    const double from = static_cast<double>(f.pkt->pts) * av_q2d(s->time_base) - f.start;
    double to = from + (f.pkt->duration > 0 ? static_cast<double>(f.pkt->duration) * av_q2d(s->time_base) : 4.0);
    if (f.pkt->duration <= 0 && got.end_display_time > 0 && got.end_display_time != UINT32_MAX) to = from + got.end_display_time / 1000.0;
    std::string text;
    for (unsigned i = 0; i < got.num_rects; ++i) {
        const char* line = got.rects[i]->ass ? got.rects[i]->ass : got.rects[i]->text;
        if (!line) continue;
        if (got.rects[i]->ass)   // "order,layer,style,name,left,right,vertical,effect,TEXT"
            for (int commas = 0; commas < 8 && *line; ++line) commas += *line == ',';
        if (!text.empty()) text += '\n';
        text += line;
    }
    avsubtitle_free(&got);
    if (!text.empty()) on_subtitle(from, to, text);
}

bool VideoDecoder::next(double& at, bool with_audio) noexcept {
    Ff& f = *ff_;
    if (!f.codec) {   // sound only: a piece of sound is its "frame"
        if (!f.aud || !f.aud_frame) return false;
        for (;;) {
            const int got = avcodec_receive_frame(f.aud, f.aud_frame);
            if (got == 0) break;
            if (got != AVERROR(EAGAIN)) return false;
            if (readPacket(f.fmt, f.pkt, KeyNote{this}) < 0) {
                avcodec_send_packet(f.aud, nullptr);
                continue;
            }
            if (f.pkt->stream_index == f.aud_stream) avcodec_send_packet(f.aud, f.pkt);
            av_packet_unref(f.pkt);
        }
        const int64_t ts = f.aud_frame->best_effort_timestamp;
        at = ts != AV_NOPTS_VALUE ? std::max(0.0, static_cast<double>(ts) * f.aud_tb - f.start) : position_.load();
        if (with_audio) writeAudio();
        av_frame_unref(f.aud_frame);
        return true;
    }
    av_frame_unref(f.frame);
    const auto timeOf = [&] {
        const int64_t ts = f.frame->best_effort_timestamp;
        return ts != AV_NOPTS_VALUE ? std::max(0.0, static_cast<double>(ts) * f.tb - f.start) : position_.load();
    };
    for (;;) {
        const int got = avcodec_receive_frame(f.codec, f.frame);
        if (got == 0) {
            if (timeOf() >= not_before_ || seek_to_.load() >= 0) break;   // (sought: seen to now, not once they're past)
            av_frame_unref(f.frame);
            continue;
        }
        if (got == AVERROR_EOF && goOn()) continue;
        if (got != AVERROR(EAGAIN)) return false;   // the end (drained) or broken
        if (readPacket(f.fmt, f.pkt, KeyNote{this}) < 0) {
            avcodec_send_packet(f.codec, nullptr);   // the end of the file: what's left
            continue;
        }
        if (f.pkt->stream_index == f.stream) {
            avcodec_send_packet(f.codec, f.pkt);
        } else if (with_audio && f.aud && !f.ain && f.pkt->stream_index == f.aud_stream && f.aud_frame) {
            if (avcodec_send_packet(f.aud, f.pkt) == 0)
                while (avcodec_receive_frame(f.aud, f.aud_frame) == 0) {
                    writeAudio();
                    av_frame_unref(f.aud_frame);
                }
        } else if (on_subtitle && f.pkt->stream_index == subtitle_track_.load()) {
            readSubtitle();
        }
        av_packet_unref(f.pkt);
    }
    at = timeOf();
    not_before_ = -1;
    frame_at_ = at;
    frame_lasts_ = f.frame->duration > 0 ? static_cast<double>(f.frame->duration) * f.tb : 1.0 / 30;
    if (with_audio && f.ain) pumpAudio(at + 0.5);   // (half a second ahead: what the ring holds is more)
    return true;
}

// The pictures go on in another part of the stream, from where the last one left off.
// (youtube.com's, a better quality once its window was made larger, decoded with the old
// one's parameters, were grey smears for the rest of the video.)
bool VideoDecoder::goOn() noexcept {
    if (!ff_->streaming || !next_part_ || quit_.load()) return false;
    Source from = next_part_(frame_at_ + frame_lasts_);
    if (!from || !reopenStream(std::move(from))) return false;
    not_before_ = frame_at_ + frame_lasts_ / 2;
    return true;
}

// That frame, shown: what frame() gives from now on.
void VideoDecoder::publish(double at) noexcept {
    Ff& f = *ff_;
    if (!f.codec) {   // sound only: the time, and no picture
        position_ = at;
        if (on_frame) on_frame();
        return;
    }
    // (Adaptive streaming changes size as it goes: a scaler for what this one is.)
    if (!f.scaleFrom(PictureKind::of(*f.frame))) return;
    const size_t bytes = static_cast<size_t>(f.out_w) * f.out_h * 4;
    std::vector<uint8_t> out(bytes + scalerRoom(f.out_w));
    uint8_t* dst[4] = {out.data(), nullptr, nullptr, nullptr};
    const int stride[4] = {static_cast<int>(f.out_w * 4), 0, 0, 0};
    // Our own conversion (and scaling, for 8-bit pictures) where the picture is of a usual kind; swscale's otherwise.
    fbx::media::Planes planes, sized;
    const bool same = f.out_w == static_cast<uint32_t>(f.frame->width) && f.out_h == static_cast<uint32_t>(f.frame->height);
    bool ours = !swscale_only && planesToRgba(*f.frame, true, planes);
    if (ours && !same) {
        ours = f.resize.scale(planes, static_cast<int>(f.out_w), static_cast<int>(f.out_h), sized);
        planes = sized;
    }
    if (!(ours && f.colours.convert(planes, out.data(), stride[0])))
        sws_scale(f.sws, f.frame->data, f.frame->linesize, 0, f.frame->height, dst, stride);
    out.resize(bytes);
    uint32_t w = f.out_w, h = f.out_h;
    if (f.turned) (void)applyDisplayMatrix(f.matrix, out, w, h);
    {
        std::lock_guard lk(mu_);
        pixels_ = std::move(out);
        pixels_w_ = w;
        pixels_h_ = h;
        ++version_;
    }
    width_ = w;
    height_ = h;
    position_ = at;
    if (on_frame) on_frame();
}

// Back to the start of the file.
void VideoDecoder::rewind() noexcept {
    if (ff_->streaming || av_seek_frame(ff_->fmt, -1, static_cast<int64_t>(ff_->start * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD) < 0) return;
    if (ff_->codec) avcodec_flush_buffers(ff_->codec);
    if (ff_->aud) avcodec_flush_buffers(ff_->aud);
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
            not_before_ = -1;
            if (!f.streaming && av_seek_frame(f.fmt, -1, static_cast<int64_t>((to + f.start) * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD) >= 0) {
                if (f.codec) avcodec_flush_buffers(f.codec);
                if (f.aud) avcodec_flush_buffers(f.aud);
            }
            // A stream: read again from the fragment with that time (it may wait for the page
            // to append it); and the sound apart from there too.
            if (f.streaming && seek_video_) {
                if (Source from = seek_video_(to); !from || !reopenStream(std::move(from))) {
                    playing_ = false;
                    ended_ = true;
                    position_ = to;
                    continue;
                }
                if (f.ain && seek_audio_)
                    if (Source sound = seek_audio_(to)) {
                        f.ain.reset();
                        if (f.aud) avcodec_free_context(&f.aud);
                        f.shape.reset();
                        if (f.aud_frame) av_frame_free(&f.aud_frame);
                        openAudioApart(f, std::move(sound));
                    }
            }
            silenceAhead();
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
            if (was_playing) silenceAhead();   // (what was written ahead: not heard after a pause)
            was_playing = false;
            // (Not looked at a hundred times a second for as long as it's paused.)
            std::unique_lock<std::mutex> lk(resumed().mu);
            resumed().cv.wait(lk, [&] { return quit_.load() || playing_.load() || seek_to_.load() >= 0; });
            continue;
        }
        if (const int to = want_audio_.exchange(-1); to >= 0) changeAudio(to);
        if (resync_.exchange(false) && was_playing) {
            silenceAhead();
            was_playing = false;   // (the clock starts again from here)
        }
        if (!was_playing) {
            wall_start = clock::now();
            pts_start = position_.load();
            was_playing = true;
            // With sound: the ring's clock from here, a little ahead.
            play_rate_ = rate_.load();
            stretched_to_ = -1;
            audio_clock_ = ring_.load() && !muted_.load() && play_rate_ >= kSoundRates[0] && play_rate_ <= kSoundRates[1];
            if (audio_clock_) {
                pts_start_ = pts_start;
                audio_base_ = (played() + static_cast<uint64_t>(kAudioLead * kRate) * 2) & ~uint64_t{1};
                wall_start += std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(kAudioLead));
                audio_seen_ = played();
                audio_seen_at_ = clock::now();
                // Its sound from here: read again from the key frame before this point (what
                // was read before the sound was wanted went unheard; a file often has the
                // sound for a stretch ahead of its pictures).
                if (!f.streaming && av_seek_frame(f.fmt, -1, static_cast<int64_t>((pts_start + f.start) * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD) >= 0) {
                    if (f.codec) avcodec_flush_buffers(f.codec);
                    if (f.aud) avcodec_flush_buffers(f.aud);
                }
                double at = 0;
                while (!f.streaming && !quit_.load() && next(at, true))
                    if (at + 0.001 >= pts_start) break;   // (the picture already shown: the next one comes next)
            }
        }
        double at = 0;
        if (!next(at, audio_clock_)) {
            // (The last frame, for as long as it's to be shown.)
            const double left = std::max(duration_ > 0 ? (duration_ - pts_start) / rate_.load() : 0.0, 0.01);
            const auto over = wall_start + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(left));
            const auto shown = [&] { return quit_.load() || seek_to_.load() >= 0 || !playing_.load() || resync_.load(); };
            while (!shown() && clock::now() < over)
                std::this_thread::sleep_for(std::min<clock::duration>(over - clock::now(), std::chrono::milliseconds(20)));
            if (shown()) continue;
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
        // Wait until it's due (one that's late is shown at once): by the sound being played,
        // when there's sound (unless it isn't moving: no device), else by the clock.
        // (Sound alone is read that much before it's heard, to be in the ring in time.)
        const double ahead = f.codec ? 0.0 : kSoundAhead;
        const double due = std::max(0.0, at - ahead - pts_start) / rate_.load();
        const auto when = wall_start + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(due));
        if (audio_clock_) {
            const uint64_t target = audio_base_ + static_cast<uint64_t>(std::max(0.0, at - ahead - pts_start_) / play_rate_ * kRate) * 2;
            while (!quit_.load() && seek_to_.load() < 0 && playing_.load() && !resync_.load()) {
                const uint64_t p = played();
                if (p >= target) break;
                if (p != audio_seen_) {
                    audio_seen_ = p;
                    audio_seen_at_ = clock::now();
                } else if (clock::now() - audio_seen_at_ > std::chrono::milliseconds(500)) {
                    audio_clock_ = false;   // not being played: by the clock from now on
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
        }
        if (!audio_clock_)
            while (!quit_.load() && clock::now() < when && seek_to_.load() < 0 && playing_.load())
                std::this_thread::sleep_for(std::min<clock::duration>(when - clock::now(), std::chrono::milliseconds(20)));
        if (seek_to_.load() < 0) publish(std::max(pts_start, at - ahead));
    }
}

}  // namespace fbx::xkit
