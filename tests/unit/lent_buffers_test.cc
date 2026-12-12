#include "xkit/lent_buffers.h"
#include <gtest/gtest.h>

namespace fbx::xkit::testing {

// Before the compositor has released anything, nothing waits: an older compositor
// never sends releases, and the app mustn't stall on it.
TEST(LentBuffers, NoWaitUntilTheCompositorReleases) {
    LentBuffers lent;
    lent.sent(0);
    lent.sent(1);
    EXPECT_FALSE(lent.mustWait(0));
    EXPECT_FALSE(lent.mustWait(1));
    EXPECT_FALSE(lent.heard());
}

// A compositor that says it sends releases is waited for from the first frames: the
// third frame mustn't draw into the first one's buffer before its release.
TEST(LentBuffers, WaitsFromTheStartWhenTold) {
    LentBuffers lent;
    lent.compositorReleases();
    lent.sent(0);
    lent.sent(1);
    EXPECT_TRUE(lent.mustWait(0));
    lent.released(0);
    EXPECT_FALSE(lent.mustWait(0));
}

// The usual round: 0 shown, 1 drawn and shown, 0 released, so it may be drawn again;
// 1 is still being read.
TEST(LentBuffers, WaitsForTheShownBuffer) {
    LentBuffers lent;
    lent.sent(0);
    lent.sent(1);
    lent.released(0);
    EXPECT_FALSE(lent.mustWait(0));
    EXPECT_TRUE(lent.mustWait(1));
    lent.sent(0);
    EXPECT_TRUE(lent.mustWait(0));
    lent.released(1);
    EXPECT_FALSE(lent.mustWait(1));
}

// A resized window's new pair (generation 1: indices 2 and 3) starts free, and a late
// release of the old pair doesn't free a new buffer.
TEST(LentBuffers, NewBuffersAfterAResize) {
    LentBuffers lent;
    lent.sent(0);
    lent.sent(1);
    lent.released(0);
    EXPECT_FALSE(lent.mustWait(2));
    EXPECT_FALSE(lent.mustWait(3));
    lent.sent(2);
    lent.sent(3);
    lent.released(0);   // the old pair's: too late to mean anything
    EXPECT_TRUE(lent.mustWait(2));
    lent.released(2);
    EXPECT_FALSE(lent.mustWait(2));
    EXPECT_TRUE(lent.mustWait(3));
}

} // namespace fbx::xkit::testing
