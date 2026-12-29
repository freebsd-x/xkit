#pragma once

extern "C" {
#include <libswscale/swscale.h>
}

// sws_getContext(…, SWS_BILINEAR) to RGBA. The "J" formats, which most JPEGs decode to, are the
// plain ones with the whole range of values. swscale takes them, but says "deprecated pixel
// format used" for every picture: it was more than half of the desktop's log. So it's told the
// plain format and the range instead; what comes out is the same to the byte.
namespace fbx::xkit {
inline SwsContext* openSwsToRgba(int w, int h, AVPixelFormat from, int to_w, int to_h) noexcept {
    AVPixelFormat plain = from;
    switch (from) {
    case AV_PIX_FMT_YUVJ420P: plain = AV_PIX_FMT_YUV420P; break;
    case AV_PIX_FMT_YUVJ422P: plain = AV_PIX_FMT_YUV422P; break;
    case AV_PIX_FMT_YUVJ444P: plain = AV_PIX_FMT_YUV444P; break;
    case AV_PIX_FMT_YUVJ440P: plain = AV_PIX_FMT_YUV440P; break;
    case AV_PIX_FMT_YUVJ411P: plain = AV_PIX_FMT_YUV411P; break;
    default: break;
    }
    SwsContext* s = sws_getContext(w, h, plain, to_w, to_h, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!s || plain == from) return s;
    int *from_table = nullptr, *to_table = nullptr, from_range = 0, to_range = 0, brightness = 0, contrast = 0, saturation = 0;
    if (sws_getColorspaceDetails(s, &from_table, &from_range, &to_table, &to_range, &brightness, &contrast, &saturation) >= 0)
        (void)sws_setColorspaceDetails(s, from_table, 1, to_table, to_range, brightness, contrast, saturation);
    return s;
}
}  // namespace fbx::xkit
