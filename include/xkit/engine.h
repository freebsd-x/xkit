#pragma once

#include "xkit/widget.h"
#include "xkit/theme.h"
#include "xkit/render_node.h"
#include "xserver/unique_fd.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <cstdint>
#include <gbm.h>
#include <vulkan/vulkan.h>
#include "xrender/font_atlas.h"
#include "xrender/font_manager.h"
#include "xrender/text_shaper.h"

namespace fbx::xkit {

class VisualRenderBox {
public:
    VisualRenderBox(Color c) : color_(c) {}
    void setBorderRadius(float r) { radius_ = r; }
    void setDropShadow(float blur, float alpha) { blur_ = blur; alpha_ = alpha; }
    void setSize(float w, float h) { width_ = w; height_ = h; }

private:
    [[maybe_unused]] Color color_;
    float radius_{0};
    float blur_{0};
    float alpha_{0};
    float width_{0};
    float height_{0};
};

class RenderResult {
public:
    RenderResult(int fd) : damage_x_(0), damage_y_(0), damage_width_(0), damage_height_(0), dmabuf_fd_(fd) {}
    RenderResult(int fd, float dx, float dy, float dw, float dh) 
        : damage_x_(dx), damage_y_(dy), damage_width_(dw), damage_height_(dh), dmabuf_fd_(fd) {}
    
    xserver::UniqueFd exportDmabuf() {
        if (dmabuf_fd_ < 0) return xserver::UniqueFd(-1);
        return xserver::UniqueFd(dup(dmabuf_fd_));
    }
    void waitForCommitFence() {}

    float damage_x_{0}, damage_y_{0}, damage_width_{0}, damage_height_{0};
    // The parts of that which did change, if there's more than one (at most Areas::kMost).
    struct Area { float x, y, width, height; };
    std::vector<Area> areas_;
    // Which of the engine's two alternating render buffers this frame used.
    // Carried to the compositor in FrameReady.buffer_index_ so it composites
    // the buffer the client just finished, not the one it's about to draw into.
    uint32_t buffer_index_{0};

private:
    int dmabuf_fd_{-1};
};

struct SharedImage;

class VulkanEngine {
public:
    VulkanEngine();
    ~VulkanEngine();

    // w × h is the window's size in logical pixels; `scale` device pixels to each
    // (HiDPI: protocol.h's kScales). The buffers are w × scale by h × scale, and
    // what's painted, laid out in logical pixels, is drawn scaled to them.
    bool init(int w, int h, float scale = 1.0f);
    RenderResult paint(std::shared_ptr<RenderNode> root);
    // The last one painted didn't get to the compositor: the next is sent whole, the same or not.
    void frameLost() noexcept { have_last_frame_ = false; }
    // The window's now this size (logical), at this scale (or the one it had): new
    // buffers to draw in (the old ones stay, and false, if they can't be had).
    bool resize(int w, int h) { return resize(w, h, scale_); }
    bool resize(int w, int h, float scale);
    [[nodiscard]] float scale() const noexcept { return scale_; }
    // A logical length, in the buffers' pixels.
    [[nodiscard]] static uint32_t devicePixels(int logical, float scale) noexcept;
    uint32_t getStride() const noexcept;

    // When true, paint() clears the surface to fully transparent instead of the
    // opaque window background. The desktop shell uses this so its empty desktop
    // area lets app windows (which the compositor stacks below the shell) show
    // through; only its panels/overlays draw opaque pixels. Apps keep the
    // default opaque clear so their own background is solid.
    void setTransparentClear(bool t) noexcept { transparent_clear_ = t; }

    // Copy the last-painted render target back to CPU memory as packed pixels
    // (BGRA8, so a uint32_t reads as 0xAARRGGBB on little-endian). Inspection /
    // test hook: paint() must have run first. Returns an empty vector on failure
    // (no device, or the buffer/copy could not be created).
    std::vector<uint32_t> readbackPixels(uint32_t w, uint32_t h);

    // Called with the buffer paint() is about to draw into (counted as buffer_index_
    // is), just before it does: the app waits there until the compositor no longer
    // reads that buffer. Not called for a frame that's the same as the one before.
    void setBeforeDrawing(std::function<void(uint32_t)> f) { before_drawing_ = std::move(f); }

    // Draw every frame whole, as a GPU does. (Drawing on the CPU, only what changed is.)
    void setWholeFrames(bool whole) noexcept { whole_frames_ = whole; }
    // Off: pictures with nothing see-through and rectangles with square corners are drawn
    // like the others (for tests: the pixels must be the same).
    void setPlainPictures(bool plain) noexcept { plain_pictures_ = plain; }
    // Drawn by the processor (no graphics card): where frames are drawn in part, and moved.
    [[nodiscard]] bool drawnByCpu() const noexcept { return software_; }
    // Frames that were the one before with a part of it moved (for tests).
    [[nodiscard]] uint64_t movedFrames() const noexcept { return moved_frames_; }

    // See xkit/shared_image.h.
    [[nodiscard]] std::shared_ptr<SharedImage> makeSharedImage(uint32_t w, uint32_t h);
    void waitForLastFrame() noexcept;

    // The buffers' size, in device pixels (logical × scale_).
    uint32_t window_w_{1920};
    uint32_t window_h_{1080};
    float scale_{1.0f};

private:
    int drm_fd_{-1};
    struct gbm_device* gbm_dev_{nullptr};
    struct gbm_bo* gbm_bo_{nullptr};
    std::unique_ptr<fbx::xrender::FontAtlas> font_atlas_;
    std::unique_ptr<fbx::xrender::TextShaper> text_shaper_;

    // Vulkan Handles
    VkInstance instance_{VK_NULL_HANDLE};
    VkPhysicalDevice physical_device_{VK_NULL_HANDLE};
    VkDevice device_{VK_NULL_HANDLE};
    VkQueue queue_{VK_NULL_HANDLE};
    uint32_t queue_family_index_{0};
    // Double-buffered render targets. The client draws into buffer
    // current_buffer_ and hands that fd to the compositor, then flips the index
    // so the next frame draws into the OTHER buffer while the compositor is
    // still sampling this one — no shared buffer is read and written at once,
    // which is what caused tearing on the live 60Hz scanout. render_pass_ is
    // format-compatible with both framebuffers, so it stays single.
    static constexpr int kBufferCount = 2;
    struct RenderTarget {
        VkImage image{VK_NULL_HANDLE};
        VkDeviceMemory memory{VK_NULL_HANDLE};
        VkImageView view{VK_NULL_HANDLE};
        VkFramebuffer framebuffer{VK_NULL_HANDLE};
        int fd{-1};   // the memory, exported
        bool all_stale{true};   // nothing of it can be kept
    };
    RenderTarget targets_[kBufferCount];
    uint32_t generation_{0};   // how many times they've been made anew (a resized window's)
    [[nodiscard]] bool createTarget(RenderTarget& t, uint32_t w, uint32_t h) noexcept;
    void destroyTarget(RenderTarget& t) noexcept;
    VkRenderPass render_pass_{VK_NULL_HANDLE};
    VkRenderPass render_pass_over_{VK_NULL_HANDLE};   // the same, over what's there
    int current_buffer_{0};       // buffer the NEXT paint() will draw into
    std::function<void(uint32_t)> before_drawing_;
    int last_painted_buffer_{0};  // buffer the LAST paint() drew into (readback)
    bool transparent_clear_{false}; // clear to transparent (desktop shell) vs opaque
    VkCommandPool command_pool_{VK_NULL_HANDLE};
    
    // UI Pipelines
    VkPipeline solid_pipeline_{VK_NULL_HANDLE};
    VkPipelineLayout solid_pipeline_layout_{VK_NULL_HANDLE};
    
    VkPipeline image_pipeline_{VK_NULL_HANDLE};
    VkPipelineLayout image_pipeline_layout_{VK_NULL_HANDLE};
    VkDescriptorSetLayout image_set_layout_{VK_NULL_HANDLE};
    
    VkPipeline text_pipeline_{VK_NULL_HANDLE};
    VkPipelineLayout text_pipeline_layout_{VK_NULL_HANDLE};
    VkDescriptorSetLayout text_set_layout_{VK_NULL_HANDLE};
    // A run of glyphs in one draw (ui_glyphs): each glyph an entry of this buffer. Without
    // them (older shaders beside the program), a draw a glyph as before.
    struct GlyphEntry { float color[4], rect[4], uv[4]; };
    VkPipeline glyphs_pipeline_{VK_NULL_HANDLE};
    VkPipeline image_plain_pipeline_{VK_NULL_HANDLE};   // (ui_image_plain: no blending)
    VkPipeline solid_plain_pipeline_{VK_NULL_HANDLE}, solid_opaque_pipeline_{VK_NULL_HANDLE};   // (ui_solid_plain; the second doesn't blend)
    bool plain_pictures_{true};
    VkPipelineLayout glyphs_pipeline_layout_{VK_NULL_HANDLE};
    VkBuffer glyphs_buffer_{VK_NULL_HANDLE};
    VkDeviceMemory glyphs_memory_{VK_NULL_HANDLE};
    GlyphEntry* glyphs_map_{nullptr};
    uint32_t glyphs_used_{0};
    static constexpr uint32_t kGlyphsAFrame = 32768;

    VkSampler sampler_{VK_NULL_HANDLE};
    VkDescriptorPool descriptor_pool_{VK_NULL_HANDLE};

    // Font Atlas Vulkan Resources: a texture per page of the glyph atlas.
    struct AtlasPage {
        VkImage image{VK_NULL_HANDLE};
        VkDeviceMemory memory{VK_NULL_HANDLE};
        VkImageView view{VK_NULL_HANDLE};
        VkDescriptorSet set{VK_NULL_HANDLE};
    };
    std::vector<AtlasPage> atlas_pages_;
    VkDescriptorSet atlas_descriptor_set_{VK_NULL_HANDLE};   // the first page's: set once text can be drawn

    // Uploaded DrawImage textures, by ImageData::texture_id_ (content identity;
    // the pixel address only when no id is given). An image not drawn in a
    // frame is released at the start of the next one — they used to live
    // forever, and after the descriptor pool's 100 sets every new image drew
    // black (Maps, which redraws per tile, went black within seconds).
    struct UploadedImage {
        VkDescriptorSet set{VK_NULL_HANDLE};
        VkImage         image{VK_NULL_HANDLE};
        VkDeviceMemory  memory{VK_NULL_HANDLE};
        VkImageView     view{VK_NULL_HANDLE};
        uint64_t        last_frame{0};
        uint64_t        bytes{0};
        uint32_t        width{0}, height{0};
        bool            opaque{false};   // every pixel (looked at when the CPU draws)
    };
    std::vector<UploadedImage> spare_;   // retired images, for new ones of their size
    uint64_t kept_bytes_{0};
    VkBuffer staging_buffer_{VK_NULL_HANDLE};
    VkDeviceMemory staging_memory_{VK_NULL_HANDLE};
    void* staging_map_{nullptr};
    uint64_t staging_size_{0};   // what images with an id of their own hold (see evictUnusedImages)
    std::unordered_map<uint64_t, UploadedImage> uploaded_;
    uint64_t frame_no_{0};
    // The last frame drawn, as its display list's bytes: an identical one isn't drawn again.
    std::vector<uint8_t> last_frame_cmds_, last_frame_data_;
    uint32_t last_frame_w_ = 0, last_frame_h_ = 0;
    bool have_last_frame_ = false;
    // Only what changed is drawn again, and said to have changed (when it's the CPU that
    // draws): the last frame's commands, each with where it drew, are kept to compare.
    struct PixelRect {
        int32_t x0{0}, y0{0}, x1{0}, y1{0};
        [[nodiscard]] bool empty() const noexcept { return x1 <= x0 || y1 <= y0; }
        [[nodiscard]] PixelRect united(const PixelRect& o) const noexcept;
        [[nodiscard]] PixelRect within(const PixelRect& o) const noexcept;
        [[nodiscard]] int64_t area() const noexcept { return empty() ? 0 : static_cast<int64_t>(x1 - x0) * (y1 - y0); }
        bool operator==(const PixelRect&) const = default;
    };
    // A few rectangles that don't overlap: two small things that changed far apart are two,
    // not all there is between them.
    struct Areas {
        static constexpr size_t kMost = 4;
        std::vector<PixelRect> rects;
        void add(PixelRect r);
        [[nodiscard]] bool empty() const noexcept { return rects.empty(); }
        [[nodiscard]] PixelRect around() const noexcept;
    };
    struct DrawnCommand {
        fbx::shared::CommandType type;
        uint32_t offset, size;   // its data
        PixelRect clip;
        PixelRect bounds;        // the pixels it may touch
    };
    bool software_ = false, whole_frames_ = false;
    uint8_t device_uuid_[16]{}, driver_uuid_[16]{};
    std::vector<DrawnCommand> last_drawn_;
    float last_clear_[4]{};
    Areas stale_[kBufferCount];   // what each buffer lacks of the frames since it was drawn in
    [[nodiscard]] std::vector<DrawnCommand> listCommands(const fbx::xrender::DisplayList& dl) const;
    [[nodiscard]] PixelRect boundsOf(const DrawnCommand& c, const uint8_t* data);
    // Fills in the commands' bounds; what differs from the last frame's.
    [[nodiscard]] Areas findChanged(std::vector<DrawnCommand>& now, std::span<const uint8_t> data,
                                    std::span<const uint8_t> last_data);
    // Shaped text runs, kept across frames (see shapedRun).
    struct ShapedRun {
        std::vector<xrender::ShapedGlyph> glyphs;
        uint64_t last_frame = 0;
    };
    std::unordered_map<std::string, ShapedRun> shaped_runs_;
    static constexpr size_t kShapedBytes = size_t{8} << 20;
    size_t shaped_bytes_ = 0, shaped_limit_ = kShapedBytes;   // about what they take, and when to look which can go
    std::string shapedRunKey(const xrender::FontFace* face, const std::string& text) const;
    bool shapedRunCached(const xrender::FontFace* face, const std::string& text) const;
    const std::vector<xrender::ShapedGlyph>& shapedRun(const xrender::FontFace* face, const std::string& text);
    void releaseImage(UploadedImage& u) noexcept;
    // Which commands something opaque drawn later hides.
    // A frame that is the last one with a part of it moved up or down (a list scrolled):
    // that part is copied from the last frame's buffer, and only `redo` is drawn.
    struct Scrolled { PixelRect area; int32_t dy{0}; std::vector<PixelRect> redo; };
    uint64_t moved_frames_{0};
    static constexpr int64_t kWorthMoving = 64 * 1024;   // pixels changed; less is as soon drawn
    [[nodiscard]] bool findScrolled(const std::vector<DrawnCommand>& now, std::span<const uint8_t> data,
                                    const std::vector<DrawnCommand>& was, std::span<const uint8_t> last_data, Scrolled& out) const;
    // The same pixels in rectangles that don't overlap (drawn twice is blended twice).
    [[nodiscard]] static std::vector<PixelRect> apart(const std::vector<PixelRect>& rects);
    [[nodiscard]] std::vector<bool> findHidden(const std::vector<DrawnCommand>& drawn, const uint8_t* data, const PixelRect& region);
    void evictUnusedImages() noexcept;

    bool initVulkan(int w, int h);
    void uploadFontAtlas();
    // Re-copy the (grown) CPU atlas pages to the GPU, making textures for new pages.
    // Called when new glyphs were added mid-session (font_atlas_->isDirty()).
    void reuploadFontAtlas();
    // One page: its texture made the first time, then its pixels copied in.
    void uploadAtlasPage(uint32_t page);
    // Those made and still held by someone else; the rest freed (nothing's being drawn).
    std::vector<std::shared_ptr<SharedImage>> shared_;
    void freeSharedImages(bool all = false) noexcept;
    // Given over to our queue for the shared images `drawn` shows, or back from it.
    // (Does it show any?)
    bool handOverShared(const std::vector<DrawnCommand>& drawn, const uint8_t* data, bool ours);
    VkDescriptorSet getOrCreateImageDescriptor(uint64_t key, const uint8_t* pixels, uint32_t w, uint32_t h, uint32_t size);
    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) const;

    VkCommandBuffer command_buffer_{VK_NULL_HANDLE};
    VkFence render_fence_{VK_NULL_HANDLE};   // the last paint()'s is done
    // Frames are passed on while the GPU draws them (shared/gpu_order.h).
    bool in_order_{false};
};

} // namespace fbx::xkit
