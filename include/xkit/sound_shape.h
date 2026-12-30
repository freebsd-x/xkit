#pragma once
// A decoder's sound as it's played: any usual kind of samples, any arrangement of speakers
// and any rate, to two channels of 16 bits at the rate asked for. By our own mixer and
// resampler (xkit/media), in place of swresample. For those who decode with libavcodec:
// xkit's own players, and the apps that play sound themselves.

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}
#include <cstdint>
#include <memory>
#include <vector>

#include "xkit/media/mix.h"
#include "xkit/media/resample.h"

namespace fbx::xkit {

class SoundShape {
public:
    // Null if this decoder's sound is of a kind that can't be taken.
    static std::unique_ptr<SoundShape> make(const AVCodecContext& a, int rate) noexcept {
        auto s = std::unique_ptr<SoundShape>(new SoundShape(rate));
        if (!s->shapeFor(a.sample_fmt, a.sample_rate, a.ch_layout)) return nullptr;
        return s;
    }
    // One that takes its kind from the first frame it's given. `quality`: how near half the
    // lower rate the resampler keeps the sound whole (music: Best).
    static std::unique_ptr<SoundShape> make(int rate, fbx::media::Resampler::Quality quality) noexcept {
        auto s = std::unique_ptr<SoundShape>(new SoundShape(rate));
        s->quality_ = quality;
        return s;
    }

    // A decoded frame, as frames of two 16-bit samples in `out` (which is emptied first). A
    // stream may change its kind as it goes (as AAC does when it turns out to be stereo).
    bool convert(const AVFrame& f, std::vector<int16_t>& out) noexcept {
        out.clear();
        if (f.nb_samples <= 0 || !f.extended_data || !f.extended_data[0]) return false;
        if (f.format != format_ || f.sample_rate != from_rate_ || av_channel_layout_compare(&f.ch_layout, &layout_) != 0)
            if (!shapeFor(static_cast<AVSampleFormat>(f.format), f.sample_rate, f.ch_layout)) return false;
        given_.clear();
        fbx::media::toFloat(f.extended_data, apart_, kind_, mixer_->from(), static_cast<size_t>(f.nb_samples), given_);
        mixed_.clear();
        mixer_->mix(given_, mixed_);
        timed_.clear();
        rate_->push(mixed_, timed_);
        out.resize(timed_.size());
        fbx::media::toS16(timed_, out.data());
        return !out.empty();
    }

    // The end of the sound: the last of it, which the resampler kept back. False if none.
    bool finish(std::vector<int16_t>& out) noexcept {
        out.clear();
        if (!rate_) return false;
        timed_.clear();
        rate_->finish(timed_);
        out.resize(timed_.size());
        fbx::media::toS16(timed_, out.data());
        return !out.empty();
    }

    ~SoundShape() { av_channel_layout_uninit(&layout_); }
    SoundShape(const SoundShape&) = delete;
    SoundShape& operator=(const SoundShape&) = delete;

private:
    explicit SoundShape(int rate) noexcept : to_rate_(rate) {}

    bool shapeFor(AVSampleFormat format, int rate, const AVChannelLayout& layout) noexcept {
        using fbx::media::Samples;
        using fbx::media::Speaker;
        Samples kind;
        switch (av_get_packed_sample_fmt(format)) {
            case AV_SAMPLE_FMT_U8: kind = Samples::U8; break;
            case AV_SAMPLE_FMT_S16: kind = Samples::S16; break;
            case AV_SAMPLE_FMT_S32: kind = Samples::S32; break;
            case AV_SAMPLE_FMT_FLT: kind = Samples::F32; break;
            case AV_SAMPLE_FMT_DBL: kind = Samples::F64; break;
            default: return false;
        }
        const int n = layout.nb_channels;
        if (n < 1 || n > 64 || rate <= 0) return false;
        // (A stream that doesn't say where its speakers are has the usual ones for their number.)
        AVChannelLayout said{};
        if (layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&said, n);
        else if (av_channel_layout_copy(&said, &layout) < 0) return false;
        std::vector<Speaker> speakers;
        for (int c = 0; c < n; ++c) {
            switch (av_channel_layout_channel_from_index(&said, static_cast<unsigned>(c))) {
                case AV_CHAN_FRONT_LEFT: speakers.push_back(Speaker::FrontLeft); break;
                case AV_CHAN_FRONT_RIGHT: speakers.push_back(Speaker::FrontRight); break;
                case AV_CHAN_FRONT_CENTER: speakers.push_back(Speaker::FrontCentre); break;
                case AV_CHAN_LOW_FREQUENCY: speakers.push_back(Speaker::Low); break;
                case AV_CHAN_BACK_LEFT: speakers.push_back(Speaker::BackLeft); break;
                case AV_CHAN_BACK_RIGHT: speakers.push_back(Speaker::BackRight); break;
                case AV_CHAN_FRONT_LEFT_OF_CENTER: speakers.push_back(Speaker::FrontLeftOfCentre); break;
                case AV_CHAN_FRONT_RIGHT_OF_CENTER: speakers.push_back(Speaker::FrontRightOfCentre); break;
                case AV_CHAN_BACK_CENTER: speakers.push_back(Speaker::BackCentre); break;
                case AV_CHAN_SIDE_LEFT: speakers.push_back(Speaker::SideLeft); break;
                case AV_CHAN_SIDE_RIGHT: speakers.push_back(Speaker::SideRight); break;
                default: speakers.push_back(Speaker::Other); break;
            }
        }
        av_channel_layout_uninit(&said);
        auto mixer = std::make_unique<fbx::media::Mixer>(speakers, 2);
        auto resampler = std::make_unique<fbx::media::Resampler>(rate, to_rate_, 2, quality_);
        if (!mixer->ok() || !resampler->ok()) return false;
        av_channel_layout_uninit(&layout_);
        if (av_channel_layout_copy(&layout_, &layout) < 0) return false;
        mixer_ = std::move(mixer);
        rate_ = std::move(resampler);
        kind_ = kind;
        apart_ = av_sample_fmt_is_planar(format) != 0;
        format_ = format;
        from_rate_ = rate;
        return true;
    }

    int to_rate_;
    fbx::media::Resampler::Quality quality_ = fbx::media::Resampler::Quality::Good;
    int format_ = AV_SAMPLE_FMT_NONE, from_rate_ = 0;
    AVChannelLayout layout_{};
    fbx::media::Samples kind_ = fbx::media::Samples::S16;
    bool apart_ = false;
    std::unique_ptr<fbx::media::Mixer> mixer_;
    std::unique_ptr<fbx::media::Resampler> rate_;
    std::vector<float> given_, mixed_, timed_;
};

}  // namespace fbx::xkit
