#include "xkit/canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

#include "x2d/gpu.h"
#include "xkit/application.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include "xkit/shared_image.h"

namespace fbx::xkit {

namespace {
// What one canvas may cost: a larger one is drawn with fewer pixels and stretched.
constexpr uint32_t kMaxSide = 4096;
constexpr uint64_t kMaxPixels = 8'000'000;

// The graphics device of the canvases drawn by the card: one for the program. Not a static
// object: it is given back by atexit, asked for once the device is open, so before the
// Vulkan driver takes itself apart.
struct Card {
    x2d::GpuRenderer* renderer = nullptr;
    std::string problem;
    uint64_t frames = 0;
    bool asked = false;
};
Card& card() {
    static Card c;
    return c;
}
}  // namespace

class RenderCanvas : public RenderNode {
public:
    explicit RenderCanvas(std::weak_ptr<CanvasWidget> w) : widget_(std::move(w)) { setKeepColors(true); }
    ~RenderCanvas() override {
        if (image_id_ && !shared_) retireImageId(image_id_);
    }

    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        float w = c.max_width_ < 50000 ? c.max_width_ : 300, h = c.max_height_ < 50000 ? c.max_height_ : 150;
        if (const auto widget = widget_.lock()) {
            if (widget->hasFixedSize()) w = widget->fixedWidth(), h = widget->fixedHeight();
            else if (widget->height_ > 0) h = widget->height_;
        }
        return c.clamp({w, h});
    }

    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        const auto w = widget_.lock();
        if (!w || !(size_.width_ > 0) || !(size_.height_ > 0)) return;
        draw(*w);
        if (pixels_.empty() && !shared_) return;
        fbx::shared::ImageData img;
        std::memset(&img, 0, sizeof(img));   // (its padding too: the list is compared byte for byte)
        img.x_ = o.x_;
        img.y_ = o.y_;
        img.width_ = size_.width_;
        img.height_ = size_.height_;
        img.texture_id_ = image_id_;
        img.pixel_ptr_ = shared_ ? nullptr : pixels_.data();   // (the window has the picture itself)
        img.pixel_width_ = canvas_->width();
        img.pixel_height_ = canvas_->height();
        img.uv_x1_ = 1.0f;
        img.uv_y1_ = 1.0f;
        img.opacity_ = 1.0f;
        dl.addCommand(fbx::shared::CommandType::DrawImage, {reinterpret_cast<const uint8_t*>(&img), sizeof(img)});
    }

    // (For tests: what's shown, straight RGBA.)
    [[nodiscard]] const std::vector<uint8_t>& pixels() const noexcept { return pixels_; }
    [[nodiscard]] uint32_t pixelWidth() const noexcept { return canvas_ ? canvas_->width() : 0; }
    [[nodiscard]] uint32_t pixelHeight() const noexcept { return canvas_ ? canvas_->height() : 0; }

private:
    void draw(CanvasWidget& w) {
        // As many pixels as the display has there, within what one canvas may cost.
        float density = displayScale() > 0 ? displayScale() : 1.0f;
        const auto side = [&](float v) { return static_cast<uint32_t>(std::max(1.0f, std::ceil(v * density))); };
        while (density > 0.05f && (side(size_.width_) > kMaxSide || side(size_.height_) > kMaxSide ||
                                  static_cast<uint64_t>(side(size_.width_)) * side(size_.height_) > kMaxPixels))
            density *= 0.5f;
        const uint32_t pw = side(size_.width_), ph = side(size_.height_);
        if (!canvas_ || canvas_->width() != pw || canvas_->height() != ph || density != density_) {
            canvas_ = std::make_unique<raster::Canvas>(pw, ph);
            density_ = density;
            w.all_ = true;
        }
        if (!w.all_ && !w.part_) return;
        if (w.on_card_ && w.draw_ && card().renderer && drawOnCard(w, pw, ph)) return;
        // (After a frame of the card's, the processor's picture is an old one.)
        if (std::exchange(by_card_, false)) {
            w.all_ = true;
            unshare();
        }
        if (w.draw_) {
            Painter p(*canvas_, density_);
            if (w.all_) {
                p.clear();
            } else {
                // The part, out to whole pixels: nothing half drawn at its edge.
                const int x0 = std::max(0, static_cast<int>(std::floor(w.part_->x0 * density_)));
                const int y0 = std::max(0, static_cast<int>(std::floor(w.part_->y0 * density_)));
                const int x1 = std::min(static_cast<int>(pw), static_cast<int>(std::ceil(w.part_->x1 * density_)));
                const int y1 = std::min(static_cast<int>(ph), static_cast<int>(std::ceil(w.part_->y1 * density_)));
                if (x1 > x0 && y1 > y0) {
                    canvas_->clearRect(x0, y0, x1 - x0, y1 - y0);
                    p.clipRect(static_cast<float>(x0) / density_, static_cast<float>(y0) / density_,
                               static_cast<float>(x1 - x0) / density_, static_cast<float>(y1 - y0) / density_);
                }
            }
            p.save();
            w.draw_(p, size_.width_, size_.height_);
            p.restore();
        }
        w.all_ = false;
        w.part_.reset();
        pixels_ = canvas_->toRaster().rgba;
        if (image_id_) retireImageId(image_id_);
        image_id_ = nextImageId();
    }

    // All of it by the card. False: it couldn't, and won't be asked again (a device that
    // has failed may take its time to fail the next frame too).
    bool drawOnCard(CanvasWidget& w, uint32_t pw, uint32_t ph) {
        x2d::Drawing drawing(pw, ph);
        {
            Painter p(drawing, density_);
            p.save();
            w.draw_(p, size_.width_, size_.height_);
            p.restore();
        }
        // Straight into a picture the window shows as it is, where the window has such (on a
        // card, not where the processor draws); or else read back.
        if (shared_ && (shared_->width != pw || shared_->height != ph)) unshare();
        if (!shared_ && !no_share_) {
            if (auto lent = makeSharedImage(pw, ph)) {
                x2d::SharedMemory m{.fd = lent->fd, .bytes = lent->bytes, .width = pw, .height = ph};
                std::memcpy(m.device.data(), lent->device, m.device.size());
                std::memcpy(m.driver.data(), lent->driver, m.driver.size());
                if ((surface_ = card().renderer->open(m))) {
                    lent->fd = -1;
                    lent->premultiplied = true;
                    if (image_id_) retireImageId(image_id_);
                    image_id_ = 0;
                    shared_ = std::move(lent);
                } else {
                    no_share_ = true;   // (not asked again: read back, then)
                }
            }
        }
        raster::Raster made;
        if (!(surface_ ? card().renderer->draw(drawing, *surface_) : card().renderer->draw(drawing, made))) {
            const std::string why = card().renderer->problem();
            unshare();
            CanvasWidget::closeCard();
            card().problem = why;
            card().asked = true;
            return false;
        }
        ++card().frames;
        by_card_ = true;
        w.all_ = false;
        w.part_.reset();
        pixels_ = std::move(made.rgba);
        if (image_id_ && !shared_) retireImageId(image_id_);
        image_id_ = nextImageId();
        if (shared_) shared_->id = image_id_;
        return true;
    }
    // No more of the window's picture: the next is pixels again.
    void unshare() noexcept {
        if (!shared_) return;
        surface_.reset();
        shared_.reset();
        image_id_ = 0;
    }

    std::weak_ptr<CanvasWidget> widget_;
    std::unique_ptr<raster::Canvas> canvas_;
    std::vector<uint8_t> pixels_;
    float density_ = 0;
    uint32_t image_id_ = 0;
    bool by_card_ = false, no_share_ = false;
    std::shared_ptr<SharedImage> shared_;                 // the window's picture, drawn in by the card
    std::shared_ptr<x2d::GpuRenderer::Surface> surface_;
};

class CanvasElement : public Element {
public:
    explicit CanvasElement(std::shared_ptr<CanvasWidget> w) {
        renderNode_ = std::make_shared<RenderCanvas>(w);
        renderNode_->setAccessibilityRole("Image");
        renderNode_->setAccessibilityLabel(w->accessibilityLabel());
        renderNode_->setFlexGrow(w->flexGrow());   // (a canvas that fills what's left of a row or a column)
        widget_ = std::move(w);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget>) noexcept override {}
    void unmount() noexcept override { parent_.reset(); }
    [[nodiscard]] bool handleEvent(const fbx::shared::InputMessage& e) noexcept override {
        using fbx::shared::InputEventType;
        CanvasWidget& w = *std::static_pointer_cast<CanvasWidget>(widget_);
        if (!w.on_pointer_ && !w.on_button_) return false;
        const bool finger = e.type_ == InputEventType::TouchDown || e.type_ == InputEventType::TouchMove;
        if (e.type_ == InputEventType::TouchUp) {       // (it says no place: where the finger was)
            if (w.on_button_ && e.modifiers_ == 0 && std::exchange(finger_, false)) w.on_button_(kLeft, false, x_, y_);
            return false;
        }
        if (e.type_ != InputEventType::MouseMove && e.type_ != InputEventType::MouseButton && !finger) return false;
        const Offset at = renderNode_->getAbsoluteOffset();
        const auto size = renderNode_->getSize();
        const float x = static_cast<float>(e.value_a_) - at.x_, y = static_cast<float>(e.value_b_) - at.y_;
        const bool over = x >= 0 && y >= 0 && x < size.width_ && y < size.height_;
        if (e.type_ == InputEventType::MouseButton) {
            if (!w.on_button_) return false;
            const uint32_t button = e.modifiers_ >> 16 != 0 ? e.modifiers_ >> 16 : kLeft;
            const auto bit = button >= kLeft && button < kLeft + 8 ? static_cast<uint8_t>(1u << (button - kLeft)) : uint8_t{0};
            if (e.char_value_ == 0) {
                if ((held_ & bit) == 0) return false;   // (it went down somewhere else)
                held_ = static_cast<uint8_t>(held_ & ~bit);
                w.on_button_(button, false, x, y);
                return true;
            }
            if (!over || bit == 0) return false;
            held_ |= bit;
            XApplication::capturePointerBeyond(shared_from_this());
            w.on_button_(button, true, x, y);
            return true;
        }
        if (finger && e.modifiers_ == 0) {              // (the first finger)
            x_ = x, y_ = y;
            if (e.type_ == InputEventType::TouchDown && over && w.on_button_) {
                if (w.on_pointer_) w.on_pointer_(x, y, true);
                w.over_ = finger_ = true;
                w.on_button_(kLeft, true, x, y);
                return true;
            }
        }
        if (!w.on_pointer_) return false;
        if (over || w.over_) w.on_pointer_(x, y, over);
        w.over_ = over;
        return false;   // (others under the pointer hear of it too)
    }

private:
    static constexpr uint32_t kLeft = CanvasWidget::kLeftButton;
    uint8_t held_ = 0;          // the buttons that went down here
    bool finger_ = false;       // and a finger, last at
    float x_ = 0, y_ = 0;
};

std::shared_ptr<Element> CanvasWidget::createElement() noexcept {
    return std::make_shared<CanvasElement>(std::static_pointer_cast<CanvasWidget>(shared_from_this()));
}

void CanvasWidget::setOnCard(bool on) noexcept {
    if (on == on_card_) return;
    on_card_ = on;
    redraw();
}

bool CanvasWidget::prepareCard(bool even_the_processors) {
    Card& c = card();
    if (std::exchange(c.asked, true)) return c.renderer != nullptr;
    auto made = x2d::GpuRenderer::create();
    if (!made) {
        c.problem = made.error();
        return false;
    }
    if ((*made)->onCpu() && !even_the_processors) {
        c.problem = "No graphics card: the processor draws";
        return false;
    }
    c.renderer = made->release();
    // (Closed when XApplication::Run ends: not from an exit handler, where unloading the
    // graphics driver leaves the driver's own handlers pointing at nothing.)
    return true;
}

const std::string& CanvasWidget::cardProblem() { return card().problem; }
uint64_t CanvasWidget::cardFrames() noexcept { return card().frames; }

void CanvasWidget::closeCard() noexcept {
    Card& c = card();
    delete std::exchange(c.renderer, nullptr);
    c.asked = false;
    c.problem.clear();
}

void CanvasWidget::redraw() noexcept {
    all_ = true;
    part_.reset();
    XApplication::requestFrame();
}

void CanvasWidget::redraw(float x, float y, float w, float h) noexcept {
    if (!(w > 0) || !(h > 0)) return;
    if (!all_) {
        const Box b{x, y, x + w, y + h};
        part_ = part_ ? Box{std::min(part_->x0, b.x0), std::min(part_->y0, b.y0), std::max(part_->x1, b.x1), std::max(part_->y1, b.y1)} : b;
    }
    XApplication::requestFrame();
}

}  // namespace fbx::xkit
