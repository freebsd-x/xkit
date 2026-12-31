#include <cmath>
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include "xkit/engine.h"
#include "xkit/shared_image.h"
#include <unordered_map>
#include <algorithm>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include FT_MULTIPLE_MASTERS_H
#include "xkit/widget.h"
#include "xkit/render_node.h"
#include "xkit/theme.h"
#include "shared/gpu_order.h"
#include "shared/logger.h"
#include "xrender/image_decoder.h"
#include "xrender/font_manager.h"
#include "xrender/text_shaper.h"
#include <vulkan/vulkan.h>
#include <iostream>
#include <mutex>
#include <vector>
#include <fstream>
#include <cstring>
#include <cstdlib>
#include <string>
#include <climits>
#include <unistd.h>
#include <fcntl.h>
#if defined(__FreeBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

namespace fbx::xkit {

namespace {

// Directory containing the running executable, or "" if it can't be resolved.
std::string executable_dir() {
#if defined(__FreeBSD__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    char buf[PATH_MAX];
    size_t len = sizeof(buf);
    if (sysctl(mib, 4, buf, &len, nullptr, 0) == 0 && len > 0) {
        std::string p(buf);
        auto slash = p.find_last_of('/');
        if (slash != std::string::npos) return p.substr(0, slash);
    }
#elif defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::string p(buf);
        auto slash = p.find_last_of('/');
        if (slash != std::string::npos) return p.substr(0, slash);
    }
#endif
    return {};
}

// The folder of the library this code is in (libfbx-ui.so for an app
// linked against the installed SDK; the executable when linked in statically).
std::string library_dir() {
    Dl_info info{};
    if (::dladdr(reinterpret_cast<void*>(&library_dir), &info) == 0 || !info.dli_fname) return {};
    std::string p(info.dli_fname);
    auto slash = p.find_last_of('/');
    return slash == std::string::npos ? std::string{} : p.substr(0, slash);
}

// Locate the directory holding the compiled UI shaders (ui_*.spv). Resolution
// order: $FREEBSDX_SHADER_DIR, then next to the executable, then where an
// install puts them (<prefix>/share/freebsdx/freebsdx.p) as seen from the
// executable and from the SDK library (an app installed anywhere else, as a
// user's apps are, finds them through the library), then a couple of dev build
// layouts relative to the cwd.
std::string resolve_shader_dir() {
    auto has_shaders = [](const std::string& d) {
        return access((d + "/ui_solid.vert.spv").c_str(), R_OK) == 0;
    };
    if (const char* env = std::getenv("FREEBSDX_SHADER_DIR")) {
        if (env[0] && has_shaders(env)) return env;
    }
    std::vector<std::string> candidates;
    std::string exe = executable_dir();
    if (!exe.empty()) {
        candidates.push_back(exe + "/freebsdx.p");
        candidates.push_back(exe + "/../freebsdx.p");
        candidates.push_back(exe + "/../share/freebsdx/freebsdx.p");   // installed
    }
    if (const std::string lib = library_dir(); !lib.empty() && lib != exe)
        candidates.push_back(lib + "/../share/freebsdx/freebsdx.p");   // <prefix>/lib → <prefix>/share
    candidates.push_back("build-root/freebsdx.p");  // dev fallback
    candidates.push_back("build/freebsdx.p");       // dev fallback
    for (const auto& d : candidates)
        if (has_shaders(d)) return d;
    return {};
}

} // namespace

namespace {
// The engine painting this process's window.
VulkanEngine* g_engine = nullptr;

struct SharedOnGpu final : SharedImage {
    VkImage image{VK_NULL_HANDLE};
    VkDeviceMemory memory{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    VkDescriptorSet set{VK_NULL_HANDLE};
};
}  // namespace

std::shared_ptr<SharedImage> makeSharedImage(uint32_t width, uint32_t height) {
    return g_engine ? g_engine->makeSharedImage(width, height) : nullptr;
}
void waitForWindow() noexcept {
    if (g_engine) g_engine->waitForLastFrame();
}
void VulkanEngine::waitForLastFrame() noexcept {
    if (device_ && render_fence_) vkWaitForFences(device_, 1, &render_fence_, VK_TRUE, UINT64_MAX);
}

VulkanEngine::VulkanEngine() {}

VulkanEngine::~VulkanEngine() {
    if (g_engine == this) g_engine = nullptr;
    if (device_) {
        vkDeviceWaitIdle(device_);
        freeSharedImages(true);
        if (render_fence_) vkDestroyFence(device_, render_fence_, nullptr);
        for (RenderTarget& t : targets_) destroyTarget(t);
        if (command_buffer_) vkFreeCommandBuffers(device_, command_pool_, 1, &command_buffer_);
        if (command_pool_) vkDestroyCommandPool(device_, command_pool_, nullptr);
        if (render_pass_) vkDestroyRenderPass(device_, render_pass_, nullptr);
        if (render_pass_over_) vkDestroyRenderPass(device_, render_pass_over_, nullptr);
        
        if (solid_pipeline_) vkDestroyPipeline(device_, solid_pipeline_, nullptr);
        if (image_pipeline_) vkDestroyPipeline(device_, image_pipeline_, nullptr);
        if (text_pipeline_) vkDestroyPipeline(device_, text_pipeline_, nullptr);
        if (image_plain_pipeline_) vkDestroyPipeline(device_, image_plain_pipeline_, nullptr);
        if (solid_plain_pipeline_) vkDestroyPipeline(device_, solid_plain_pipeline_, nullptr);
        if (solid_opaque_pipeline_) vkDestroyPipeline(device_, solid_opaque_pipeline_, nullptr);
        if (glyphs_pipeline_) vkDestroyPipeline(device_, glyphs_pipeline_, nullptr);
        if (glyphs_pipeline_layout_) vkDestroyPipelineLayout(device_, glyphs_pipeline_layout_, nullptr);
        if (glyphs_buffer_) vkDestroyBuffer(device_, glyphs_buffer_, nullptr);
        if (glyphs_memory_) vkFreeMemory(device_, glyphs_memory_, nullptr);   // (unmaps it)
        if (solid_pipeline_layout_) vkDestroyPipelineLayout(device_, solid_pipeline_layout_, nullptr);
        if (image_pipeline_layout_) vkDestroyPipelineLayout(device_, image_pipeline_layout_, nullptr);
        if (text_pipeline_layout_) vkDestroyPipelineLayout(device_, text_pipeline_layout_, nullptr);
        
        for (auto& u : spare_) releaseImage(u);
        if (descriptor_pool_) vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
        if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
        if (image_set_layout_) vkDestroyDescriptorSetLayout(device_, image_set_layout_, nullptr);

        for (const AtlasPage& page : atlas_pages_) {
            if (page.view) vkDestroyImageView(device_, page.view, nullptr);
            if (page.memory) vkFreeMemory(device_, page.memory, nullptr);
            if (page.image) vkDestroyImage(device_, page.image, nullptr);
        }

        if (staging_buffer_) { vkDestroyBuffer(device_, staging_buffer_, nullptr); vkFreeMemory(device_, staging_memory_, nullptr); }
        for (auto& [key, u] : uploaded_) {
            if (u.view) vkDestroyImageView(device_, u.view, nullptr);
            if (u.image) vkDestroyImage(device_, u.image, nullptr);
            if (u.memory) vkFreeMemory(device_, u.memory, nullptr);
        }

        vkDestroyDevice(device_, nullptr);
    }
    if (instance_) vkDestroyInstance(instance_, nullptr);
}

uint32_t VulkanEngine::devicePixels(int logical, float scale) noexcept {
    return static_cast<uint32_t>(std::max(1L, std::lround(static_cast<double>(logical) * scale)));
}

static float saneScale(float s) noexcept { return std::isfinite(s) && s >= 0.5f && s <= 4.0f ? s : 1.0f; }

bool VulkanEngine::init(int w, int h, float scale) {
    prefs::g_display_scale = scale_ = saneScale(scale);
    window_w_ = devicePixels(w, scale_);
    window_h_ = devicePixels(h, scale_);
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "xapp", 1, "xkit", 1, VK_API_VERSION_1_3};
    const char* ext[] = { VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME };
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &ai, 0, nullptr, 2, ext};
    if (vkCreateInstance(&ici, nullptr, &instance_) != VK_SUCCESS) return false;

    uint32_t dc = 0; vkEnumeratePhysicalDevices(instance_, &dc, nullptr);
    std::vector<VkPhysicalDevice> devices(dc); vkEnumeratePhysicalDevices(instance_, &dc, devices.data());
    if (devices.empty()) return false;
    // The first GPU, as the compositor picks: one can't read the other's buffers.
    physical_device_ = devices[0];
    for (VkPhysicalDevice d : devices) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
        physical_device_ = d;
        break;
    }

    uint32_t qfc = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &qfc, nullptr);
    std::vector<VkQueueFamilyProperties> qf(qfc); vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &qfc, qf.data());
    int qfi = -1; for(int i=0; i<(int)qfc; ++i) if(qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qfi = i; break; }
    
    float qp = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, (uint32_t)qfi, 1, &qp};
    const char* dext[] = { VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME, "VK_KHR_external_memory_fd" };
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qci, 0, nullptr, 4, dext, nullptr};
    if (vkCreateDevice(physical_device_, &dci, nullptr, &device_) != VK_SUCCESS) return false;
    vkGetDeviceQueue(device_, qfi, 0, &queue_);
    queue_family_index_ = static_cast<uint32_t>(qfi);

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, (uint32_t)qfi};
    vkCreateCommandPool(device_, &cpci, nullptr, &command_pool_);
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    vkAllocateCommandBuffers(device_, &cbai, &command_buffer_);
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};
    vkCreateFence(device_, &fci, nullptr, &render_fence_);

    // Render pass is format-compatible with both framebuffers — create it once.
    VkAttachmentDescription ca{0, VK_FORMAT_B8G8R8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL};
    VkAttachmentReference cr{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, nullptr, 1, &cr, nullptr, nullptr, 0, nullptr};
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 1, &ca, 1, &sub, 0, nullptr};
    vkCreateRenderPass(device_, &rpi, nullptr, &render_pass_);
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    ca.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCreateRenderPass(device_, &rpi, nullptr, &render_pass_over_);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physical_device_, &props);
    software_ = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    in_order_ = !software_ && shared::gpuKeepsOrder();
    VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &ids};
    vkGetPhysicalDeviceProperties2(physical_device_, &props2);
    std::memcpy(device_uuid_, ids.deviceUUID, sizeof device_uuid_);
    std::memcpy(driver_uuid_, ids.driverUUID, sizeof driver_uuid_);
    if (std::getenv("FBX_FULL_REDRAW")) whole_frames_ = true;

    // Both double-buffered render targets: each an independent BGRA8 OPTIMAL image
    // backed by exported (dmabuf) memory the compositor imports once.
    for (RenderTarget& t : targets_)
        if (!createTarget(t, window_w_, window_h_)) return false;

    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &b};
    vkCreateDescriptorSetLayout(device_, &lci, nullptr, &image_set_layout_);
    // Freeable sets: image textures come and go (evictUnusedImages). A news page draws
    // hundreds at once (thumbnails, icons, boxes drawn on the CPU): with room for 256,
    // daum.net's frames ran out, uploaded what didn't fit, couldn't draw it, and did the
    // same again the next frame.
    constexpr uint32_t kImageSets = 4096;
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kImageSets};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr,
                                    VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, kImageSets, 1, &ps};
    vkCreateDescriptorPool(device_, &dpci, nullptr, &descriptor_pool_);
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, nullptr, 0, VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0, VK_FALSE, 0, VK_FALSE, VK_COMPARE_OP_NEVER, 0, 0, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_FALSE};
    vkCreateSampler(device_, &si, nullptr, &sampler_);

    auto createPL = [&](uint32_t s) { VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT, 0, s}; VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,0,0,1,&image_set_layout_,1,&pcr}; VkPipelineLayout pl; vkCreatePipelineLayout(device_,&pli,0,&pl); return pl; };
    solid_pipeline_layout_ = createPL(52); image_pipeline_layout_ = createPL(48); text_pipeline_layout_ = createPL(56);
    
    auto createP = [&](const char* v, const char* f, VkPipelineLayout l, VkPipeline* p, bool glyphs = false, bool plain = false) {
        std::ifstream fv(v, std::ios::ate|std::ios::binary); std::ifstream ff(f, std::ios::ate|std::ios::binary);
        if (!fv.is_open() || !ff.is_open()) return false;
        size_t sv = fv.tellg(); size_t sf = ff.tellg(); std::vector<char> bv(sv); std::vector<char> bf(sf); fv.seekg(0); ff.seekg(0); fv.read(bv.data(),sv); ff.read(bf.data(),sf);
        auto createM = [&](const std::vector<char>& b) { VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,0,0,b.size(),(const uint32_t*)b.data()}; VkShaderModule m; vkCreateShaderModule(device_,&ci,0,&m); return m; };
        VkShaderModule mv = createM(bv); VkShaderModule mf = createM(bf);
        VkPipelineShaderStageCreateInfo ss[] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,0,0,VK_SHADER_STAGE_VERTEX_BIT,mv,"main",0},{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,0,0,VK_SHADER_STAGE_FRAGMENT_BIT,mf,"main",0}};
        VkPipelineVertexInputStateCreateInfo vis{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,0,0,0,0,0,0};
        // (A glyph an instance: GlyphEntry's three vec4.)
        const VkVertexInputBindingDescription each{0, sizeof(GlyphEntry), VK_VERTEX_INPUT_RATE_INSTANCE};
        const VkVertexInputAttributeDescription fields[] = {{0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
                                                            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 32}};
        if (glyphs) { vis.vertexBindingDescriptionCount = 1; vis.pVertexBindingDescriptions = &each; vis.vertexAttributeDescriptionCount = 3; vis.pVertexAttributeDescriptions = fields; }
        VkPipelineInputAssemblyStateCreateInfo ias{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,0,0,VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,0};
        VkViewport vp{0,0,1920,1080,0,1}; VkRect2D sc{{0,0},{1920,1080}}; VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,0,0,1,&vp,1,&sc};
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,0,0,0,0,VK_POLYGON_MODE_FILL,VK_CULL_MODE_NONE,VK_FRONT_FACE_CLOCKWISE,0,0,0,0,1};
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,0,0,VK_SAMPLE_COUNT_1_BIT,0,0,0,0,0};
        // Alpha composites "over" too (ONE, ONE_MINUS_SRC_ALPHA). It used to
        // be ONE, ZERO — every draw *replaced* the surface's alpha with its
        // own, so a button shadow, an anti-aliased edge or a text quad left a
        // see-through hole in an opaque window, and the compositor (which
        // honours per-pixel alpha) showed the wallpaper through it.
        VkPipelineColorBlendAttachmentState ba{plain ? 0u : 1u,VK_BLEND_FACTOR_SRC_ALPHA,VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,VK_BLEND_OP_ADD,VK_BLEND_FACTOR_ONE,VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,VK_BLEND_OP_ADD,0xf};
        VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,0,0,0,VK_LOGIC_OP_COPY,1,&ba,{0,0,0,0}};
        VkDynamicState ds[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR }; VkPipelineDynamicStateCreateInfo dsi{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,0,0,2,ds};
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,0,0,2,ss,&vis,&ias,0,&vps,&rs,&ms,0,&bs,&dsi,l,render_pass_,0,0,0};
        vkCreateGraphicsPipelines(device_, 0, 1, &pi, 0, p); vkDestroyShaderModule(device_,mv,0); vkDestroyShaderModule(device_,mf,0); return true;
    };
    std::string shader_dir = resolve_shader_dir();
    if (shader_dir.empty()) {
        LOG_ERROR("Could not locate UI shaders (ui_*.spv). Set FREEBSDX_SHADER_DIR to the directory containing them.");
        return false;
    }
    auto shp = [&](const char* name) { return shader_dir + "/" + name; };
    if (!createP(shp("ui_solid.vert.spv").c_str(), shp("ui_solid.frag.spv").c_str(), solid_pipeline_layout_, &solid_pipeline_)) {
        LOG_ERROR("Failed to load ui_solid shaders from {}", shader_dir); return false;
    }
    if (!createP(shp("ui_image.vert.spv").c_str(), shp("ui_image.frag.spv").c_str(), image_pipeline_layout_, &image_pipeline_)) {
        LOG_ERROR("Failed to load ui_image shaders from {}", shader_dir); return false;
    }
    if (!createP(shp("ui_text.vert.spv").c_str(), shp("ui_text.frag.spv").c_str(), text_pipeline_layout_, &text_pipeline_)) {
        LOG_ERROR("Failed to load ui_text shaders from {}", shader_dir); return false;
    }
    // Runs of glyphs in one draw, where that's what costs: a CPU drawing.
    if (software_) {
        // And a picture with nothing see-through, without mixing (older shaders beside the
        // program: mixed, as before).
        if (!createP(shp("ui_image.vert.spv").c_str(), shp("ui_image_plain.frag.spv").c_str(), image_pipeline_layout_, &image_plain_pipeline_, false, true))
            image_plain_pipeline_ = VK_NULL_HANDLE;
        // And a rectangle with square corners and no shadow, without ui_solid's distances;
        // nothing see-through in its colour, without mixing either.
        if (!createP(shp("ui_solid.vert.spv").c_str(), shp("ui_solid_plain.frag.spv").c_str(), solid_pipeline_layout_, &solid_plain_pipeline_) ||
            !createP(shp("ui_solid.vert.spv").c_str(), shp("ui_solid_plain.frag.spv").c_str(), solid_pipeline_layout_, &solid_opaque_pipeline_, false, true))
            solid_plain_pipeline_ = solid_opaque_pipeline_ = VK_NULL_HANDLE;
        glyphs_pipeline_layout_ = createPL(8);
        const VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, sizeof(GlyphEntry) * kGlyphsAFrame,
                                     VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
        bool ok = createP(shp("ui_glyphs.vert.spv").c_str(), shp("ui_glyphs.frag.spv").c_str(), glyphs_pipeline_layout_, &glyphs_pipeline_, true) &&
                  glyphs_pipeline_ != VK_NULL_HANDLE && vkCreateBuffer(device_, &bci, nullptr, &glyphs_buffer_) == VK_SUCCESS;
        if (ok) {
            VkMemoryRequirements mr;
            vkGetBufferMemoryRequirements(device_, glyphs_buffer_, &mr);
            const VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size,
                findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
            void* map = nullptr;
            ok = vkAllocateMemory(device_, &mai, nullptr, &glyphs_memory_) == VK_SUCCESS &&
                 vkBindBufferMemory(device_, glyphs_buffer_, glyphs_memory_, 0) == VK_SUCCESS &&
                 vkMapMemory(device_, glyphs_memory_, 0, VK_WHOLE_SIZE, 0, &map) == VK_SUCCESS;
            glyphs_map_ = static_cast<GlyphEntry*>(map);
        }
        if (!ok) {   // a draw a glyph, as before
            if (glyphs_pipeline_) vkDestroyPipeline(device_, glyphs_pipeline_, nullptr);
            glyphs_pipeline_ = VK_NULL_HANDLE;
            glyphs_map_ = nullptr;
        }
    }

    // --- Font System ---
    xrender::FontManager::init();
    std::string font_path;
    auto font_path_res = xrender::FontManager::findFontPath("DejaVu Sans", false, false);
    if (font_path_res) {
        font_path = *font_path_res;
    } else {
        // Common FreeBSD fallback paths
        const char* fallbacks[] = {
            "/usr/local/share/fonts/TTF/DejaVuSans.ttf",
            "/usr/local/share/fonts/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
        };
        for (const char* p : fallbacks) {
            if (access(p, R_OK) == 0) { font_path = p; break; }
        }
    }
    font_atlas_ = xrender::GlyphCache::create(/*colour=*/true);
    if (font_atlas_) {
        text_shaper_ = std::make_unique<xrender::TextShaper>();
        uploadFontAtlas();
        xrender::FontManager::setTextProvider(font_atlas_.get(), text_shaper_.get());
        if (!font_path.empty())
            LOG_INFO("Font system ready: {}", font_path);
        else
            LOG_INFO("Font system ready.");
    } else {
        LOG_INFO("Font atlas generation failed — text will render as blocks.");
    }
    g_engine = this;

    return true;
}

bool VulkanEngine::createTarget(RenderTarget& t, uint32_t w, uint32_t h) noexcept {
    const auto get_fd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device_, "vkGetMemoryFdKHR"));
    if (!get_fd) return false;
    VkExternalMemoryImageCreateInfo ei{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ei, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_B8G8R8A8_UNORM, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED};
    if (vkCreateImage(device_, &ii, nullptr, &t.image) != VK_SUCCESS) return false;

    VkMemoryRequirements mr; vkGetImageMemoryRequirements(device_, t.image, &mr);
    VkExportMemoryAllocateInfo ex{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ex, mr.size, findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    if (vkAllocateMemory(device_, &mai, nullptr, &t.memory) != VK_SUCCESS) return false;
    if (vkBindImageMemory(device_, t.image, t.memory, 0) != VK_SUCCESS) return false;

    VkMemoryGetFdInfoKHR gi{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, t.memory, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    if (get_fd(device_, &gi, &t.fd) != VK_SUCCESS) return false;

    VkComponentMapping ident = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A};
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, t.image, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_B8G8R8A8_UNORM, ident, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(device_, &vi, nullptr, &t.view) != VK_SUCCESS) return false;

    VkFramebufferCreateInfo fbi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, render_pass_, 1, &t.view, w, h, 1};
    return vkCreateFramebuffer(device_, &fbi, nullptr, &t.framebuffer) == VK_SUCCESS;
}

// (Nothing of the GPU's may be drawing in it.)
void VulkanEngine::destroyTarget(RenderTarget& t) noexcept {
    if (t.framebuffer) vkDestroyFramebuffer(device_, t.framebuffer, nullptr);
    if (t.view) vkDestroyImageView(device_, t.view, nullptr);
    if (t.image) vkDestroyImage(device_, t.image, nullptr);
    if (t.memory) vkFreeMemory(device_, t.memory, nullptr);
    if (t.fd >= 0) ::close(t.fd);
    t = {};
}

bool VulkanEngine::resize(int lw, int lh, float scale) {
    if (lw <= 0 || lh <= 0) return false;
    scale = saneScale(scale);
    const uint32_t w = devicePixels(lw, scale), h = devicePixels(lh, scale);
    if (w == window_w_ && h == window_h_) {
        if (scale != scale_) { prefs::g_display_scale = scale_ = scale; have_last_frame_ = false; }   // (drawn again)
        return true;
    }
    RenderTarget fresh[kBufferCount];
    for (RenderTarget& t : fresh)
        if (!createTarget(t, w, h)) {
            for (RenderTarget& made : fresh) destroyTarget(made);
            return false;
        }
    vkQueueWaitIdle(queue_);
    for (int b = 0; b < kBufferCount; ++b) {
        destroyTarget(targets_[b]);   // (the compositor has its own hold on what it shows)
        targets_[b] = fresh[b];
    }
    window_w_ = w;
    window_h_ = h;
    prefs::g_display_scale = scale_ = scale;
    ++generation_;
    current_buffer_ = last_painted_buffer_ = 0;
    have_last_frame_ = false;
    return true;
}

// The face a text command asks for (family, weight, style), at the weight asked
// for to the nearest hundred: what a web page's layout measured with. (A face first
// wanted inside an app's Capsicum sandbox opens through the font directories
// XApplication::Run kept, so no weight has to be snapped to a preloaded one.) A face
// that can't be opened falls back to the default. Used both to warm the glyph atlas
// and to draw, so the lookups match.
// A face's own weight, from its OS/2 table (400 if it doesn't say).
static int faceWeight(const xrender::FontFace* f) noexcept {
    static std::unordered_map<uint32_t, int> known;
    if (!f || !f->ft_face_) return 400;
    if (const auto it = known.find(f->face_id_); it != known.end()) return it->second;
    int w = (f->ft_face_->style_flags & FT_STYLE_FLAG_BOLD) ? 700 : 400;
    if (const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(f->ft_face_, FT_SFNT_OS2)); os2 && os2->version != 0xFFFF && os2->usWeightClass > 0)
        w = os2->usWeightClass;
    // A variable font is as heavy as its weight axis was set (the font manager set it to
    // the weight asked for): its OS/2 class is the default instance's, often the lightest
    // (Source Sans 3's 200, Pretendard's 100), and bold drawn twice on a real bold came
    // out black (coursera.org's, hani.co.kr's headings).
    if (FT_HAS_MULTIPLE_MASTERS(f->ft_face_)) {
        FT_MM_Var* mm = nullptr;
        if (FT_Get_MM_Var(f->ft_face_, &mm) == 0 && mm) {
            std::vector<FT_Fixed> coords(mm->num_axis);
            if (FT_Get_Var_Design_Coordinates(f->ft_face_, mm->num_axis, coords.data()) == 0)
                for (FT_UInt i = 0; i < mm->num_axis; ++i)
                    if (mm->axis[i].tag == FT_MAKE_TAG('w', 'g', 'h', 't')) w = static_cast<int>(coords[i] >> 16);
            FT_Done_MM_Var(f->ft_lib_, mm);
        }
    }
    known[f->face_id_] = w;
    return w;
}

static xrender::FontFace* faceFor(const fbx::shared::TextData* td) noexcept {
    std::string family(td->font_family_, strnlen(td->font_family_, sizeof(td->font_family_)));
    const int w = td->font_weight_ ? td->font_weight_ : 400;
    const auto weight = static_cast<xrender::FontWeight>(std::clamp((w + 50) / 100 * 100, 100, 900));
    auto style = td->font_style_ ? xrender::FontStyle::Italic : xrender::FontStyle::Normal;
    if (auto* f = xrender::FontManager::getFace(family, weight, style)) return f;
    return xrender::FontManager::getFace();
}

// What an image's texture is kept by.
static uint64_t imageKey(const fbx::shared::ImageData& id) noexcept {
    return id.texture_id_ ? (uint64_t{1} << 63) | id.texture_id_ : reinterpret_cast<uintptr_t>(id.pixel_ptr_);
}

VulkanEngine::PixelRect VulkanEngine::PixelRect::united(const PixelRect& o) const noexcept {
    if (empty()) return o;
    if (o.empty()) return *this;
    return {std::min(x0, o.x0), std::min(y0, o.y0), std::max(x1, o.x1), std::max(y1, o.y1)};
}

VulkanEngine::PixelRect VulkanEngine::PixelRect::within(const PixelRect& o) const noexcept {
    const PixelRect r{std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)};
    return r.empty() ? PixelRect{} : r;
}

// Those that draw, each with its clip.
std::vector<VulkanEngine::DrawnCommand> VulkanEngine::listCommands(const xrender::DisplayList& dl) const {
    const PixelRect whole{0, 0, static_cast<int32_t>(window_w_), static_cast<int32_t>(window_h_)};
    PixelRect clip = whole;
    std::vector<DrawnCommand> out;
    out.reserve(dl.getCommands().size());
    for (const auto& cmd : dl.getCommands()) {
        if (cmd.type_ == fbx::shared::CommandType::SetScissor) {
            const auto* sd = reinterpret_cast<const fbx::shared::ScissorData*>(dl.getDataBuffer().data() + cmd.data_offset_);
            // To the pixel edges nearest its own, each (x and width cut to whole ones apart
            // came up to two short of its right edge), and within the window.
            const auto edge = [](float v, int32_t max) { return static_cast<int32_t>(std::lround(std::clamp(v, 0.0f, static_cast<float>(max)))); };
            clip = PixelRect{edge(sd->x_, whole.x1), edge(sd->y_, whole.y1), edge(sd->x_ + sd->width_, whole.x1), edge(sd->y_ + sd->height_, whole.y1)}.within(whole);
        } else if (cmd.type_ == fbx::shared::CommandType::ResetScissor) {
            clip = whole;
        } else {
            out.push_back({cmd.type_, cmd.data_offset_, cmd.data_size_, clip, {}});
        }
    }
    return out;
}

// (Its text's glyphs are in the atlas.)
VulkanEngine::PixelRect VulkanEngine::boundsOf(const DrawnCommand& c, const uint8_t* data) {
    const auto around = [&](float x0, float y0, float x1, float y1, int32_t soft = 1) {   // (`soft`: an edge's blur)
        const auto px = [](float v) { return std::isfinite(v) ? std::clamp(v, -1e6f, 1e6f) : 0.0f; };
        return PixelRect{static_cast<int32_t>(std::floor(px(std::min(x0, x1)))) - soft, static_cast<int32_t>(std::floor(px(std::min(y0, y1)))) - soft,
                         static_cast<int32_t>(std::ceil(px(std::max(x0, x1)))) + soft, static_cast<int32_t>(std::ceil(px(std::max(y0, y1)))) + soft}.within(c.clip);
    };
    if (c.type == fbx::shared::CommandType::DrawRect) {
        const auto* r = reinterpret_cast<const fbx::shared::RectData*>(data + c.offset);
        const float shadow = std::max(0.0f, r->shadow_blur_) * 1.5f;
        return around(r->x_ - shadow, r->y_ - shadow, r->x_ + r->width_ + shadow, r->y_ + r->height_ + shadow,
                      r->border_radius_ > 0 || shadow > 0 ? 1 : 0);
    }
    if (c.type == fbx::shared::CommandType::DrawImage) {
        const auto* id = reinterpret_cast<const fbx::shared::ImageData*>(data + c.offset);
        return around(id->x_, id->y_, id->x_ + id->width_, id->y_ + id->height_, 0);
    }
    if (c.type != fbx::shared::CommandType::DrawText) return {};
    const auto* td = reinterpret_cast<const fbx::shared::TextData*>(data + c.offset);
    const std::string text(reinterpret_cast<const char*>(td + 1), td->string_length_);
    if (!font_atlas_ || !text_shaper_ || !atlas_descriptor_set_)
        return around(td->x_, td->y_, td->x_ + xrender::FontManager::measureText(text, td->font_size_), td->y_ + td->font_size_);
    // As it's drawn (see paint()), a bold's second drawing included.
    const float scale = td->font_size_ / 48.0f, pen_y = td->y_ + td->font_size_ * 0.8f;
    const float bold_shift = std::clamp(td->font_size_ / 24.0f, 0.5f, 2.0f);
    float pen_x = td->x_, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool any = false;
    for (const auto& glyph : shapedRun(faceFor(td), text)) {
        const auto* m = font_atlas_->lookup(glyph.face_id_, glyph.glyph_index_);
        if (m && m->width_ != 0.0f) {
            const float gx = pen_x + (m->bearing_x_ + glyph.x_offset_) * scale, gy = pen_y - (m->bearing_y_ + glyph.y_offset_) * scale;
            const float rx = gx + m->width_ * scale + bold_shift, ry = gy + m->height_ * scale;
            x0 = any ? std::min(x0, gx) : gx;
            y0 = any ? std::min(y0, gy) : gy;
            x1 = any ? std::max(x1, rx) : rx;
            y1 = any ? std::max(y1, ry) : ry;
            any = true;
        }
        pen_x += glyph.x_advance_ * scale;
    }
    return any ? around(x0, y0, x1, y1) : PixelRect{};
}

void VulkanEngine::Areas::add(PixelRect r) {
    if (r.empty()) return;
    // One it overlaps, or that costs little more as one with it, joins it (and that may meet
    // others then); so does the one it grows least, when there are too many.
    for (size_t i = 0; i < rects.size();) {
        const PixelRect u = r.united(rects[i]);
        if (r.within(rects[i]).empty() && u.area() > r.area() + rects[i].area() + 4096) { ++i; continue; }
        r = u;
        rects.erase(rects.begin() + static_cast<std::ptrdiff_t>(i));
        i = 0;
    }
    if (rects.size() < kMost) { rects.push_back(r); return; }
    const auto grown = [&](const PixelRect& o) { return r.united(o).area() - o.area(); };
    const auto best = std::min_element(rects.begin(), rects.end(), [&](const PixelRect& a, const PixelRect& b) { return grown(a) < grown(b); });
    r = r.united(*best);
    rects.erase(best);
    add(r);
}

VulkanEngine::PixelRect VulkanEngine::Areas::around() const noexcept {
    PixelRect all;
    for (const PixelRect& r : rects) all = all.united(r);
    return all;
}

VulkanEngine::Areas VulkanEngine::findChanged(std::vector<DrawnCommand>& now, std::span<const uint8_t> data,
                                              std::span<const uint8_t> last_data) {
    const auto same = [&](const DrawnCommand& a, const DrawnCommand& b) {
        return a.type == b.type && a.size == b.size && a.clip == b.clip &&
               (a.size == 0 || std::memcmp(data.data() + a.offset, last_data.data() + b.offset, a.size) == 0);
    };
    const auto& was = last_drawn_;
    // The same at the start, and at the end. Between, one by one if there are as many.
    const size_t least = std::min(now.size(), was.size());
    size_t head = 0, tail = 0;
    while (head < least && same(now[head], was[head])) { now[head].bounds = was[head].bounds; ++head; }
    while (tail < least - head && same(now[now.size() - 1 - tail], was[was.size() - 1 - tail])) {
        now[now.size() - 1 - tail].bounds = was[was.size() - 1 - tail].bounds;
        ++tail;
    }
    const size_t now_end = now.size() - tail, was_end = was.size() - tail;
    const bool paired = now_end == was_end;
    Areas changed;
    for (size_t i = head; i < now_end; ++i) {
        if (paired && same(now[i], was[i])) { now[i].bounds = was[i].bounds; continue; }
        now[i].bounds = boundsOf(now[i], data.data());
        changed.add(now[i].bounds);
        if (paired) changed.add(was[i].bounds);
    }
    if (!paired)
        for (size_t i = head; i < was_end; ++i) changed.add(was[i].bounds);
    return changed;
}

std::vector<VulkanEngine::PixelRect> VulkanEngine::apart(const std::vector<PixelRect>& rects) {
    std::vector<int32_t> ys;
    for (const PixelRect& r : rects)
        if (!r.empty()) { ys.push_back(r.y0); ys.push_back(r.y1); }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    std::vector<PixelRect> out;
    size_t above = 0;   // where the band above's begin in `out`
    std::vector<std::pair<int32_t, int32_t>> spans;
    for (size_t k = 0; k + 1 < ys.size(); ++k) {
        const int32_t ya = ys[k], yb = ys[k + 1];
        spans.clear();
        for (const PixelRect& r : rects)
            if (!r.empty() && r.y0 <= ya && r.y1 >= yb) spans.emplace_back(r.x0, r.x1);
        std::sort(spans.begin(), spans.end());
        size_t n = 0;
        for (const auto& sp : spans) {
            if (n && sp.first <= spans[n - 1].second) spans[n - 1].second = std::max(spans[n - 1].second, sp.second);
            else spans[n++] = sp;
        }
        spans.resize(n);
        // As the band above, and under it: that one, longer.
        bool same = n != 0 && out.size() - above == n;
        for (size_t i = 0; same && i < n; ++i)
            same = out[above + i].x0 == spans[i].first && out[above + i].x1 == spans[i].second && out[above + i].y1 == ya;
        if (same) {
            for (size_t i = 0; i < n; ++i) out[above + i].y1 = yb;
            continue;
        }
        above = out.size();
        for (const auto& sp : spans) out.push_back({sp.first, ya, sp.second, yb});
    }
    return out;
}

bool VulkanEngine::findScrolled(const std::vector<DrawnCommand>& now, std::span<const uint8_t> data,
                                const std::vector<DrawnCommand>& was, std::span<const uint8_t> last_data, Scrolled& out) const {
    using fbx::shared::CommandType;
    // (x and y come first in a rectangle's, a text's and a picture's data.)
    const auto placed = [](const DrawnCommand& c) {
        return (c.type == CommandType::DrawRect || c.type == CommandType::DrawText || c.type == CommandType::DrawImage) && c.size >= 2 * sizeof(float);
    };
    const auto yOf = [](const DrawnCommand& c, const uint8_t* d) { float y; std::memcpy(&y, d + c.offset + sizeof(float), sizeof y); return y; };
    // What a command is but for its y.
    const auto key = [&](const DrawnCommand& c, const uint8_t* d) {
        std::string k(reinterpret_cast<const char*>(&c.clip), sizeof c.clip);
        k.push_back(static_cast<char>(c.type));
        k.append(reinterpret_cast<const char*>(d + c.offset), c.size);
        if (placed(c)) std::memset(k.data() + sizeof c.clip + 1 + sizeof(float), 0, sizeof(float));
        return k;
    };
    std::unordered_map<std::string, std::vector<uint32_t>> old_at;
    for (uint32_t j = 0; j < was.size(); ++j) old_at[key(was[j], last_data.data())].push_back(j);
    std::vector<std::string> keys(now.size());
    for (size_t i = 0; i < now.size(); ++i) keys[i] = key(now[i], data.data());

    // By how much, and where: what most lines of text say.
    struct Vote { PixelRect clip; int32_t dy; int n; };
    std::vector<Vote> votes;
    for (size_t i = 0; i < now.size(); ++i) {
        if (now[i].type != CommandType::DrawText || !placed(now[i])) continue;
        const auto it = old_at.find(keys[i]);
        if (it == old_at.end() || it->second.size() > 4) continue;
        for (const uint32_t j : it->second) {
            const float d = yOf(now[i], data.data()) - yOf(was[j], last_data.data());
            const float whole = std::round(d);
            if (whole == 0.0f || std::abs(d - whole) > 0.01f || std::abs(whole) > 1e5f) continue;   // (half a pixel isn't a copy)
            const auto v = std::find_if(votes.begin(), votes.end(), [&](const Vote& o) { return o.dy == static_cast<int32_t>(whole) && o.clip == now[i].clip; });
            if (v != votes.end()) ++v->n;
            else if (votes.size() < 64) votes.push_back({now[i].clip, static_cast<int32_t>(whole), 1});
        }
    }
    const auto best = std::max_element(votes.begin(), votes.end(), [](const Vote& a, const Vote& b) { return a.n < b.n; });
    if (best == votes.end() || best->n < 3) return false;
    const PixelRect area = best->clip;
    const int32_t dy = best->dy;
    // (By any number of rows: nothing drawn depends on which row of a 2x2 block of fragments
    // it falls in. The text shaders' edge did once, and only even moves were the same.)
    if (area.empty() || std::abs(dy) >= area.y1 - area.y0) return false;

    // Each command: moved by that much, where it was, or new.
    enum How : uint8_t { kNew, kStays, kMoved };
    std::vector<uint8_t> how(now.size(), kNew), taken(was.size(), 0);
    std::vector<uint32_t> from(now.size(), 0);
    int64_t last = -1;
    for (size_t i = 0; i < now.size(); ++i) {
        const auto it = old_at.find(keys[i]);
        if (it == old_at.end()) continue;
        const float y = placed(now[i]) ? yOf(now[i], data.data()) : 0.0f;
        const auto find = [&](float moved_by) -> int64_t {
            for (const uint32_t j : it->second) {
                const float was_y = placed(was[j]) ? yOf(was[j], last_data.data()) : 0.0f;
                if (!taken[j] && std::abs(was_y + moved_by - y) < 0.01f) return j;
            }
            return -1;
        };
        int64_t j = now[i].clip == area && placed(now[i]) ? find(static_cast<float>(dy)) : -1;
        if (j >= 0) how[i] = kMoved;
        else if ((j = find(0.0f)) >= 0) how[i] = kStays;
        else continue;
        if (j < last) return false;   // in another order: what's over what may differ
        last = j;
        taken[static_cast<size_t>(j)] = 1;
        from[i] = static_cast<uint32_t>(j);
    }

    out.area = area;
    out.dy = dy;
    std::vector<PixelRect> redo;
    const auto add = [&](const PixelRect& r) { if (!r.empty()) redo.push_back(r); };
    // Where the copy puts what was at `r`.
    const auto copied = [&](const PixelRect& r) {
        const PixelRect in = r.within(area);
        return in.empty() ? in : PixelRect{in.x0, in.y0 + dy, in.x1, in.y1 + dy}.within(area);
    };
    // The strip with nothing to copy from.
    add(dy < 0 ? PixelRect{area.x0, area.y1 + dy, area.x1, area.y1} : PixelRect{area.x0, area.y0, area.x1, area.y0 + dy});
    for (size_t i = 0; i < now.size(); ++i) {
        const DrawnCommand& c = now[i];
        if (how[i] == kNew) { add(c.bounds); continue; }
        const PixelRect& before = was[from[i]].bounds;
        // One colour all over the part (a page's background): the same pixels wherever they go.
        const auto allOver = [&](const DrawnCommand& o, const uint8_t* d) {
            if (o.type != CommandType::DrawRect) return false;
            const auto* r = reinterpret_cast<const fbx::shared::RectData*>(d + o.offset);
            return r->border_radius_ <= 0 && r->shadow_blur_ <= 0 && o.clip.within(area) == area && r->x_ <= static_cast<float>(area.x0) &&
                   r->y_ <= static_cast<float>(area.y0) && r->x_ + r->width_ >= static_cast<float>(area.x1) && r->y_ + r->height_ >= static_cast<float>(area.y1);
        };
        if (allOver(c, data.data()) && allOver(was[from[i]], last_data.data())) continue;
        if (how[i] == kMoved) {
            if (before.y0 <= area.y0 || before.y1 >= area.y1) add(c.bounds);   // it was cut off at the edge
            continue;
        }
        if (c.bounds.within(area).empty()) continue;
        // It stays (a scroll bar): where it is, and where the copy took it.
        add(c.bounds.within(area));
        add(copied(before));
    }
    for (size_t j = 0; j < was.size(); ++j) {
        if (taken[j]) continue;
        add(copied(was[j].bounds));
        if (was[j].clip != area) add(was[j].bounds);
    }
    out.redo = apart(redo);
    // Worth it when most of it is copied.
    int64_t drawn_px = 0;
    for (const PixelRect& r : out.redo) drawn_px += static_cast<int64_t>(r.x1 - r.x0) * (r.y1 - r.y0);
    return out.redo.size() <= 32 && drawn_px * 2 < static_cast<int64_t>(area.x1 - area.x0) * (area.y1 - area.y0);
}

std::vector<bool> VulkanEngine::findHidden(const std::vector<DrawnCommand>& drawn, const uint8_t* data, const PixelRect& region) {
    // Only under something big: a page's background, a picture that fills the window.
    constexpr int64_t kBig = 64 * 1024;
    std::vector<bool> hidden(drawn.size());
    PixelRect cover;
    int64_t cover_area = 0;
    const auto area = [](const PixelRect& r) { return static_cast<int64_t>(r.x1 - r.x0) * (r.y1 - r.y0); };
    for (size_t i = drawn.size(); i-- > 0;) {
        const DrawnCommand& c = drawn[i];
        const PixelRect shows = c.bounds.within(region);
        if (cover_area && !shows.empty() && shows.within(cover) == shows) {
            hidden[i] = true;
            continue;
        }
        // The pixels it fills entirely.
        const auto fills = [&](float x, float y, float w, float h) {
            if (!(w > 0 && h > 0 && std::abs(x) < 1e6f && std::abs(y) < 1e6f && w < 1e6f && h < 1e6f)) return PixelRect{};
            return PixelRect{static_cast<int32_t>(std::ceil(x)), static_cast<int32_t>(std::ceil(y)),
                             static_cast<int32_t>(std::floor(x + w)), static_cast<int32_t>(std::floor(y + h))}.within(c.clip);
        };
        PixelRect filled;   // (of what's being drawn: a frame's change)
        if (c.type == fbx::shared::CommandType::DrawRect) {
            const auto* r = reinterpret_cast<const fbx::shared::RectData*>(data + c.offset);
            if (r->a_ >= 1.0f && r->border_radius_ <= 0 && r->shadow_blur_ <= 0) filled = fills(r->x_, r->y_, r->width_, r->height_);
        } else if (c.type == fbx::shared::CommandType::DrawImage) {
            const auto* id = reinterpret_cast<const fbx::shared::ImageData*>(data + c.offset);
            if (id->pixel_ptr_ && id->opacity_ >= 1.0f) filled = fills(id->x_, id->y_, id->width_, id->height_);
            if (area(filled) < kBig) continue;
            // (Its texture made now, to know.)
            const uint64_t key = imageKey(*id);
            (void)getOrCreateImageDescriptor(key, id->pixel_ptr_, id->pixel_width_, id->pixel_height_, id->pixel_width_ * id->pixel_height_ * 4);
            const auto it = uploaded_.find(key);
            if (it == uploaded_.end() || !it->second.opaque) continue;
        }
        if (const int64_t a = area(filled); a >= kBig && a > cover_area) {
            cover = filled;
            cover_area = a;
        }
    }
    return hidden;
}

// XKIT_FRAME_DIFF=1: what in a frame differs from the one before (an app at rest
// should send none). The first few commands that differ, with what they draw.
template <class Cmds, class Data>
static void logFrameDiff(const std::vector<uint8_t>& old_cmd_bytes, const std::vector<uint8_t>& old_data,
                         const Cmds& cmds, const Data& data) {
    static const bool on = [] { const char* e = std::getenv("XKIT_FRAME_DIFF"); return e && *e == '1'; }();
    if (!on) return;
    using fbx::shared::CommandType;
    using fbx::shared::DrawCommand;
    const auto* old_cmds = reinterpret_cast<const DrawCommand*>(old_cmd_bytes.data());
    const size_t old_n = old_cmd_bytes.size() / sizeof(DrawCommand), n = cmds.size();
    auto bytes = [](const DrawCommand& c, const uint8_t* d, size_t size) {
        return std::string(reinterpret_cast<const char*>(d) + std::min<size_t>(c.data_offset_, size),
                           std::min<size_t>(c.data_size_, size - std::min<size_t>(c.data_offset_, size)));
    };
    auto say = [](const char* when, const DrawCommand& c, const std::string& b) {
        if (c.type_ == CommandType::DrawText && b.size() >= sizeof(fbx::shared::TextData)) {
            const auto* t = reinterpret_cast<const fbx::shared::TextData*>(b.data());
            std::fprintf(stderr, "[frame-diff]   %s text at %.0f,%.0f \"%.*s\"\n", when, t->x_, t->y_,
                         static_cast<int>(std::min<size_t>(t->string_length_, b.size() - sizeof(*t))),
                         b.data() + sizeof(*t));
        } else if (c.type_ == CommandType::DrawRect && b.size() >= sizeof(fbx::shared::RectData)) {
            const auto* r = reinterpret_cast<const fbx::shared::RectData*>(b.data());
            std::fprintf(stderr, "[frame-diff]   %s rect %.0f,%.0f %.0fx%.0f rgba %.2f %.2f %.2f %.2f\n", when,
                         r->x_, r->y_, r->width_, r->height_, r->r_, r->g_, r->b_, r->a_);
        } else if (c.type_ == CommandType::DrawImage && b.size() >= sizeof(fbx::shared::ImageData)) {
            const auto* im = reinterpret_cast<const fbx::shared::ImageData*>(b.data());
            std::fprintf(stderr, "[frame-diff]   %s image %.0f,%.0f %.0fx%.0f id %u pixels %p %ux%u\n", when,
                         im->x_, im->y_, im->width_, im->height_, im->texture_id_,
                         static_cast<const void*>(im->pixel_ptr_), im->pixel_width_, im->pixel_height_);
        } else {
            std::fprintf(stderr, "[frame-diff]   %s command type %u, %u bytes\n", when,
                         static_cast<unsigned>(c.type_), c.data_size_);
        }
    };
    std::fprintf(stderr, "[frame-diff] %zu commands, %zu before\n", n, old_n);
    int shown = 0;
    for (size_t i = 0; i < std::max(n, old_n) && shown < 4; ++i) {
        const std::string now = i < n ? bytes(cmds[i], data.data(), data.size()) : std::string();
        const std::string was = i < old_n ? bytes(old_cmds[i], old_data.data(), old_data.size()) : std::string();
        if (i < n && i < old_n && cmds[i].type_ == old_cmds[i].type_ && now == was) continue;
        std::fprintf(stderr, "[frame-diff]  command %zu:\n", i);
        if (i < old_n) say("was", old_cmds[i], was);
        if (i < n) say("now", cmds[i], now);
        ++shown;
    }
}

RenderResult VulkanEngine::paint(std::shared_ptr<RenderNode> root) {
    uint32_t w = window_w_, h = window_h_;
    // Draw into the buffer the compositor is NOT currently sampling.
    const int buf_idx = current_buffer_;
    // What is behind this window's own painting, for readable unstyled text:
    // the clear colour below, or for the transparent shell the (blue) desktop
    // wallpaper. Matches the layout audit's contrast check.
    // Light theme: adapt apps' hard-coded dark colours (render_node.h, adapt::).
    adapt::active() = !ThemeManager::getInstance().isDarkMode();
    RenderNode::paintBackdrop() = transparent_clear_ ? Color{0.06f, 0.16f, 0.38f, 1.0f}
                                                     : ThemeManager::getInstance().windowBackground();
    fbx::xrender::DisplayList dl; root->paint(dl, {0,0});
    dl.scaleGeometry(scale_);   // laid out in logical pixels, drawn in the buffer's

    // The same drawing as the frame before, at the same size: that frame stands. No GPU
    // work and no new buffer for the compositor (an app at rest used to render and send
    // every frame anyway). Any difference at all draws as before.
    std::vector<uint8_t> old_data;
    bool comparable = false;   // to the frame before
    {
        const auto cmds = dl.getCommands();
        const auto data = dl.getDataBuffer();
        const size_t cmd_bytes = cmds.size() * sizeof(cmds[0]);
        const bool same = have_last_frame_ && w == last_frame_w_ && h == last_frame_h_ && cmd_bytes == last_frame_cmds_.size() &&
                          data.size() == last_frame_data_.size() &&
                          std::memcmp(cmds.data(), last_frame_cmds_.data(), cmd_bytes) == 0 &&
                          std::memcmp(data.data(), last_frame_data_.data(), data.size()) == 0;
        if (same) return RenderResult(-1);
        if (have_last_frame_) logFrameDiff(last_frame_cmds_, last_frame_data_, cmds, data);
        comparable = have_last_frame_ && w == last_frame_w_ && h == last_frame_h_;
        old_data = std::move(last_frame_data_);
        last_frame_cmds_.assign(reinterpret_cast<const uint8_t*>(cmds.data()), reinterpret_cast<const uint8_t*>(cmds.data()) + cmd_bytes);
        last_frame_data_.assign(data.begin(), data.end());
        last_frame_w_ = w;
        last_frame_h_ = h;
        have_last_frame_ = true;
    }
    if (before_drawing_) before_drawing_((generation_ << 1) | static_cast<uint32_t>(buf_idx));
    vkWaitForFences(device_, 1, &render_fence_, VK_TRUE, UINT64_MAX);
    freeSharedImages();
    evictUnusedImages();   // the last frame's GPU work is done: safe to free what it didn't use

    // Ensure every glyph this frame's text needs is present in the atlas, then
    // re-upload the atlas texture if it grew. The atlas is sampled inside the
    // render pass below, so this must happen first. Without it the atlas stays
    // as uploaded at init (empty) and all glyph lookups miss — text renders
    // invisibly. The atlas stabilises after the first few frames (static UI
    // text), so re-uploads stop once every glyph has been seen once.
    if (font_atlas_ && text_shaper_) {
        // The new runs, a face's together (a space between, so nothing's shaped across
        // two): the glyphs a frame of new text needs are then made in one go, their
        // distance fields side by side (a page of Korean is hundreds at once).
        std::vector<std::pair<xrender::FontFace*, std::string>> fresh;
        std::vector<std::pair<xrender::FontFace*, std::string>> runs;   // each new run, as it'll be drawn
        for (const auto& cmd : dl.getCommands()) {
            if (cmd.type_ != fbx::shared::CommandType::DrawText) continue;
            const auto* td = reinterpret_cast<const fbx::shared::TextData*>(
                dl.getDataBuffer().data() + cmd.data_offset_);
            const char* str = reinterpret_cast<const char*>(td + 1);
            const std::string text(str, td->string_length_);
            // Shaped before: its glyphs went into the atlas then (which keeps them).
            xrender::FontFace* face = faceFor(td);
            if (shapedRunCached(face, text)) continue;
            runs.emplace_back(face, text);
            auto it = std::find_if(fresh.begin(), fresh.end(), [&](const auto& f) { return f.first == face; });
            if (it == fresh.end()) it = fresh.insert(fresh.end(), {face, std::string{}});
            it->second += text;
            it->second += ' ';
        }
        for (const auto& [face, text] : fresh) xrender::FontManager::ensureGlyphs(text, face, *font_atlas_);
        // Shaped together, neighbours can change a glyph: Inter's colon between digits is
        // its raised one even with spaces between, so a letter-spaced "15:37", drawn a
        // letter at a time, wanted the plain colon nothing had made (ted.com's durations
        // lost their colons). The glyphs each run is drawn with, too.
        {
            std::vector<std::pair<uint32_t, std::vector<uint32_t>>> missing;
            for (const auto& [face, text] : runs) {
                if (!face) continue;
                for (const auto& g : shapedRun(face, text)) {
                    if (g.glyph_index_ == 0 || font_atlas_->lookup(g.face_id_, g.glyph_index_)) continue;
                    auto it = std::find_if(missing.begin(), missing.end(), [&](const auto& m) { return m.first == g.face_id_; });
                    if (it == missing.end()) it = missing.insert(missing.end(), {g.face_id_, {}});
                    if (std::find(it->second.begin(), it->second.end(), g.glyph_index_) == it->second.end()) it->second.push_back(g.glyph_index_);
                }
            }
            auto* emoji = xrender::FontManager::getEmojiFace();
            for (const auto& [face_id, ids] : missing) {
                FT_Face ft = nullptr;
                for (const auto& [face, text] : runs)
                    if (face && face->face_id_ == face_id) { ft = face->ft_face_; break; }
                if (!ft && emoji && emoji->face_id_ == face_id) ft = emoji->ft_face_;
                if (!ft)                                         // the icons' (a colour icon's layers)
                    if (xrender::FontFace* f = xrender::FontManager::faceForId(face_id, nullptr)) ft = f->ft_face_;
                if (ft) font_atlas_->addGlyphs(ft, face_id, ids);
            }
        }
        if (font_atlas_->isDirty()) {
            reuploadFontAtlas();
            font_atlas_->clearDirty();
        }
    }

    VkClearValue cv;
    if (transparent_clear_) {
        // Desktop shell: transparent so app windows show through the empty desktop.
        cv.color.float32[0] = 0.0f; cv.color.float32[1] = 0.0f; cv.color.float32[2] = 0.0f; cv.color.float32[3] = 0.0f;
    } else {
        const Color bg = ThemeManager::getInstance().windowBackground();
        cv.color.float32[0] = bg.r; cv.color.float32[1] = bg.g; cv.color.float32[2] = bg.b; cv.color.float32[3] = 1.0f;
    }

    // What differs from the last frame; and what of this buffer to draw, which hasn't
    // that frame's changes either.
    const PixelRect whole{0, 0, static_cast<int32_t>(w), static_cast<int32_t>(h)};
    std::vector<DrawnCommand> drawn = listCommands(dl);
    PixelRect changed = whole, region = whole;
    Areas redo;         // the parts of `region` to draw, if not all of it
    Areas differs;      // and of `changed`
    PixelRect behind;   // what this buffer lacks of the last frame
    Scrolled scrolled;
    bool scrolling = false;
    const bool partly = software_ && !whole_frames_;
    if (partly) {
        differs = findChanged(drawn, dl.getDataBuffer(), old_data);
        const bool anew = !comparable || std::memcmp(last_clear_, cv.color.float32, sizeof last_clear_) != 0;
        if (anew) differs.rects.assign(1, whole);
        changed = differs.around();
        std::memcpy(last_clear_, cv.color.float32, sizeof last_clear_);
        // Scrolled: the last frame's buffer has most of this one, some lines higher or lower.
        behind = stale_[buf_idx].around().within(whole);
        const int last = last_painted_buffer_;
        scrolling = !anew && last != buf_idx && !targets_[buf_idx].all_stale && !targets_[last].all_stale && stale_[last].empty() &&
                    static_cast<int64_t>(changed.x1 - changed.x0) * (changed.y1 - changed.y0) >= kWorthMoving &&
                    findScrolled(drawn, dl.getDataBuffer(), last_drawn_, old_data, scrolled) && scrolled.area.within(whole) == scrolled.area;
        for (Areas& s : stale_)
            for (const PixelRect& r : differs.rects) s.add(r);
        if (!targets_[buf_idx].all_stale) {
            for (const PixelRect& r : stale_[buf_idx].rects) redo.add(r.within(whole));
            region = redo.around();
        }
        if (scrolling) {
            region = {};
            for (PixelRect& r : scrolled.redo) { r = r.within(whole); region = region.united(r); }
            scrolling = !region.empty();
            if (!scrolling) region = redo.around();
        }
        // What's kept from the last frames is in use as much as what's drawn.
        for (const DrawnCommand& c : drawn) {
            if (c.type != fbx::shared::CommandType::DrawImage) continue;
            const auto* id = reinterpret_cast<const fbx::shared::ImageData*>(dl.getDataBuffer().data() + c.offset);
            if (auto it = uploaded_.find(imageKey(*id)); it != uploaded_.end()) it->second.last_frame = frame_no_;
        }
    }
    last_drawn_ = drawn;
    if (changed.empty()) return RenderResult(-1);   // nothing that shows
    const VkRect2D region_rect{{region.x0, region.y0}, {static_cast<uint32_t>(region.x1 - region.x0), static_cast<uint32_t>(region.y1 - region.y0)}};

    const std::vector<bool> hidden = partly ? findHidden(drawn, dl.getDataBuffer().data(), region) : std::vector<bool>();

    // The first frame (tests wait for it: "it has drawn"), then (FBX_LOG_FRAMES=1)
    // every 60th: frame by frame, these were most of the log.
    static const bool every_frame_logged = [] { const char* e = std::getenv("FBX_LOG_FRAMES"); return e && *e == '1'; }();
    static int client_loop_count = 0;
    if (client_loop_count == 0 || (every_frame_logged && client_loop_count % 60 == 0))
        std::cout << "[xkit] Painting frame with " << dl.getCommands().size() << " commands.\n" << std::flush;
    ++client_loop_count;
    vkResetCommandBuffer(command_buffer_, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,0,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,0}; 
    vkBeginCommandBuffer(command_buffer_, &bi);
    
    handOverShared(drawn, dl.getDataBuffer().data(), true);
    const std::vector<PixelRect> parts = scrolling ? scrolled.redo : redo.empty() ? std::vector<PixelRect>{region} : redo.rects;
    if (scrolling) {
        ++moved_frames_;
        // This buffer as the last frame was, then the scrolled part where it is now.
        const VkImage last_image = targets_[last_painted_buffer_].image, image = targets_[buf_idx].image;
        const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        const auto copy = [&](const PixelRect& to, int32_t moved_by) {
            if (to.empty()) return;
            const VkImageCopy c{layer, {to.x0, to.y0 - moved_by, 0}, layer, {to.x0, to.y0, 0},
                                {static_cast<uint32_t>(to.x1 - to.x0), static_cast<uint32_t>(to.y1 - to.y0), 1}};
            vkCmdCopyImage(command_buffer_, last_image, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        };
        const PixelRect& a = scrolled.area;
        copy(behind, 0);
        copy({a.x0, std::max(a.y0, a.y0 + scrolled.dy), a.x1, std::min(a.y1, a.y1 + scrolled.dy)}, scrolled.dy);
        const VkImageMemoryBarrier copied{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                                          VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &copied);
    }
    const bool over = region != whole || parts.size() > 1;   // (parts in two corners: all of it around them)
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,0,over ? render_pass_over_ : render_pass_,targets_[buf_idx].framebuffer,region_rect,1,&cv};
    vkCmdBeginRenderPass(command_buffer_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, (float)w, (float)h, 0, 1}; vkCmdSetViewport(command_buffer_, 0, 1, &vp);
    vkCmdSetScissor(command_buffer_, 0, 1, &region_rect);
    if (over) {
        const VkClearAttachment clear{VK_IMAGE_ASPECT_COLOR_BIT, 0, cv};
        std::vector<VkClearRect> where;
        for (const PixelRect& p : parts)
            where.push_back({{{p.x0, p.y0}, {static_cast<uint32_t>(p.x1 - p.x0), static_cast<uint32_t>(p.y1 - p.y0)}}, 0, 1});
        vkCmdClearAttachments(command_buffer_, 1, &clear, static_cast<uint32_t>(where.size()), where.data());
    }
    PixelRect scissor = region;
    glyphs_used_ = 0;
    
    for (const PixelRect& part : parts) {
    region = part;
    if (scissor != region) {
        scissor = region;
        const VkRect2D sr{{scissor.x0, scissor.y0}, {static_cast<uint32_t>(scissor.x1 - scissor.x0), static_cast<uint32_t>(scissor.y1 - scissor.y0)}};
        vkCmdSetScissor(command_buffer_, 0, 1, &sr);
    }
    for (size_t at = 0; at < drawn.size(); ++at) {
        const DrawnCommand& cmd = drawn[at];
        if (partly && hidden[at]) continue;
        if (partly && cmd.bounds.within(region).empty()) continue;
        const PixelRect clip = cmd.clip.within(region);
        if (clip.empty()) continue;
        if (clip != scissor) {
            scissor = clip;
            const VkRect2D sc{{clip.x0, clip.y0}, {static_cast<uint32_t>(clip.x1 - clip.x0), static_cast<uint32_t>(clip.y1 - clip.y0)}};
            vkCmdSetScissor(command_buffer_, 0, 1, &sc);
        }
        if (cmd.type == fbx::shared::CommandType::DrawRect) {
            const auto* r = reinterpret_cast<const fbx::shared::RectData*>(dl.getDataBuffer().data() + cmd.offset);
            const bool square = solid_plain_pipeline_ && solid_opaque_pipeline_ && plain_pictures_ && r->border_radius_ <= 0.0f && r->shadow_blur_ <= 0.0f;
            vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              !square ? solid_pipeline_ : r->a_ >= 1.0f ? solid_opaque_pipeline_ : solid_plain_pipeline_);
            // Layout (52 bytes / 13 floats, std430):
            //   pos(2) size(2) screen_size(2) border_radius(1) shadow_blur(1) color(4) shadow_alpha(1)
            float pc[13] = {
                r->x_, r->y_, r->width_, r->height_,
                (float)w, (float)h,
                r->border_radius_, r->shadow_blur_,
                r->r_, r->g_, r->b_, r->a_,
                r->shadow_alpha_
            };
            vkCmdPushConstants(command_buffer_, solid_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 52, pc);
            vkCmdDraw(command_buffer_, 4, 1, 0, 0);
        } else if (cmd.type == fbx::shared::CommandType::DrawImage) {
            const auto* id = reinterpret_cast<const fbx::shared::ImageData*>(dl.getDataBuffer().data() + cmd.offset);
            const SharedOnGpu* shared = nullptr;
            if (!id->pixel_ptr_)
                for (const auto& s : shared_)
                    if (s->id && s->id == id->texture_id_) shared = static_cast<const SharedOnGpu*>(s.get());
            if (id->pixel_ptr_ || shared) {
                VkDescriptorSet set = shared ? shared->set
                                             : getOrCreateImageDescriptor(imageKey(*id), id->pixel_ptr_, id->pixel_width_, id->pixel_height_, id->pixel_width_ * id->pixel_height_ * 4);
                if (!set) continue;
                // Nothing see-through in it or asked of it: its colours as they are.
                bool as_it_is = false;
                if (image_plain_pipeline_ && plain_pictures_ && !shared && id->opacity_ >= 1.0f)
                    if (const auto it = uploaded_.find(imageKey(*id)); it != uploaded_.end()) as_it_is = it->second.opaque;
                vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, as_it_is ? image_plain_pipeline_ : image_pipeline_);
                vkCmdBindDescriptorSets(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, image_pipeline_layout_, 0, 1, &set, 0, nullptr);
                // Push constants must match ui_image.vert's std430 layout exactly:
                //   pos(2) size(2) screen_size(2) uv0(2) uv1(2) — two vec2 UV pairs,
                //   NOT a vec4 (which std430 would pad to a 16-byte boundary).
                float pc[12] = { id->x_, id->y_, id->width_, id->height_, (float)w, (float)h, id->uv_x0_, id->uv_y0_, id->uv_x1_, id->uv_y1_, std::clamp(id->opacity_, 0.0f, 1.0f), shared && shared->premultiplied ? 1.0f : 0.0f };
                vkCmdPushConstants(command_buffer_, image_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48, pc);
                vkCmdDraw(command_buffer_, 4, 1, 0, 0);
            }
        } else if (cmd.type == fbx::shared::CommandType::DrawText) {
            const auto* td = reinterpret_cast<const fbx::shared::TextData*>(
                dl.getDataBuffer().data() + cmd.offset);

            if (!font_atlas_ || !text_shaper_ || !atlas_descriptor_set_) {
                // Font system not ready — draw a colored block as placeholder
                const char* fb_str = reinterpret_cast<const char*>(td + 1);
                float text_w = xrender::FontManager::measureText(
                    std::string(fb_str, td->string_length_), td->font_size_);
                vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, solid_pipeline_);
                float pc[13] = { td->x_, td->y_, text_w, td->font_size_,
                    (float)w, (float)h, 0.0f, 0.0f, td->r_, td->g_, td->b_, td->a_, 0.0f };
                vkCmdPushConstants(command_buffer_, solid_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 52, pc);
                vkCmdDraw(command_buffer_, 4, 1, 0, 0);
            } else {
                // Extract the inline UTF-8 string that follows the TextData struct
                const char* str = reinterpret_cast<const char*>(td + 1);
                std::string text(str, td->string_length_);

                auto* face  = faceFor(td);   // the family / weight / style asked for
                // Bold asked of a family with no bold face (a page's one webfont): drawn
                // twice, the second a little to the right, as browsers make it up.
                const int wanted_weight = td->font_weight_ ? td->font_weight_ : 400;
                const bool fake_bold = wanted_weight >= 600 && faceWeight(face) < 600;
                const float bold_shift = std::clamp(td->font_size_ / 24.0f, 0.5f, 2.0f);
                const std::vector<xrender::ShapedGlyph>& glyphs = shapedRun(face, text);

                // Atlas was built at 48px; scale to requested font_size_
                float scale = td->font_size_ / 48.0f;

                vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, text_pipeline_);
                vkCmdBindDescriptorSets(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    text_pipeline_layout_, 0, 1, &atlas_descriptor_set_, 0, nullptr);
                uint32_t bound_page = 0;   // each glyph is drawn from its own page of the atlas
                // In runs, while there's room for all of it: the glyphs of a page, one draw.
                const bool runs = glyphs_pipeline_ != VK_NULL_HANDLE && glyphs_used_ + glyphs.size() * 2 <= kGlyphsAFrame;
                uint32_t run_from = glyphs_used_;
                const auto drawRun = [&] {
                    if (glyphs_used_ > run_from) vkCmdDraw(command_buffer_, 4, glyphs_used_ - run_from, 0, run_from);
                    run_from = glyphs_used_;
                };
                if (runs) {
                    const float screen[2] = {static_cast<float>(w), static_cast<float>(h)};
                    const VkDeviceSize none = 0;
                    vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, glyphs_pipeline_);
                    vkCmdBindDescriptorSets(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, glyphs_pipeline_layout_, 0, 1, &atlas_descriptor_set_, 0, nullptr);
                    vkCmdBindVertexBuffers(command_buffer_, 0, 1, &glyphs_buffer_, &none);
                    vkCmdPushConstants(command_buffer_, glyphs_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 8, screen);
                }

                float pen_x = td->x_;
                // pen_y is the baseline. The text box is font_size tall, so place
                // the baseline ~0.8*font_size below the box top (approx ascent) —
                // otherwise glyphs (positioned as baseline - bearing_y) render
                // entirely above the box, so text sits too high and never centers
                // against adjacent elements.
                float pen_y = td->y_ + td->font_size_ * 0.8f;

                for (const auto& glyph : glyphs) {
                    const auto* metric = font_atlas_
                        ? font_atlas_->lookup(glyph.face_id_, glyph.glyph_index_)
                        : nullptr;
                    if (!metric || metric->width_ == 0.0f) {
                        pen_x += glyph.x_advance_ * scale;
                        continue;
                    }

                    if (metric->page_ != bound_page) {
                        if (metric->page_ >= atlas_pages_.size()) {   // not on the GPU (past the cap)
                            pen_x += glyph.x_advance_ * scale;
                            continue;
                        }
                        drawRun();   // (what's gathered is the page before's)
                        bound_page = metric->page_;
                        vkCmdBindDescriptorSets(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            runs ? glyphs_pipeline_layout_ : text_pipeline_layout_, 0, 1, &atlas_pages_[bound_page].set, 0, nullptr);
                    }
                    float gx = pen_x + (metric->bearing_x_ + glyph.x_offset_) * scale;
                    float gy = pen_y - (metric->bearing_y_ + glyph.y_offset_) * scale;
                    float gw = metric->width_  * scale;
                    float gh = metric->height_ * scale;

                    float uv_x = metric->atlas_u_;
                    float uv_y = metric->atlas_v_;
                    float uv_w = metric->atlas_u2_ - metric->atlas_u_;
                    float uv_h = metric->atlas_v2_ - metric->atlas_v_;

                    // push_constant layout (56 bytes, matches ui_text.vert/frag):
                    //   color(4) pos(2) size(2) screen_size(2) uv_pos(2) uv_size(2)
                    // color is first so its vec4 is 16-byte aligned with no std430
                    // padding shifting the rest (see the shaders' comment).
                    // A colour icon's layer: in its role's colour of the theme (the text's
                    // alpha, so a faded label's icon fades too).
                    float cr = td->r_, cg = td->g_, cb = td->b_, ca = td->a_;
                    if (glyph.role_ == xrender::ShapedGlyph::kSoftRole) ca *= 0.45f;
                    else if (glyph.role_ != 0) {
                        const Color c = ThemeManager::getInstance().colorOf(static_cast<ThemeRole>(glyph.role_));
                        cr = c.r; cg = c.g; cb = c.b; ca *= c.a;
                    }
                    float pc[14] = {
                        cr, cg, cb,
                        metric->colour_ ? -ca : ca,   // (below 0: a picture, in its own colours)
                        gx, gy, gw, gh,
                        (float)w, (float)h,
                        uv_x, uv_y, uv_w, uv_h
                    };
                    if (runs) {
                        GlyphEntry e{{pc[0], pc[1], pc[2], pc[3]}, {gx, gy, gw, gh}, {uv_x, uv_y, uv_w, uv_h}};
                        glyphs_map_[glyphs_used_++] = e;
                        if (fake_bold && !metric->colour_) {
                            e.rect[0] = gx + bold_shift;
                            glyphs_map_[glyphs_used_++] = e;
                        }
                        pen_x += glyph.x_advance_ * scale;
                        continue;
                    }
                    vkCmdPushConstants(command_buffer_, text_pipeline_layout_,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 56, pc);
                    vkCmdDraw(command_buffer_, 4, 1, 0, 0);
                    if (fake_bold && !metric->colour_) {
                        pc[4] = gx + bold_shift;
                        vkCmdPushConstants(command_buffer_, text_pipeline_layout_,
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 56, pc);
                        vkCmdDraw(command_buffer_, 4, 1, 0, 0);
                    }

                    pen_x += glyph.x_advance_ * scale;
                }
                drawRun();
            }
        }
    }
    }   // (each part)
    vkCmdEndRenderPass(command_buffer_);
    const bool shows_shared = handOverShared(drawn, dl.getDataBuffer().data(), false);
    
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,targets_[buf_idx].image,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1, &barrier);

    vkEndCommandBuffer(command_buffer_);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO,0,0,0,0,1,&command_buffer_,0,0};
    vkResetFences(device_, 1, &render_fence_);
    vkQueueSubmit(queue_, 1, &si, render_fence_);
    // The next paint() waits for it, and the compositor's drawing comes after it. But
    // whoever draws a shared image may go on with it once we return, unless they wait.
    const bool they_wait = std::all_of(shared_.begin(), shared_.end(), [](const auto& s) { return !s->id || s->drawer_waits; });
    if (!in_order_ || (shows_shared && !they_wait)) vkQueueWaitIdle(queue_);
    targets_[buf_idx].all_stale = false;
    stale_[buf_idx] = {};

    // This buffer is now fully rendered; hand it to the compositor and flip so
    // the next paint() draws into the other buffer.
    last_painted_buffer_ = buf_idx;
    current_buffer_ = (buf_idx + 1) % kBufferCount;
    RenderResult rr(targets_[buf_idx].fd, static_cast<float>(changed.x0), static_cast<float>(changed.y0),
                    static_cast<float>(changed.x1 - changed.x0), static_cast<float>(changed.y1 - changed.y0));
    if (differs.rects.size() > 1)
        for (const PixelRect& a : differs.rects)
            rr.areas_.push_back({static_cast<float>(a.x0), static_cast<float>(a.y0), static_cast<float>(a.x1 - a.x0), static_cast<float>(a.y1 - a.y0)});
    rr.buffer_index_ = (generation_ << 1) | static_cast<uint32_t>(buf_idx);
    return rr;
}

std::vector<uint32_t> VulkanEngine::readbackPixels(uint32_t w, uint32_t h) {
    VkImage src = targets_[last_painted_buffer_].image;  // inspect what paint() last drew
    if (!device_ || !src || w == 0 || h == 0) return {};
    VkDeviceSize s = static_cast<VkDeviceSize>(w) * h * 4;

    // Host-visible staging buffer to receive the copied image.
    VkBuffer sb = VK_NULL_HANDLE; VkDeviceMemory sm = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,0,0,s,VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_SHARING_MODE_EXCLUSIVE,0,0};
    if (vkCreateBuffer(device_, &bci, nullptr, &sb) != VK_SUCCESS) return {};
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(device_, sb, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,0,mr.size,
        findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    vkAllocateMemory(device_, &ai, nullptr, &sm); vkBindBufferMemory(device_, sb, sm, 0);

    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,0,command_pool_,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    VkCommandBuffer cmd = VK_NULL_HANDLE; vkAllocateCommandBuffers(device_, &cai, &cmd);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,0,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,0};
    vkBeginCommandBuffer(cmd, &bi);
    // paint() leaves its target in GENERAL layout; make its colour writes
    // visible to the upcoming transfer read.
    VkImageMemoryBarrier tb{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,src,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &tb);
    VkBufferImageCopy r{0,0,0,{VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},{0,0,0},{w,h,1}};
    vkCmdCopyImageToBuffer(cmd, src, VK_IMAGE_LAYOUT_GENERAL, sb, 1, &r);
    vkEndCommandBuffer(cmd);

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO,0,0,0,0,1,&cmd,0,0};
    vkQueueSubmit(queue_, 1, &si, VK_NULL_HANDLE); vkQueueWaitIdle(queue_);

    void* d = nullptr; vkMapMemory(device_, sm, 0, s, 0, &d);
    std::vector<uint32_t> p(static_cast<size_t>(w) * h);
    if (d) std::memcpy(p.data(), d, static_cast<size_t>(s));
    vkUnmapMemory(device_, sm);
    vkDestroyBuffer(device_, sb, nullptr); vkFreeMemory(device_, sm, nullptr);
    vkFreeCommandBuffers(device_, command_pool_, 1, &cmd);
    return p;
}

std::shared_ptr<SharedImage> VulkanEngine::makeSharedImage(uint32_t w, uint32_t h) {
    if (!device_ || software_ || w == 0 || h == 0) return nullptr;
    const auto get_fd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device_, "vkGetMemoryFdKHR"));
    if (!get_fd) return nullptr;
    const auto s = std::make_shared<SharedOnGpu>();
    const auto failed = [&]() -> std::shared_ptr<SharedImage> {
        if (s->set) vkFreeDescriptorSets(device_, descriptor_pool_, 1, &s->set);
        if (s->view) vkDestroyImageView(device_, s->view, nullptr);
        if (s->image) vkDestroyImage(device_, s->image, nullptr);
        if (s->memory) vkFreeMemory(device_, s->memory, nullptr);
        return nullptr;
    };
    s->width = w;
    s->height = h;
    VkExternalMemoryImageCreateInfo ei{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ei, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED};
    if (vkCreateImage(device_, &ii, nullptr, &s->image) != VK_SUCCESS) return failed();
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(device_, s->image, &mr);
    s->bytes = mr.size;
    VkMemoryDedicatedAllocateInfo di{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, s->image, VK_NULL_HANDLE};
    VkExportMemoryAllocateInfo ex{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &di, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ex, mr.size, findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (vkAllocateMemory(device_, &ai, nullptr, &s->memory) != VK_SUCCESS || vkBindImageMemory(device_, s->image, s->memory, 0) != VK_SUCCESS) return failed();
    VkMemoryGetFdInfoKHR gi{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, s->memory, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    if (get_fd(device_, &gi, &s->fd) != VK_SUCCESS) return failed();

    VkComponentMapping ident = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A};
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, s->image, VK_IMAGE_VIEW_TYPE_2D, ii.format, ident, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(device_, &vi, nullptr, &s->view) != VK_SUCCESS) return failed();
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descriptor_pool_, 1, &image_set_layout_};
    if (vkAllocateDescriptorSets(device_, &dsai, &s->set) != VK_SUCCESS) {
        s->set = VK_NULL_HANDLE;
        return failed();
    }
    VkDescriptorImageInfo dii{sampler_, s->view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wds{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s->set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dii, nullptr, nullptr};
    vkUpdateDescriptorSets(device_, 1, &wds, 0, nullptr);

    // Into the layout it stays in, and over to whoever draws.
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device_, &cai, &cmd) != VK_SUCCESS) return failed();
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    vkBeginCommandBuffer(cmd, &bi);
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, queue_family_index_, VK_QUEUE_FAMILY_EXTERNAL, s->image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &cmd, 0, nullptr};
    vkQueueSubmit(queue_, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue_);
    vkFreeCommandBuffers(device_, command_pool_, 1, &cmd);
    std::memcpy(s->device, device_uuid_, sizeof s->device);
    std::memcpy(s->driver, driver_uuid_, sizeof s->driver);
    shared_.push_back(s);
    return s;
}

void VulkanEngine::freeSharedImages(bool all) noexcept {
    std::erase_if(shared_, [&](const std::shared_ptr<SharedImage>& held) {
        if (!all && held.use_count() > 1) return false;
        auto& s = static_cast<SharedOnGpu&>(*held);
        vkFreeDescriptorSets(device_, descriptor_pool_, 1, &s.set);
        vkDestroyImageView(device_, s.view, nullptr);
        vkDestroyImage(device_, s.image, nullptr);
        vkFreeMemory(device_, s.memory, nullptr);
        s.id = 0;
        return true;
    });
}

bool VulkanEngine::handOverShared(const std::vector<DrawnCommand>& drawn, const uint8_t* data, bool ours) {
    if (shared_.empty()) return false;
    std::vector<VkImageMemoryBarrier> barriers;
    for (const auto& held : shared_) {
        const bool shown = held->id && std::any_of(drawn.begin(), drawn.end(), [&](const DrawnCommand& c) {
            if (c.type != fbx::shared::CommandType::DrawImage) return false;
            const auto* id = reinterpret_cast<const fbx::shared::ImageData*>(data + c.offset);
            return !id->pixel_ptr_ && id->texture_id_ == held->id;
        });
        if (!shown) continue;
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_EXTERNAL, queue_family_index_, static_cast<const SharedOnGpu&>(*held).image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (!ours) {
            std::swap(b.srcAccessMask, b.dstAccessMask);
            std::swap(b.srcQueueFamilyIndex, b.dstQueueFamilyIndex);
        }
        barriers.push_back(b);
    }
    if (barriers.empty()) return false;
    vkCmdPipelineBarrier(command_buffer_, ours ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         ours ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                         static_cast<uint32_t>(barriers.size()), barriers.data());
    return true;
}

void VulkanEngine::releaseImage(UploadedImage& u) noexcept {
    if (u.set) vkFreeDescriptorSets(device_, descriptor_pool_, 1, &u.set);
    if (u.view) vkDestroyImageView(device_, u.view, nullptr);
    if (u.image) vkDestroyImage(device_, u.image, nullptr);
    if (u.memory) vkFreeMemory(device_, u.memory, nullptr);
    u = {};
}

namespace {
std::mutex g_retired_mutex;
std::vector<uint32_t> g_retired;   // texture ids
}  // namespace

void retireImageId(uint32_t id) {
    const std::lock_guard lock(g_retired_mutex);
    // (More than a window's drawing takes: nothing's drawing. They go when they're old.)
    if (id && g_retired.size() < 256) g_retired.push_back(id);
}

void VulkanEngine::evictUnusedImages() noexcept {
    // Retired ones, once a frame hasn't drawn them: kept for the next of their size.
    {
        const std::lock_guard lock(g_retired_mutex);
        std::erase_if(g_retired, [&](uint32_t id) {
            const auto it = uploaded_.find((uint64_t{1} << 63) | id);
            if (it == uploaded_.end()) return true;
            if (it->second.last_frame >= frame_no_) return false;
            kept_bytes_ -= std::min(kept_bytes_, it->second.bytes);
            spare_.push_back(it->second);
            uploaded_.erase(it);
            return true;
        });
    }
    // A few, and none that nothing's wanted for a while.
    constexpr size_t kSpares = 4;
    for (auto it = spare_.begin(); it != spare_.end();) {
        if (static_cast<size_t>(spare_.end() - it) > kSpares || it->last_frame + 60 < frame_no_) {
            releaseImage(*it);
            it = spare_.erase(it);
        } else {
            ++it;
        }
    }
    // An image known by its pointer goes once a frame hasn't drawn it: the pointer may
    // be another image's next. One with an id of its own (a texture_id: never reused) is
    // kept a while: scrolled out and back, it was uploaded again each time (a quarter
    // of a scroll's frame) -- within a budget, the least recently drawn going first.
    constexpr uint64_t kKeepFrames = 240;
    constexpr uint64_t kKeptBudget = 256ull << 20;
    const auto own_id = [](uint64_t key) { return (key >> 63) != 0; };
    for (auto it = uploaded_.begin(); it != uploaded_.end();) {
        const UploadedImage& u = it->second;
        const bool stale = own_id(it->first) ? u.last_frame + kKeepFrames < frame_no_ : u.last_frame < frame_no_;
        if (stale) {
            if (own_id(it->first)) kept_bytes_ -= std::min(kept_bytes_, u.bytes);
            releaseImage(it->second);
            it = uploaded_.erase(it);
        } else {
            ++it;
        }
    }
    // The descriptor pool has room for 4096 images: what's kept leaves room for a frame's.
    constexpr size_t kKeptMax = 2048;
    const auto kept_count = [&] {
        size_t n = 0;
        for (const auto& [key, u] : uploaded_) n += own_id(key) && u.last_frame < frame_no_;
        return n;
    };
    size_t kept = kept_count();
    while (kept_bytes_ > kKeptBudget || kept > kKeptMax) {
        auto oldest = uploaded_.end();
        for (auto it = uploaded_.begin(); it != uploaded_.end(); ++it)
            if (own_id(it->first) && it->second.last_frame < frame_no_ && (oldest == uploaded_.end() || it->second.last_frame < oldest->second.last_frame)) oldest = it;
        if (oldest == uploaded_.end()) break;
        kept_bytes_ -= std::min(kept_bytes_, oldest->second.bytes);
        releaseImage(oldest->second);
        uploaded_.erase(oldest);
        --kept;
    }
    ++frame_no_;
}

VkDescriptorSet VulkanEngine::getOrCreateImageDescriptor(uint64_t key, const uint8_t* pixels, uint32_t w, uint32_t h, uint32_t size) {
    if (auto it = uploaded_.find(key); it != uploaded_.end()) {
        it->second.last_frame = frame_no_;
        return it->second.set;
    }
    if (!pixels || w == 0 || h == 0) return VK_NULL_HANDLE;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,0,0,VK_IMAGE_TYPE_2D, (size == w*h ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8B8A8_UNORM), {w,h,1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED};
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    UploadedImage reused;
    if (const auto spare = std::find_if(spare_.begin(), spare_.end(), [&](const UploadedImage& u) { return u.width == w && u.height == h && u.bytes == size; });
        spare != spare_.end()) {
        reused = *spare;
        spare_.erase(spare);
        img = reused.image;
        mem = reused.memory;
    } else {
        if (vkCreateImage(device_, &ii, 0, &img) != VK_SUCCESS) return VK_NULL_HANDLE;
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(device_, img, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,0,mr.size, findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        if (vkAllocateMemory(device_, &ai, 0, &mem) != VK_SUCCESS) {
            LOG_WARN("image upload: no memory for a {}x{} image", w, h);
            vkDestroyImage(device_, img, nullptr);
            return VK_NULL_HANDLE;
        }
        vkBindImageMemory(device_, img, mem, 0);
    }
    // One staging buffer, kept and grown: an animation's canvas is a new image each
    // frame, and making and freeing a buffer for each was much of what it cost.
    // Every step checked: a grow that failed used to leave staging_map_ pointing into
    // the memory just freed, and the next image's pixels were copied over whatever the
    // allocator had given it to since (the page's script heap: tistory.com's crashes).
    if (staging_size_ < size || !staging_map_) {
        if (staging_buffer_) {
            if (staging_map_) vkUnmapMemory(device_, staging_memory_);
            vkDestroyBuffer(device_, staging_buffer_, 0);
            vkFreeMemory(device_, staging_memory_, 0);
        }
        staging_buffer_ = VK_NULL_HANDLE;
        staging_memory_ = VK_NULL_HANDLE;
        staging_map_ = nullptr;
        staging_size_ = 0;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,0,0,size,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_SHARING_MODE_EXCLUSIVE,0,0};
        VkBuffer buf = VK_NULL_HANDLE;
        VkDeviceMemory smem = VK_NULL_HANDLE;
        void* map = nullptr;
        bool ok = vkCreateBuffer(device_, &bci, 0, &buf) == VK_SUCCESS;
        if (ok) {
            VkMemoryRequirements smr; vkGetBufferMemoryRequirements(device_, buf, &smr);
            VkMemoryAllocateInfo sai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,0,smr.size,findMemoryType(smr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
            ok = vkAllocateMemory(device_, &sai, 0, &smem) == VK_SUCCESS && vkBindBufferMemory(device_, buf, smem, 0) == VK_SUCCESS &&
                 vkMapMemory(device_, smem, 0, VK_WHOLE_SIZE, 0, &map) == VK_SUCCESS && map;
        }
        if (!ok) {
            LOG_WARN("image upload: no staging buffer for {} bytes ({}x{})", size, w, h);
            if (smem) vkFreeMemory(device_, smem, nullptr);
            if (buf) vkDestroyBuffer(device_, buf, nullptr);
            if (reused.image) {
                releaseImage(reused);
                return VK_NULL_HANDLE;
            }
            vkDestroyImage(device_, img, nullptr);
            vkFreeMemory(device_, mem, nullptr);
            return VK_NULL_HANDLE;
        }
        staging_buffer_ = buf;
        staging_memory_ = smem;
        staging_map_ = map;
        staging_size_ = size;
    }
    const VkBuffer sb = staging_buffer_;
    std::memcpy(staging_map_, pixels, size);
    bool opaque = software_ && size == uint64_t{4} * w * h;
    for (uint32_t y = 0; opaque && y < h; ++y) {
        uint8_t all = 255;
        const uint8_t* row = pixels + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x) all &= row[x * 4 + 3];
        opaque = all == 255;
    }
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,0,command_pool_,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    VkCommandBuffer cmd; vkAllocateCommandBuffers(device_, &cbai, &cmd);
    VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,0,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,0};
    vkBeginCommandBuffer(cmd, &cbi);
    VkImageMemoryBarrier tb{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,0,0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,img,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &tb);
    VkBufferImageCopy region{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
    vkCmdCopyBufferToImage(cmd, sb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    tb.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; tb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    tb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; tb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, 0, 0, 0, 1, &tb);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO,0,0,0,0,1,&cmd,0,0};
    vkQueueSubmit(queue_, 1, &si, 0); vkQueueWaitIdle(queue_);
    vkFreeCommandBuffers(device_, command_pool_, 1, &cmd);
    if (reused.image) {
        reused.last_frame = frame_no_;
        reused.opaque = opaque;
        uploaded_[key] = reused;
        if (key >> 63) kept_bytes_ += size;
        return reused.set;
    }
    VkComponentMapping ident = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A};
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,0,0,img,VK_IMAGE_VIEW_TYPE_2D,ii.format,ident,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    VkImageView view; vkCreateImageView(device_, &vi, 0, &view);
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,0,descriptor_pool_,1,&image_set_layout_};
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(device_, &dsai, &set) != VK_SUCCESS) {
        // Pool exhausted (more than 4096 distinct images at once): skip it.
        vkDestroyImageView(device_, view, nullptr); vkDestroyImage(device_, img, nullptr); vkFreeMemory(device_, mem, nullptr);
        return VK_NULL_HANDLE;
    }
    VkDescriptorImageInfo dii{sampler_, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wds{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,0,set,0,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&dii,0,0};
    vkUpdateDescriptorSets(device_, 1, &wds, 0, 0);
    uploaded_[key] = {set, img, mem, view, frame_no_, size, w, h, opaque};
    if (key >> 63) kept_bytes_ += size;
    return set;
}

uint32_t VulkanEngine::findMemoryType(uint32_t f, VkMemoryPropertyFlags p) const {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(physical_device_, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((f & (1 << i)) && (mp.memoryTypes[i].propertyFlags & p) == p) return i;
    return 0;
}

uint32_t VulkanEngine::getStride() const noexcept { return window_w_ * 4; }

// Text shaped once, not every frame: a run's glyphs by its face and text (the emoji face
// is the same for every run). Most of a frame's text is the frame before's; shaping all of
// it again each frame was a large part of what an app spent drawing (a web page's text).
std::string VulkanEngine::shapedRunKey(const xrender::FontFace* face, const std::string& text) const {
    std::string key;
    const uint32_t id = face ? face->face_id_ : 0;
    key.append(reinterpret_cast<const char*>(&id), sizeof id);
    key += text;
    return key;
}

bool VulkanEngine::shapedRunCached(const xrender::FontFace* face, const std::string& text) const {
    return shaped_runs_.count(shapedRunKey(face, text)) != 0;
}

const std::vector<xrender::ShapedGlyph>& VulkanEngine::shapedRun(const xrender::FontFace* face, const std::string& text) {
    static const std::vector<xrender::ShapedGlyph> kNone;
    if (!face || !text_shaper_) return kNone;
    std::string key = shapedRunKey(face, text);
    if (auto it = shaped_runs_.find(key); it != shaped_runs_.end()) {
        it->second.last_frame = frame_no_;
        return it->second.glyphs;
    }
    // Now and then, the runs no frame has drawn for a while go. (By what they take: 20,000 runs,
    // as it was, are 60 MB of a web page's lines.)
    const auto bytes = [](const std::string& k, const ShapedRun& r) { return 160 + k.capacity() + r.glyphs.capacity() * sizeof(xrender::ShapedGlyph); };
    if (shaped_bytes_ > shaped_limit_) {
        for (auto it = shaped_runs_.begin(); it != shaped_runs_.end();) {
            if (it->second.last_frame + 120 < frame_no_) {
                shaped_bytes_ -= bytes(it->first, it->second);
                it = shaped_runs_.erase(it);
            } else ++it;
        }
        if (shaped_bytes_ > 4 * kShapedBytes) shaped_runs_.clear(), shaped_bytes_ = 0;
        shaped_limit_ = std::max(kShapedBytes, 2 * shaped_bytes_);   // (not gone through for each, when that many are in use)
    }
    auto* emoji = xrender::FontManager::getEmojiFace();
    ShapedRun run;
    run.glyphs = text_shaper_->shapeText(text, face->hb_font_, face->face_id_, emoji ? emoji->hb_font_ : nullptr, emoji ? emoji->face_id_ : 0);
    run.glyphs.shrink_to_fit();
    run.last_frame = frame_no_;
    const auto it = shaped_runs_.emplace(std::move(key), std::move(run)).first;
    shaped_bytes_ += bytes(it->first, it->second);
    return it->second.glyphs;
}

void VulkanEngine::uploadFontAtlas() {
    if (!font_atlas_) return;
    for (uint32_t p = 0; p < font_atlas_->getPageCount(); ++p) uploadAtlasPage(p);
    if (!atlas_pages_.empty()) {
        atlas_descriptor_set_ = atlas_pages_[0].set;
        LOG_INFO("Font atlas uploaded to GPU: {}x{} R8_UNORM", xrender::GlyphCache::kPageSize, xrender::GlyphCache::kPageSize);
    }
}

// The atlas grew or a page changed: every page to the GPU again, new pages made. (Only the
// first page used to be: glyphs that went on a second one were drawn with whatever was at
// their place on the first — a Korean page full of wrong syllables.)
void VulkanEngine::reuploadFontAtlas() {
    if (!font_atlas_ || atlas_pages_.empty()) return;
    for (uint32_t p = 0; p < font_atlas_->getPageCount(); ++p) if (font_atlas_->isDirty(p)) uploadAtlasPage(p);
}

// One page of the atlas: made (image, view, descriptor set) the first time, then its
// pixels copied in.
void VulkanEngine::uploadAtlasPage(uint32_t p) {
    const bool colour = font_atlas_->isColour(p);   // (pictures of emoji: smaller, four bytes a pixel)
    const uint32_t aw = colour ? xrender::GlyphCache::kColourPageSize : xrender::GlyphCache::kPageSize, ah = aw;
    const VkFormat format = colour ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8_UNORM;
    constexpr uint32_t kMaxPages = 24;   // 4 MB each on the GPU
    if (p >= kMaxPages) return;
    const auto& bitmap = font_atlas_->getPageBitmap(p);
    const VkDeviceSize atlas_size = static_cast<VkDeviceSize>(aw) * ah * (colour ? 4 : 1);
    if (bitmap.size() < atlas_size) return;
    const bool fresh = p >= atlas_pages_.size();
    if (fresh) {
        if (p != atlas_pages_.size()) return;   // pages come in order
        AtlasPage page;
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D,
            format, {aw, ah, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED};
        if (vkCreateImage(device_, &ii, nullptr, &page.image) != VK_SUCCESS) return;
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(device_, page.image, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size,
            findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        if (vkAllocateMemory(device_, &ai, nullptr, &page.memory) != VK_SUCCESS) {
            vkDestroyImage(device_, page.image, nullptr);
            return;
        }
        vkBindImageMemory(device_, page.image, page.memory, 0);
        atlas_pages_.push_back(page);
    }
    AtlasPage& page = atlas_pages_[p];

    // Staging buffer (host-visible)
    VkBuffer sb; VkDeviceMemory sm;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, atlas_size,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
    vkCreateBuffer(device_, &bci, nullptr, &sb);
    VkMemoryRequirements bmr; vkGetBufferMemoryRequirements(device_, sb, &bmr);
    VkMemoryAllocateInfo sai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, bmr.size,
        findMemoryType(bmr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    vkAllocateMemory(device_, &sai, nullptr, &sm);
    vkBindBufferMemory(device_, sb, sm, 0);
    void* mapped; vkMapMemory(device_, sm, 0, atlas_size, 0, &mapped);
    std::memcpy(mapped, bitmap.data(), static_cast<size_t>(atlas_size));
    vkUnmapMemory(device_, sm);

    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cmd; vkAllocateCommandBuffers(device_, &cbai, &cmd);
    VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, 0};
    vkBeginCommandBuffer(cmd, &cbi);
    // A new page starts undefined; one that's been sampled is in SHADER_READ_ONLY_OPTIMAL.
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0,
        fresh ? VkAccessFlags{0} : VkAccessFlags{VK_ACCESS_SHADER_READ_BIT}, VK_ACCESS_TRANSFER_WRITE_BIT,
        fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, page.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b);
    VkBufferImageCopy region{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {aw, ah, 1}};
    vkCmdCopyBufferToImage(cmd, sb, page.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, 0, 0, 0, 1, &b);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cmd, 0, 0};
    vkQueueSubmit(queue_, 1, &si, nullptr); vkQueueWaitIdle(queue_);
    vkFreeCommandBuffers(device_, command_pool_, 1, &cmd);
    vkDestroyBuffer(device_, sb, nullptr); vkFreeMemory(device_, sm, nullptr);

    if (fresh) {
        // Image view — swizzle R into all channels so the shader reads .r correctly
        VkComponentMapping swizzle{VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R};
        if (colour) swizzle = {};
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, page.image,
            VK_IMAGE_VIEW_TYPE_2D, format, swizzle, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCreateImageView(device_, &vi, nullptr, &page.view);
        // Descriptor set (reuse image_set_layout_ — same binding as text_pipeline_layout_)
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, descriptor_pool_, 1, &image_set_layout_};
        vkAllocateDescriptorSets(device_, &dsai, &page.set);
        VkDescriptorImageInfo dii{sampler_, page.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet wds{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, page.set, 0, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dii, 0, 0};
        vkUpdateDescriptorSets(device_, 1, &wds, 0, 0);
    }
}

bool VulkanEngine::initVulkan(int, int) { return true; }

} // namespace fbx::xkit
