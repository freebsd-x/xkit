#pragma once
// swscale's scaler from a decoded picture to RGBA, in the picture's own colours. Left to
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

// Room to leave past an RGBA picture's end: swscale's vector loops may write beyond a line's.
constexpr size_t scalerRoom(uint32_t w) noexcept { return static_cast<size_t>(w) * 4 * 2 + 256; }

}  // namespace fbx::xkit
