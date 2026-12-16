#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>

namespace fbx::xkit::testing {

class ImageTest : public ::testing::Test {
protected:
    void TearDown() override { prefs::g_display_scale = 1.0f; }
};

static std::shared_ptr<RenderImage> imageOf(const std::shared_ptr<Element>& e) {
    return std::dynamic_pointer_cast<RenderImage>(e->getRenderNode());
}

TEST_F(ImageTest, ImageElementLayout) {
    auto image_widget = std::make_shared<ImageWidget>("/dummy/path.png");
    image_widget->setFixedSize(100.0f, 100.0f); // Mock size: no real image to decode
    auto element = image_widget->createElement();
    
    element->mount(nullptr);
    auto render_node = element->getRenderNode();

    Constraints c{0, 500, 0, 500};
    Size size = render_node->layout(c);

    // Mock size is 100x100
    EXPECT_EQ(size.width_, 100.0f);
    EXPECT_EQ(size.height_, 100.0f);
}

// An icon has as many pixels as the screen shows of it, and is as large as before. The
// scale changes while the app can't open files any more (its sandbox): here, it's gone.
TEST_F(ImageTest, ADrawingIsDrawnAtTheDisplaysScale) {
    const std::string path = "/tmp/fbx-image-test-" + std::to_string(::getpid()) + ".svg";
    std::ofstream(path) << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" fill="#f00"/></svg>)";
    auto widget = std::make_shared<ImageWidget>(path);
    widget->setFixedSize(32.0f, 32.0f);
    auto element = widget->createElement();
    element->mount(nullptr);
    std::remove(path.c_str());
    ASSERT_TRUE(imageOf(element));
    EXPECT_EQ(imageOf(element)->getPixelWidth(), 32u);

    for (const auto& [scale, pixels] : {std::pair{2.0f, 64u}, std::pair{1.5f, 48u}, std::pair{1.0f, 32u}}) {
        prefs::g_display_scale = scale;
        element->syncState();
        EXPECT_EQ(imageOf(element)->getPixelWidth(), pixels);
        EXPECT_EQ(imageOf(element)->getPixelHeight(), pixels);
        EXPECT_EQ(element->getRenderNode()->layout({0, 500, 0, 500}).width_, 32.0f);
    }
}

TEST_F(ImageTest, AnAppsOwnPictureIsAskedForOncePerScale) {
    int asked = 0;
    auto widget = std::make_shared<ImageWidget>(100.0f, 50.0f,
        [&](float scale, std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h) {
            ++asked;
            if (scale > 2.5f) return false;   // it can't
            w = static_cast<uint32_t>(100 * scale);
            h = static_cast<uint32_t>(50 * scale);
            rgba.assign(std::size_t{w} * h * 4, 255);
            return true;
        });
    auto element = widget->createElement();
    element->mount(nullptr);
    element->syncState();
    element->syncState();
    EXPECT_EQ(asked, 1);
    prefs::g_display_scale = 2.0f;
    element->syncState();
    element->syncState();
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(imageOf(element)->getPixelWidth(), 200u);
    EXPECT_EQ(element->getRenderNode()->layout({0, 500, 0, 500}).width_, 100.0f);
    prefs::g_display_scale = 3.0f;            // what it had is kept
    element->syncState();
    element->syncState();
    EXPECT_EQ(asked, 3);
    EXPECT_EQ(imageOf(element)->getPixelWidth(), 200u);
}

} // namespace fbx::xkit::testing
