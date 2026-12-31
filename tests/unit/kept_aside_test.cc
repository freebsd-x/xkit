// What isn't saved, kept aside: brought back once its window is gone, and by nobody before.
#include "xkit/kept_aside.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace fbx::xkit;
namespace fs = std::filesystem;

namespace {
struct KeptAsideTest : testing::Test {
    std::string dir;
    void SetUp() override {
        char at[] = "/tmp/fbx-aside.XXXXXX";
        dir = ::mkdtemp(at);
    }
    void TearDown() override { fs::remove_all(dir); }
    std::unique_ptr<KeptAside> window() const {
        auto k = std::make_unique<KeptAside>();
        EXPECT_TRUE(k->openAt(dir + "/unsaved"));
        return k;
    }
    std::vector<fs::path> files() const {
        std::vector<fs::path> out;
        for (const auto& e : fs::recursive_directory_iterator(dir)) if (e.is_regular_file()) out.push_back(e.path());
        return out;
    }
    // A window that wrote these, and is gone.
    void left(const std::vector<Unsaved>& what) const {
        auto k = window();
        for (const Unsaved& u : what) { Aside a; ASSERT_TRUE(k->keep(a, u)); }
    }
};
const auto all = [](const Unsaved&) { return true; };
}  // namespace

TEST_F(KeptAsideTest, BroughtBackOnceItsWindowIsGone) {
    auto one = window();
    Aside a;
    const Unsaved u{"메모.txt", "/home/me", "k", std::string("one\ntwo\0three", 13)};
    ASSERT_TRUE(one->keep(a, u));
    EXPECT_FALSE(a.id.empty());
    struct stat st{};
    ASSERT_EQ(files().size(), 1u);
    ASSERT_EQ(::stat(files()[0].c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);

    auto two = window();
    EXPECT_TRUE(two->take(all).empty()) << "taken from a window that's there";
    one.reset();                                 // (gone without dropping it)
    auto lost = two->take(all);
    ASSERT_EQ(lost.size(), 1u);
    EXPECT_EQ(lost[0].unsaved.name, u.name);
    EXPECT_EQ(lost[0].unsaved.place, u.place);
    EXPECT_EQ(lost[0].unsaved.note, u.note);
    EXPECT_EQ(lost[0].unsaved.text, u.text);
    EXPECT_TRUE(two->take(all).empty()) << "twice";
    EXPECT_TRUE(window()->take(all).empty()) << "by a third, while the second has it";
    two->drop(lost[0].aside);
    EXPECT_TRUE(files().empty());
    EXPECT_TRUE(fs::is_empty(dir + "/unsaved")) << "folders left behind";
}

TEST_F(KeptAsideTest, WrittenAgainItIsTheNewerAndOne) {
    auto one = window();
    Aside a, b;
    ASSERT_TRUE(one->keep(a, {"a", "", "", "first"}));
    ASSERT_TRUE(one->keep(b, {"b", "", "", "other"}));
    ASSERT_TRUE(one->keep(a, {"a", "", "", "second"}));
    one->drop(b);
    one.reset();
    auto two = window();
    auto lost = two->take(all);
    ASSERT_EQ(lost.size(), 1u);
    EXPECT_EQ(lost[0].unsaved.text, "second");
    ASSERT_TRUE(two->keep(lost[0].aside, {"a", "", "", "third"}));      // (went on being written)
    EXPECT_EQ(files().size(), 1u);
    two.reset();
    auto three = window();
    lost = three->take(all);
    ASSERT_EQ(lost.size(), 1u);
    EXPECT_EQ(lost[0].unsaved.text, "third");
}

TEST_F(KeptAsideTest, WhatIsNotWantedStays) {
    left({{"x", "/one", "", "1"}, {"y", "/two", "", "2"}});
    auto k = window();
    const auto of = [](const char* place) { return [place](const Unsaved& u) { return u.place == place; }; };
    EXPECT_TRUE(k->take(of("/none")).empty());
    EXPECT_EQ(k->take(of("/two")).size(), 1u);
    EXPECT_EQ(k->take(of("/one")).size(), 1u);   // (in a folder it holds by now)
}

TEST_F(KeptAsideTest, OneThatBringsTheAppDownIsLeftAlone) {
    left({{"x", "", "", "1"}});
    for (int i = 0; i < KeptAside::kTries; ++i) EXPECT_EQ(window()->take(all).size(), 1u) << i;
    EXPECT_TRUE(window()->take(all).empty());
    EXPECT_EQ(files().size(), 1u) << "it's still there";
}

TEST_F(KeptAsideTest, RunningOnItIsCountedFromTheStart) {
    left({{"x", "", "", "1"}});
    for (int i = 0; i < KeptAside::kTries * 2; ++i) {
        auto k = window();
        EXPECT_EQ(k->take(all).size(), 1u) << i;
        k->settle(Aside::Clock::now() + std::chrono::seconds(11));
    }
}

TEST_F(KeptAsideTest, HalfAFileOrAnothersIsNoText) {
    left({{"x", "", "", "a text of some length"}});
    const auto file = files().at(0);
    fs::resize_file(file, fs::file_size(file) - 3);
    std::ofstream(file.parent_path() / "7.0") << "FBX unsaved 1\n99999999999999999999\n1\n1\n1\nabc";
    std::ofstream(file.parent_path() / "8.0") << "FBX unsaved 1\n18446744073709551615\n2\n0\n0\nab";
    std::ofstream(file.parent_path() / "9.0") << "something else";
    fs::create_symlink("/etc/passwd", file.parent_path() / "10.0");
    EXPECT_TRUE(window()->take(all).empty());
}

TEST_F(KeptAsideTest, TooLargeIsNotKeptNorWhatItWasBefore) {
    auto k = window();
    Aside a;
    ASSERT_TRUE(k->keep(a, {"x", "", "", "1"}));
    a.touch();
    EXPECT_FALSE(k->keep(a, {"x", "", "", std::string(KeptAside::kMost + 1, 'x')}));
    EXPECT_FALSE(a.due);
    EXPECT_TRUE(files().empty());
}

TEST(AsideDue, AfterAPauseOrWhileItGoesOn) {
    using namespace std::chrono;
    const auto t = Aside::Clock::now();
    Aside a;
    EXPECT_FALSE(a.isDue(t + hours(1)));
    a.touch(t);
    EXPECT_FALSE(a.isDue(t + milliseconds(900)));
    EXPECT_TRUE(a.isDue(t + seconds(1)));
    for (int i = 1; i < 8; ++i) a.touch(t + milliseconds(500 * i));
    EXPECT_FALSE(a.isDue(t + milliseconds(3600)));
    a.touch(t + milliseconds(4000));
    EXPECT_TRUE(a.isDue(t + milliseconds(4000)));
}
