#pragma once
// A decoded picture to RGBA, in the picture's own colours: by our own conversion
// (planesToRgba; PlaneScaler first if the size changes), else by swscale's scaler. Left to
// itself swscale takes every picture to be as standard-definition video is (BT.601), and
// HD video, which is BT.709, came out with its greens and reds off.

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#include <algorithm>
#include <cstdint>
#include <utility>

#include <memory>
#include <vector>

#include "xkit/media/colour.h"
#include "xkit/media/scale.h"

namespace fbx::xkit {

// What a picture is, as far as its scaler goes.
struct PictureKind {
    int w = 0, h = 0, format = -1;
    AVColorSpace space = AVCOL_SPC_UNSPECIFIED;
    AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
    bool operator==(const PictureKind&) const = default;
    static PictureKind of(const AVFrame& f) noexcept { return {f.width, f.height, f.format, f.colorspace, f.color_range}; }
};

// Null if it can't be scaled from. `video`: one that doesn't say its colours has HD's from
// 720 lines on (as Chromium takes it); a still picture has JPEG's, which are BT.601's.
inline SwsContext* scalerToRgba(PictureKind k, int to_w, int to_h, bool video) noexcept {
    // (The "J" formats are the plain ones with the whole range: the old way to say it.)
    static constexpr std::pair<AVPixelFormat, AVPixelFormat> kJ[] = {
        {AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV420P}, {AV_PIX_FMT_YUVJ422P, AV_PIX_FMT_YUV422P}, {AV_PIX_FMT_YUVJ444P, AV_PIX_FMT_YUV444P},
        {AV_PIX_FMT_YUVJ440P, AV_PIX_FMT_YUV440P}, {AV_PIX_FMT_YUVJ411P, AV_PIX_FMT_YUV411P}};
    auto format = static_cast<AVPixelFormat>(k.format);
    bool whole = k.range == AVCOL_RANGE_JPEG;
    for (const auto& [j, plain] : kJ)
        if (format == j) format = plain, whole = true;
    if (k.w <= 0 || k.h <= 0 || format < 0) return nullptr;
    SwsContext* sws = sws_getContext(k.w, k.h, format, to_w, to_h, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(format);
    if (!sws || !d || d->nb_components < 3 || (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL))) return sws;
    int space = k.space;
    if (space == AVCOL_SPC_UNSPECIFIED || space == AVCOL_SPC_RESERVED) space = video && k.h >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
    (void)sws_setColorspaceDetails(sws, sws_getCoefficients(space), whole, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    return sws;
}

// A decoded picture as our own colour conversion (xkit/media/colour.h) takes it, to RGBA at
// its own size: false if it isn't of a kind that does (then swscale has it, as when the
// size changes too). Those that are: Y'CbCr in three planes or grey in one, 8 to 16 bits in
// this machine's byte order, chroma whole, halved across, or halved both ways; BT.601,
// BT.709 or BT.2020. Which is nearly all video. Colours it doesn't name: as scalerToRgba.
inline bool planesToRgba(const AVFrame& f, bool video, fbx::media::Planes& p) noexcept {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(f.format));
    if (!d || f.width <= 0 || f.height <= 0) return false;
    constexpr uint64_t kNot = AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_BITSTREAM |
                              AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_FLOAT | AV_PIX_FMT_FLAG_XYZ;
    if ((d->flags & kNot) || (d->nb_components != 1 && d->nb_components != 3)) return false;
    const int depth = d->comp[0].depth, bytes = depth > 8 ? 2 : 1;
    if (depth < 8 || depth > 16) return false;
    for (int c = 0; c < d->nb_components; ++c)      // each in a plane of its own, in order, nothing beside or below its bits
        if (d->comp[c].plane != c || d->comp[c].depth != depth || d->comp[c].shift != 0 || d->comp[c].offset != 0 || d->comp[c].step != bytes) return false;
    const bool grey = d->nb_components == 1;
    const int sx = grey ? 0 : d->log2_chroma_w, sy = grey ? 0 : d->log2_chroma_h;
    if (sx > 1 || sy > 1 || (sy == 1 && sx == 0)) return false;
    if (!f.data[0] || f.linesize[0] <= 0 || (!grey && (!f.data[1] || !f.data[2] || f.linesize[1] <= 0 || f.linesize[1] != f.linesize[2]))) return false;
    switch (f.colorspace) {
        case AVCOL_SPC_BT709: p.matrix = fbx::media::Matrix::Bt709; break;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M: p.matrix = fbx::media::Matrix::Bt601; break;
        case AVCOL_SPC_BT2020_NCL: p.matrix = fbx::media::Matrix::Bt2020; break;
        case AVCOL_SPC_UNSPECIFIED:
        case AVCOL_SPC_RESERVED: p.matrix = video && f.height >= 720 ? fbx::media::Matrix::Bt709 : fbx::media::Matrix::Bt601; break;
        default: return false;
    }
    // (The "J" formats are the plain ones with the whole range: the old way to say it.)
    const bool j = f.format == AV_PIX_FMT_YUVJ420P || f.format == AV_PIX_FMT_YUVJ422P || f.format == AV_PIX_FMT_YUVJ444P;
    // (A grey still picture that doesn't say is a JPEG of one plane, whose samples are the
    // whole range; a video that doesn't say has the narrower one.)
    p.full_range = j || f.color_range == AVCOL_RANGE_JPEG || (grey && !video && f.color_range == AVCOL_RANGE_UNSPECIFIED);
    p.y = f.data[0];
    p.u = grey ? nullptr : f.data[1];
    p.v = grey ? nullptr : f.data[2];
    p.y_stride = f.linesize[0];
    p.c_stride = grey ? 0 : f.linesize[1];
    p.w = f.width;
    p.h = f.height;
    p.sx = sx;
    p.sy = sy;
    p.bits = depth;
    p.red_first = true;
    // (JPEG says its colour samples lie between the columns; WebP, which is the same, doesn't say.)
    p.centred = f.chroma_location == AVCHROMA_LOC_CENTER || (!video && f.chroma_location == AVCHROMA_LOC_UNSPECIFIED);
    return true;
}

// Such a picture's planes brought to another size by our own scaler (xkit/media/scale.h),
// for the colour conversion to take from there: the 8-bit ones (deeper ones that change
// size are still swscale's). Weighed between neighbours, as swscale was asked to.
class PlaneScaler {
public:
    // `whole_chroma`: the colour planes come out at the picture's new size, not at a half of
    // it again. For a still picture made small, which else has only a half of the colour its
    // size could show (a video's frames, which are many, keep to the cheaper way).
    bool scale(const fbx::media::Planes& in, int to_w, int to_h, fbx::media::Planes& out, bool whole_chroma = false) noexcept {
        if (in.bits != 8 || to_w <= 0 || to_h <= 0) return false;
        const bool grey = !in.u || !in.v;
        const int to_sx = whole_chroma ? 0 : in.sx, to_sy = whole_chroma ? 0 : in.sy;
        const int cw = (in.w + in.sx) >> in.sx, ch = (in.h + in.sy) >> in.sy, to_cw = (to_w + to_sx) >> to_sx, to_ch = (to_h + to_sy) >> to_sy;
        const Kind kind{in.w, in.h, in.sx, in.sy, to_w, to_h, grey, whole_chroma};
        if (!luma_ || kind != kind_) {
            using fbx::media::Scaler;
            auto luma = std::make_unique<Scaler>(in.w, in.h, to_w, to_h, 1, Scaler::Filter::Linear);
            auto chroma = grey ? nullptr : std::make_unique<Scaler>(cw, ch, to_cw, to_ch, 1, Scaler::Filter::Linear);
            if (!luma->ok() || (chroma && !chroma->ok())) return false;
            luma_ = std::move(luma);
            chroma_ = std::move(chroma);
            kind_ = kind;
            y_.resize(static_cast<size_t>(to_w) * static_cast<size_t>(to_h));
            u_.resize(grey ? 0 : static_cast<size_t>(to_cw) * static_cast<size_t>(to_ch));
            v_.resize(u_.size());
        }
        luma_->scale(in.y, in.y_stride, y_.data(), to_w);
        if (!grey) {
            chroma_->scale(in.u, in.c_stride, u_.data(), to_cw);
            chroma_->scale(in.v, in.c_stride, v_.data(), to_cw);
        }
        out = in;
        out.y = y_.data();
        out.u = grey ? nullptr : u_.data();
        out.v = grey ? nullptr : v_.data();
        out.y_stride = to_w;
        out.c_stride = to_cw;
        out.w = to_w;
        out.h = to_h;
        out.sx = to_sx;
        out.sy = to_sy;
        return true;
    }

private:
    struct Kind {
        int w = 0, h = 0, sx = 0, sy = 0, to_w = 0, to_h = 0;
        bool grey = false, whole_chroma = false;
        bool operator==(const Kind&) const = default;
    };
    Kind kind_;
    std::unique_ptr<fbx::media::Scaler> luma_, chroma_;
    std::vector<uint8_t> y_, u_, v_;
};

// Room to leave past an RGBA picture's end: swscale's vector loops may write beyond a line's.
constexpr size_t scalerRoom(uint32_t w) noexcept { return static_cast<size_t>(w) * 4 * 2 + 256; }

}  // namespace fbx::xkit
