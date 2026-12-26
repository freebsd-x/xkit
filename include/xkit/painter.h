#pragma once

// The 2D canvas is a library of its own, x2d (sdk/x2d, "x2d/painter.h"): paths filled and
// stroked, gradients, transforms, clips, layers, text and pictures. This header keeps its
// names in fbx::xkit, as apps had them when it was part of the toolkit; a theme's colours
// (xkit::Color) are taken wherever it wants a colour. A CanvasWidget (xkit/canvas.h)
// shows what a Painter drew.
//
//   Painter p(canvas, scale);
//   Path line;
//   line.moveTo(0, 40).cubicTo(20, 0, 40, 80, 60, 40);
//   p.stroke(line, Brush(theme.accent), {.width = 2, .cap = Cap::Round});

#include "x2d/painter.h"
#include "xkit/theme.h"

namespace fbx::xkit {

using x2d::Brush;
using x2d::Cap;
using x2d::Join;
using x2d::Painter;
using x2d::Path;
using x2d::Stroke;
using x2d::TextMask;
using x2d::dashed;
using x2d::textMask;

[[nodiscard]] inline raster::Color toRaster(Color c) noexcept { return x2d::toRaster(x2d::Color{c.r, c.g, c.b, c.a}); }

}  // namespace fbx::xkit
