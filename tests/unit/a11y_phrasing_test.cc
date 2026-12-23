// Unit tests for screen-reader phrasing (pure logic).

#include "xkit/a11y_phrasing.h"
#include "xkit/translator.h"
#include <cctype>
#include <cstdlib>
#include <gtest/gtest.h>

using fbx::xkit::a11y::NodeDesc;
using fbx::xkit::a11y::describe;
using fbx::xkit::a11y::roleWord;

// ── roleWord ──────────────────────────────────────────────────────────────────

TEST(A11yPhrasing, RoleWordMappings) {
    EXPECT_EQ(roleWord("Button"), "button");
    EXPECT_EQ(roleWord("TextInput"), "text field");
    EXPECT_EQ(roleWord("Radio"), "radio button");
    EXPECT_EQ(roleWord("Switch"), "switch");
    EXPECT_EQ(roleWord("TextArea"), "text area");
}

TEST(A11yPhrasing, ACaptionsIconGoesUnsaid) {
    EXPECT_EQ(describe(NodeDesc{.role = "Button", .label = "↻ Refresh"}), "Refresh, button");
    EXPECT_EQ(describe(NodeDesc{.role = "Button", .label = "+ New Note"}), "New Note, button");
    EXPECT_EQ(describe(NodeDesc{.role = "Button", .label = "✏  Compose"}), "Compose, button");
}

TEST(A11yPhrasing, SymbolsThatAreTheCaptionStay) {
    EXPECT_EQ(describe(NodeDesc{.role = "Button", .label = "−"}), "−, button");
    EXPECT_EQ(describe(NodeDesc{.role = "Label", .label = "(empty)"}), "(empty)");
    EXPECT_EQ(describe(NodeDesc{.role = "Button", .label = "1×"}), "1×, button");
}

TEST(A11yPhrasing, AnUnnamedTextAreaIsSaidOnce) {
    EXPECT_EQ(describe(NodeDesc{.role = "TextArea"}), "text area");
}

TEST(A11yPhrasing, StructuralRolesHaveNoRoleWord) {
    EXPECT_EQ(roleWord("Label"), "");
    EXPECT_EQ(roleWord("Container"), "");
    EXPECT_EQ(roleWord(""), "");
}

TEST(A11yPhrasing, UnknownRoleLowercased) {
    EXPECT_EQ(roleWord("Spinner"), "spinner");
}

// ── describe: basic label + role ──────────────────────────────────────────────

TEST(A11yPhrasing, ButtonLabelThenRole) {
    EXPECT_EQ(describe({.role = "Button", .label = "Save"}), "Save, button");
}

TEST(A11yPhrasing, StaticLabelSpokenAlone) {
    EXPECT_EQ(describe({.role = "Label", .label = "Welcome"}), "Welcome");
}

TEST(A11yPhrasing, ControlWithNoLabelSpeaksRoleAlone) {
    EXPECT_EQ(describe({.role = "Button"}), "button");
}

// ── describe: state ───────────────────────────────────────────────────────────

TEST(A11yPhrasing, CheckboxChecked) {
    EXPECT_EQ(describe({.role = "Checkbox", .label = "Accept", .checked = 1}),
              "Accept, checkbox, checked");
}

TEST(A11yPhrasing, CheckboxUncheckedNaIsSilent) {
    // checked == -1 (n/a) omits state entirely.
    EXPECT_EQ(describe({.role = "Checkbox", .label = "Accept"}),
              "Accept, checkbox");
    EXPECT_EQ(describe({.role = "Checkbox", .label = "Accept", .checked = 0}),
              "Accept, checkbox, unchecked");
}

TEST(A11yPhrasing, SwitchOnOff) {
    EXPECT_EQ(describe({.role = "Switch", .label = "Wi-Fi", .checked = 1}),
              "Wi-Fi, switch, on");
    EXPECT_EQ(describe({.role = "Switch", .label = "Wi-Fi", .checked = 0}),
              "Wi-Fi, switch, off");
}

TEST(A11yPhrasing, RadioSelected) {
    EXPECT_EQ(describe({.role = "Radio", .label = "Medium", .checked = 1}),
              "Medium, radio button, selected");
    EXPECT_EQ(describe({.role = "Radio", .label = "Medium", .checked = 0}),
              "Medium, radio button, not selected");
}

// ── describe: text field value ────────────────────────────────────────────────

TEST(A11yPhrasing, TextFieldBlank) {
    EXPECT_EQ(describe({.role = "TextInput", .label = "Email"}),
              "Email, text field, blank");
}

TEST(A11yPhrasing, TextFieldWithValue) {
    EXPECT_EQ(describe({.role = "TextInput", .label = "Email", .value = "a@b.co"}),
              "Email, text field, a@b.co");
}

TEST(A11yPhrasing, SliderValue) {
    EXPECT_EQ(describe({.role = "Slider", .label = "Volume", .value = "60%"}),
              "Volume, slider, 60%");
}

// ── describe: disabled + set position ─────────────────────────────────────────

TEST(A11yPhrasing, Disabled) {
    EXPECT_EQ(describe({.role = "Button", .label = "Reply", .disabled = true}),
              "Reply, button, dimmed");
}

TEST(A11yPhrasing, SetPosition) {
    EXPECT_EQ(describe({.role = "ListItem", .label = "Inbox", .pos = 3, .setsize = 7}),
              "Inbox, list item, 3 of 7");
}

TEST(A11yPhrasing, PartialSetPositionOmitted) {
    // pos without setsize (or vice versa) is not spoken.
    EXPECT_EQ(describe({.role = "ListItem", .label = "Inbox", .pos = 3}),
              "Inbox, list item");
}

TEST(A11yPhrasing, EverythingTogether) {
    EXPECT_EQ(describe({.role = "Switch", .label = "Bluetooth", .checked = 0,
                        .disabled = true, .pos = 2, .setsize = 4}),
              "Bluetooth, switch, off, dimmed, 2 of 4");
}

// ── In Korean ─────────────────────────────────────────────────────────────────

// The role and state words are the desktop's language too, from the real
// catalog: a Korean label followed by "button" in English is half a sentence.
struct A11yPhrasingKorean : ::testing::Test {
    void SetUp() override {
        const char* dir = std::getenv("FBX_XKIT_LOCALE_SRC");
        ASSERT_NE(dir, nullptr);
        fbx::xkit::Translator::global().setLocale("ko_KR.UTF-8", dir);
        ASSERT_EQ(fbx::xkit::Translator::global().language(), "ko");
    }
    void TearDown() override { fbx::xkit::Translator::global().setLocale("C"); }
};

TEST_F(A11yPhrasingKorean, RoleWordsAreKorean) {
    EXPECT_EQ(describe({.role = "Button", .label = "저장"}), "저장, 버튼");
    EXPECT_EQ(describe({.role = "TextInput", .label = "받는 사람"}), "받는 사람, 텍스트 필드, 비어 있음");
    EXPECT_EQ(describe({.role = "Checkbox", .label = "기억", .checked = 1}), "기억, 체크박스, 선택됨");
    EXPECT_EQ(describe({.role = "Radio", .label = "밝게", .checked = 0}), "밝게, 라디오 버튼, 선택 안 됨");
}

TEST_F(A11yPhrasingKorean, StateAndPositionAreKorean) {
    EXPECT_EQ(describe({.role = "Switch", .label = "블루투스", .checked = 0,
                        .disabled = true, .pos = 2, .setsize = 4}),
              "블루투스, 스위치, 꺼짐, 흐리게 표시됨, 4 중 2");
}

TEST_F(A11yPhrasingKorean, EveryRoleHasAKoreanWord) {
    for (const char* role : {"Button", "TextInput", "TextArea", "Checkbox", "Switch",
                             "Slider", "Radio", "Image", "ListItem"}) {
        const std::string w = roleWord(role);
        EXPECT_FALSE(w.empty()) << role;
        for (unsigned char c : w) EXPECT_FALSE(c < 0x80 && std::isalpha(c)) << role << ": " << w;
    }
}

TEST(A11yPhrasing, AnIconInTheMiddleGoesUnsaid) {
    // (U+10F824, one of the private-use icons: the eject mark after a size)
    EXPECT_EQ(describe({.role = "Button", .label = "da0, 0 B \xF4\x8F\xA0\xA4, SD Card Reader"}),
              "da0, 0 B, SD Card Reader, button");
    EXPECT_EQ(describe({.role = "Button", .label = "Eject \xEE\x80\x81"}), "Eject, button");
}

TEST(A11yPhrasing, ADropdownNamedByItsChoiceSaysItOnce) {
    EXPECT_EQ(describe({.role = "Dropdown", .label = "Fit width", .value = "Fit width"}),
              "Fit width, dropdown");
    EXPECT_EQ(describe({.role = "Dropdown", .label = "Zoom", .value = "Fit width"}),
              "Zoom, dropdown, Fit width");
}

TEST(A11yPhrasing, StaticTextIsSpokenBare) {
    EXPECT_EQ(describe({.role = "StaticText", .label = "Assistant"}), "Assistant");
}
