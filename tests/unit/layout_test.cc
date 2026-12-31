#include "xkit/layout.h"
#include "xkit/render_node.h"
#include <gtest/gtest.h>

namespace fbx::xkit::testing {

class LayoutMathTest : public ::testing::Test {};

TEST_F(LayoutMathTest, SizeEquality) {
    Size a{100.0f, 200.0f};
    Size b{100.0f, 200.0f};
    Size c{100.1f, 200.0f};

    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);
}

TEST_F(LayoutMathTest, OffsetEquality) {
    Offset a{10.0f, 20.0f};
    Offset b{10.0f, 20.0f};
    Offset c{15.0f, 20.0f};

    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);
}

TEST_F(LayoutMathTest, ConstraintsClamp) {
    Constraints constraints{
        .min_width_ = 100.0f,
        .max_width_ = 500.0f,
        .min_height_ = 50.0f,
        .max_height_ = 250.0f
    };

    // Test within bounds
    Size normal{200.0f, 100.0f};
    Size clampedNormal = constraints.clamp(normal);
    EXPECT_EQ(clampedNormal.width_, 200.0f);
    EXPECT_EQ(clampedNormal.height_, 100.0f);

    // Test under min bounds
    Size tooSmall{50.0f, 20.0f};
    Size clampedSmall = constraints.clamp(tooSmall);
    EXPECT_EQ(clampedSmall.width_, 100.0f);
    EXPECT_EQ(clampedSmall.height_, 50.0f);

    // Test over max bounds
    Size tooBig{1000.0f, 800.0f};
    Size clampedBig = constraints.clamp(tooBig);
    EXPECT_EQ(clampedBig.width_, 500.0f);
    EXPECT_EQ(clampedBig.height_, 250.0f);
}

TEST_F(LayoutMathTest, ConstraintsConstrain) {
    Constraints parent{
        .min_width_ = 100.0f,
        .max_width_ = 500.0f,
        .min_height_ = 100.0f,
        .max_height_ = 500.0f
    };

    // Child is fully within parent constraints
    Constraints child1{
        .min_width_ = 200.0f,
        .max_width_ = 300.0f,
        .min_height_ = 200.0f,
        .max_height_ = 300.0f
    };
    Constraints result1 = parent.constrain(child1);
    EXPECT_EQ(result1.min_width_, 200.0f);
    EXPECT_EQ(result1.max_width_, 300.0f);

    // Child is completely unconstrained (wants to be smaller or larger)
    Constraints child2{
        .min_width_ = 0.0f,
        .max_width_ = 1000.0f,
        .min_height_ = 0.0f,
        .max_height_ = 1000.0f
    };
    Constraints result2 = parent.constrain(child2);
    // Should be clamped to parent's constraints
    EXPECT_EQ(result2.min_width_, 100.0f);
    EXPECT_EQ(result2.max_width_, 500.0f);
    EXPECT_EQ(result2.min_height_, 100.0f);
    EXPECT_EQ(result2.max_height_, 500.0f);
}

// Compile-time checks (if they fail to compile, the test fails)
static_assert(Size{10.0f, 10.0f} == Size{10.0f, 10.0f}, "Constexpr Size equality failed");
static_assert(Offset{5.0f, 5.0f} == Offset{5.0f, 5.0f}, "Constexpr Offset equality failed");

} // namespace fbx::xkit::testing

// ─── A stack's hidden children ────────────────────────────────────────────────

namespace {
class CountingNode : public fbx::xkit::RenderNode {
public:
    int layouts = 0;
    fbx::xkit::Size wants{50, 20};
    fbx::xkit::Size performLayout(const fbx::xkit::Constraints& c) noexcept override { ++layouts; return c.clamp(wants); }
    void paintSelf(fbx::xrender::DisplayList&, fbx::xkit::Offset) noexcept override {}
};
}  // namespace

TEST(StackLayout, AHiddenChildIsLaidOutOnceUntilShown) {
    auto stack = std::make_shared<fbx::xkit::RenderStack>();
    auto popup = std::make_shared<CountingNode>();
    stack->addChild(popup);
    const fbx::xkit::Constraints c{0, 800, 0, 600};
    popup->setVisibility(false);
    (void)stack->layout(c);
    (void)stack->layout(c);
    (void)stack->layout(c);
    EXPECT_EQ(1, popup->layouts);
    EXPECT_FLOAT_EQ(50, stack->getSize().width_);   // it takes its room as before
    popup->wants = {90, 30};
    popup->setVisibility(true);
    (void)stack->layout(c);
    (void)stack->layout(c);
    EXPECT_EQ(3, popup->layouts);
    EXPECT_FLOAT_EQ(90, popup->getSize().width_);
    popup->wants = {70, 30};
    popup->setVisibility(false);
    (void)stack->layout(c);
    EXPECT_FLOAT_EQ(70, popup->getSize().width_);
    (void)stack->layout({0, 60, 0, 600});            // less room: again
    EXPECT_FLOAT_EQ(60, popup->getSize().width_);
    EXPECT_EQ(5, popup->layouts);
}

namespace {
using fbx::xkit::Constraints;
std::shared_ptr<CountingNode> sized(float w, float h) {
    auto n = std::make_shared<CountingNode>();
    n->wants = {w, h};
    return n;
}
std::shared_ptr<fbx::xkit::RenderBox> button(std::shared_ptr<fbx::xkit::RenderNode> child) {
    auto b = std::make_shared<fbx::xkit::RenderBox>(100.0f, 40.0f);
    b->setButtonLayout(true);
    b->addChild(std::move(child));
    return b;
}
}  // namespace

TEST(ButtonLayout, ALabelKeepsOffTheEdgesUnlessToldOtherwise) {
    auto label = std::make_shared<fbx::xkit::RenderText>("Refresh", 14.0f);
    auto plain = button(label);
    (void)plain->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(label->getSize().width_ + 24, plain->getSize().width_);
    EXPECT_FLOAT_EQ(12, label->getOffset().x_);
    plain->setPadding(5);                                  // what the app asks for wins
    (void)plain->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(label->getSize().width_ + 10, plain->getSize().width_);
    auto clear = button(std::make_shared<fbx::xkit::RenderText>("Refresh", 14.0f));
    clear->setBackgroundColor({0, 0, 0, 0});               // no box to keep off
    (void)clear->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(label->getSize().width_, clear->getSize().width_);
    auto row = button(sized(50, 20));                      // not a label
    (void)row->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(50, row->getSize().width_);
}

TEST(BoxLayout, AContainersPaddingIsInsideIt) {
    // A Container (RenderBox(0, 0)) wraps its child: padded, the child sits past
    // the padding and the box grows by it on each side.
    auto child = sized(50, 20);
    auto box_ptr = std::make_shared<fbx::xkit::RenderBox>(0, 0);   // children need a shared owner
    auto& box = *box_ptr;
    box.addChild(child);
    (void)box.layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(50, box.getSize().width_);              // no padding: as before
    EXPECT_FLOAT_EQ(0, child->getOffset().x_);
    box.setPadding(12);
    (void)box.layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(74, box.getSize().width_);
    EXPECT_FLOAT_EQ(44, box.getSize().height_);
    EXPECT_FLOAT_EQ(12, child->getOffset().x_);
    EXPECT_FLOAT_EQ(12, child->getOffset().y_);

    // A fixed size stays fixed, with the child inset and given only the room inside.
    auto wide = sized(500, 20);
    auto fixed_ptr = std::make_shared<fbx::xkit::RenderBox>(0, 0);
    auto& fixed = *fixed_ptr;
    fixed.addChild(wide);
    fixed.setPadding(10);
    fixed.setFixedSize(200, 60);
    (void)fixed.layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(200, fixed.getSize().width_);
    EXPECT_FLOAT_EQ(60, fixed.getSize().height_);
    EXPECT_FLOAT_EQ(10, wide->getOffset().x_);
    EXPECT_LE(wide->getSize().width_, 180);
}

TEST(TextLayout, PaddingTakesRoom) {
    fbx::xkit::RenderText bare("Notes", 14.0f), padded("Notes", 14.0f);
    padded.setPadding(12);
    (void)bare.layout({0, 800, 0, 600});
    (void)padded.layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(bare.getSize().width_ + 24, padded.getSize().width_);
    EXPECT_FLOAT_EQ(bare.getSize().height_ + 24, padded.getSize().height_);
}

TEST(FlexLayout, ACentredRowInACentredColumnIsCentredOnce) {
    auto row = std::make_shared<fbx::xkit::RenderFlexRow>();
    row->setMainAxisAlignment(fbx::xkit::MainAxisAlignment::Center);
    auto child = sized(100, 20);
    row->addChild(child);
    auto col = std::make_shared<fbx::xkit::RenderFlexColumn>();
    col->setCrossAxisAlignment(fbx::xkit::CrossAxisAlignment::Center);
    col->addChild(row);
    (void)col->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(350, row->getOffset().x_ + child->getOffset().x_);
}

TEST(FlexLayout, WidestIsNoWiderThanItsWidest) {
    auto col = std::make_shared<fbx::xkit::RenderFlexColumn>();
    col->setCrossAxisAlignment(fbx::xkit::CrossAxisAlignment::Widest);
    auto inner = std::make_shared<fbx::xkit::RenderFlexRow>();      // one that can be stretched
    inner->addChild(sized(40, 20));
    col->addChild(inner);
    col->addChild(sized(120, 20));
    const auto s = col->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(120, s.width_);
    EXPECT_FLOAT_EQ(120, inner->getSize().width_);
}

TEST(FlexLayout, AHiddenChildTakesNoRoomNorAGap) {
    auto col = std::make_shared<fbx::xkit::RenderFlexColumn>();
    col->setGap(10);
    auto card = sized(100, 68), page = sized(100, 300);
    col->addChild(card);
    col->addChild(page);
    card->setVisibility(false);
    auto s = col->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(300, s.height_);                       // not 68 + 10 + 300
    EXPECT_FLOAT_EQ(0, page->getOffset().y_);              // at the top, no band above it
    card->setVisibility(true);
    s = col->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(378, s.height_);
    EXPECT_FLOAT_EQ(78, page->getOffset().y_);
    auto row = std::make_shared<fbx::xkit::RenderFlexRow>();   // the same across
    auto a = sized(40, 20), b = sized(60, 20), c = sized(80, 20);
    for (const auto& n : {a, b, c}) row->addChild(n);
    row->setGap(8);
    b->setVisibility(false);
    s = row->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(128, s.width_);
    EXPECT_FLOAT_EQ(48, c->getOffset().x_);
}

TEST(FlexLayout, GrowingChildrenShareWhatTheirBasesLeave) {
    auto row = std::make_shared<fbx::xkit::RenderFlexRow>();
    auto a = sized(0, 20), b = sized(0, 20), c = sized(100, 20);
    a->setFlexBasis(200); a->setFlexGrow(3);
    b->setFlexBasis(100); b->setFlexGrow(1);
    for (const auto& n : {a, b, c}) row->addChild(n);
    (void)row->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(500, a->getSize().width_);             // 200 + 3/4 of the 400 left
    EXPECT_FLOAT_EQ(200, b->getSize().width_);
    EXPECT_FLOAT_EQ(700, c->getOffset().x_);
}

TEST(ListTile, AWideControlAtTheEndGetsItsRoom) {
    auto tile = std::make_shared<fbx::xkit::RenderListTile>();
    tile->setHasTitle(true);
    tile->setHasTrailing(true);
    auto title = sized(1000, 20), end = sized(90, 40);
    tile->addChild(title);
    tile->addChild(end);
    (void)tile->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(90, end->getSize().width_);
    EXPECT_FLOAT_EQ(694, end->getOffset().x_);             // 16 from the right
    EXPECT_LE(title->getOffset().x_ + title->getSize().width_, 694);
    end->wants = {30, 30};                                 // a small one sits where it did
    (void)tile->layout({0, 800, 0, 600});
    EXPECT_FLOAT_EQ(744, end->getOffset().x_);
}

// A list in a row (Wi-Fi networks, twelve of them) is inside it, however long, and what's at the end
// is by the title. What fills its place doesn't make the row endless.
TEST(ListTile, AListIsInsideItsRow) {
    auto tile = std::make_shared<fbx::xkit::RenderListTile>();
    tile->setHasTitle(true);
    tile->setHasSubtitle(true);
    tile->setHasTrailing(true);
    auto title = sized(100, 20), list = sized(200, 480), end = sized(90, 40);
    for (const auto& n : {title, list, end}) tile->addChild(n);
    const auto size = tile->layout({0, 800, 0, 5000});
    EXPECT_FLOAT_EQ(480, list->getSize().height_);
    EXPECT_LE(list->getOffset().y_ + 480, size.height_);
    EXPECT_FLOAT_EQ(8, end->getOffset().y_);
    list->wants = {200, 1e9f};
    EXPECT_FLOAT_EQ(436, tile->layout({0, 800, 0, 5000}).height_);
    list->wants = {200, 40};                               // a short one: the end's in the middle
    const float h = tile->layout({0, 800, 0, 5000}).height_;
    EXPECT_FLOAT_EQ((h - 40) / 2, end->getOffset().y_);
}

// ── Wrapping text (TextWidget::setWrap): a sentence on more lines, not past its place ──
namespace {
std::string joined(const std::vector<std::string>& lines, const char* between) {
    std::string all;
    for (const auto& l : lines) all += (all.empty() ? "" : between) + l;
    return all;
}
bool wholeUtf8(const std::string& s) {
    return s.empty() || ((static_cast<unsigned char>(s[0]) & 0xC0) != 0x80);
}
}  // namespace

TEST(TextLayout, AWrappingSentenceFitsItsWidth) {
    const std::string sentence = "Choose the folder your music is in, and all its songs are here.";
    fbx::xkit::RenderText one(sentence, 14.0f), wrapped(sentence, 14.0f);
    wrapped.setWrap(true);
    (void)one.layout({0, 200, 0, 600});
    (void)wrapped.layout({0, 200, 0, 600});
    EXPECT_TRUE(one.lines().empty());                 // (not asked to: one line, past its box)
    EXPECT_GT(one.drawnWidth(), 200);
    ASSERT_GE(wrapped.lines().size(), 2u);
    EXPECT_LE(wrapped.drawnWidth(), 200);
    EXPECT_EQ(sentence, joined(wrapped.lines(), " "));   // every word, in order, broken at spaces
    EXPECT_GT(wrapped.getSize().height_, one.getSize().height_ * 1.9f);
}

TEST(TextLayout, KoreanWrapsAtItsSpaces) {
    const std::string sentence = "음악이 있는 폴더를 고르면 모든 노래가 여기에 나옵니다. 이 앱은 그 폴더를 읽기만 합니다.";
    fbx::xkit::RenderText t(sentence, 14.0f);
    t.setWrap(true);
    (void)t.layout({0, 180, 0, 600});
    ASSERT_GE(t.lines().size(), 2u);
    EXPECT_LE(t.drawnWidth(), 180);
    EXPECT_EQ(sentence, joined(t.lines(), " "));
}

TEST(TextLayout, WhatFitsStaysOneLine) {
    fbx::xkit::RenderText plain("Select a message", 14.0f), wrapped("Select a message", 14.0f);
    wrapped.setWrap(true);
    (void)plain.layout({0, 800, 0, 600});
    (void)wrapped.layout({0, 800, 0, 600});
    EXPECT_TRUE(wrapped.lines().empty());
    EXPECT_FLOAT_EQ(plain.getSize().width_, wrapped.getSize().width_);
    EXPECT_FLOAT_EQ(plain.getSize().height_, wrapped.getSize().height_);
    (void)wrapped.layout({0, 1.0e9f, 0, 600});       // with no bound at all, too
    EXPECT_TRUE(wrapped.lines().empty());
}

TEST(TextLayout, AWordWiderThanTheLineIsCutBetweenLetters) {
    const std::string word = "가나다라마바사아자차카타파하가나다라마바사아자차카타파하";   // no spaces
    fbx::xkit::RenderText t(word, 14.0f);
    t.setWrap(true);
    (void)t.layout({0, 100, 0, 600});
    ASSERT_GE(t.lines().size(), 2u);
    EXPECT_LE(t.drawnWidth(), 100);
    EXPECT_EQ(word, joined(t.lines(), ""));
    for (const auto& l : t.lines()) EXPECT_TRUE(wholeUtf8(l)) << l;   // never inside a letter
}

TEST(TextLayout, InAColumnItWrapsToTheColumn) {
    auto col = std::make_shared<fbx::xkit::RenderFlexColumn>();
    col->setCrossAxisAlignment(fbx::xkit::CrossAxisAlignment::Stretch);
    auto t = std::make_shared<fbx::xkit::RenderText>("Choose the folder your videos are in to see them here.", 12.0f);
    t->setPadding(12);
    t->setWrap(true);
    col->addChild(t);
    (void)col->layout({0, 220, 0, 600});
    ASSERT_GE(t->lines().size(), 2u);
    EXPECT_LE(t->drawnWidth() + 24, 220);
    EXPECT_LE(t->getSize().width_, 220);
    // Wider again: back to one line.
    (void)col->layout({0, 900, 0, 600});
    EXPECT_TRUE(t->lines().empty());
}
