// Something that can be dragged is still something to click: the press is held back
// until it's known which it is.
#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/video_surface.h"
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <thread>
#include <unistd.h>

using namespace fbx;
using namespace fbx::xkit;

namespace {
constexpr uint32_t kLeft = 272u << 16, kRight = 273u << 16;

struct Fixture {
    int pressed = 0, menu = 0, dragged = 0;
    std::shared_ptr<DragSourceWidget> w;
    std::shared_ptr<Element> el;

    Fixture() {
        auto button = std::make_shared<ButtonWidget>("notes.txt", [this] { ++pressed; });
        button->setOnSecondaryPressed([this] { ++menu; });
        w = std::make_shared<DragSourceWidget>(button, "text/uri-list", [this] { ++dragged; return std::string("/x"); });
        el = w->createElement();
        el->mount(nullptr);
        (void)el->getRenderNode()->layout(Constraints{0.0f, 400.0f, 0.0f, 200.0f});
    }
    void mouse(float x, float y, bool down, uint32_t button = kLeft) {
        shared::InputMessage m{};
        m.type_ = shared::InputEventType::MouseButton;
        m.value_a_ = static_cast<int32_t>(x);
        m.value_b_ = static_cast<int32_t>(y);
        m.char_value_ = down ? 1 : 0;
        m.modifiers_ = button;
        (void)el->handleEvent(m);
    }
    void move(float x, float y) {
        shared::InputMessage m{};
        m.type_ = shared::InputEventType::MouseMove;
        m.value_a_ = static_cast<int32_t>(x);
        m.value_b_ = static_cast<int32_t>(y);
        (void)el->handleEvent(m);
    }
};
}  // namespace

TEST(DragSource, AClickReachesTheChildOnce) {
    Fixture f;
    f.mouse(5, 5, true);
    EXPECT_EQ(f.pressed, 0);          // it may become a drag yet
    f.move(7, 6);
    f.mouse(7, 6, false);
    EXPECT_EQ(f.pressed, 1);
    f.mouse(7, 6, false);             // a release of something else
    EXPECT_EQ(f.pressed, 1);
    EXPECT_EQ(f.dragged, 0);
}

TEST(DragSource, ADragIsNotAClick) {
    Fixture f;
    f.mouse(5, 5, true);
    f.move(30, 8);
    f.mouse(30, 8, false);
    EXPECT_EQ(f.dragged, 1);
    EXPECT_EQ(f.pressed, 0);
}

TEST(DragSource, ARightClickOpensTheMenuAtOnce) {
    Fixture f;
    f.mouse(5, 5, true, kRight);
    EXPECT_EQ(f.menu, 1);
    f.move(60, 5);
    f.mouse(60, 5, false, kRight);
    EXPECT_EQ(f.dragged, 0);
    EXPECT_EQ(f.pressed, 0);
}

// The camera's preview: frames come in pieces, and the end of them is told once.
TEST(LivePictures, WholeFramesThenTheEnd) {
    int p[2];
    ASSERT_EQ(::pipe2(p, O_CLOEXEC), 0);
    auto video = std::make_shared<XVideoSurface>(8, 4);
    std::atomic<int> ended{0};
    ASSERT_TRUE(video->openFrames(xserver::UniqueFd(p[0]), 8, 4, [&] { ++ended; }));
    const std::vector<uint8_t> part(50, 0x7f);
    for (int i = 0; i < 5; ++i) (void)!::write(p[1], part.data(), part.size());   // a frame is 128 bytes
    ::close(p[1]);
    for (int i = 0; i < 200 && ended == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(ended, 1);
    video->close();
    EXPECT_EQ(ended, 1);
}

// Closing doesn't wait for a camera that has gone quiet, nor call it the end.
TEST(LivePictures, CloseWhileWaiting) {
    int p[2];
    ASSERT_EQ(::pipe2(p, O_CLOEXEC), 0);
    auto video = std::make_shared<XVideoSurface>(8, 4);
    std::atomic<int> ended{0};
    ASSERT_TRUE(video->openFrames(xserver::UniqueFd(p[0]), 8, 4, [&] { ++ended; }));
    const auto t0 = std::chrono::steady_clock::now();
    video->close();
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(2));
    EXPECT_EQ(ended, 0);
    ::close(p[1]);
}
