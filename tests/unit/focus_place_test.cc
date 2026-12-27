#include <gtest/gtest.h>

#include "xkit/focus_place.h"

using namespace fbx::xkit::focus_place;

namespace {
Stop at(const char* label, float y, float x = 0) { return {"Button", label, x, y, 100, 20}; }
const std::vector<Stop> kList{at("Search", 0), at("Ann", 30), at("Bob", 60), at("Cid", 90), at("Add", 120)};
}  // namespace

TEST(FocusPlace, AListMadeAnewIsTheSamePage) {
    EXPECT_TRUE(samePage(kList, 2, kList));
    EXPECT_TRUE(samePage(kList, 2, {at("Search", 0), at("Ann", 30), at("Cid", 60), at("Add", 90)}));
}

TEST(FocusPlace, AnotherPageIsNot) {
    EXPECT_FALSE(samePage(kList, 2, {at("Back", 0), at("Name", 30), at("Save", 60)}));
    EXPECT_FALSE(samePage(kList, 2, {}));
    // Only what had the keyboard is on both ("Next"): nothing says it's the same page.
    EXPECT_FALSE(samePage({at("Next", 0)}, 0, {at("Next", 0), at("Back", 30)}));
}

TEST(FocusPlace, TheSameNameWinsWhereverItWent) {
    EXPECT_EQ(same(at("Bob", 60), {at("Ann", 30), at("Zoe", 60), at("Bob", 90)}), 2u);
    EXPECT_EQ(same(at("Bob", 60), {at("Ann", 30), at("Zoe", 60)}), std::nullopt);
}

TEST(FocusPlace, OfSeveralOfOneNameTheNearest) {
    EXPECT_EQ(same(at("Remove", 60), {at("Remove", 0), at("Remove", 65), at("Remove", 120)}), 1u);
}

TEST(FocusPlace, OfAnotherKindIsNotTheSame) {
    EXPECT_EQ(same(at("Name", 0), {{"TextInput", "Name", 0, 0, 100, 20}}), std::nullopt);
}

TEST(FocusPlace, WhatTookItsPlace) {
    EXPECT_EQ(nearest(at("Bob", 60), {at("Ann", 30), at("Cid", 60), at("Add", 90)}), 1u);
    EXPECT_EQ(nearest(at("Add", 120), {at("Ann", 30), at("Cid", 60)}), 1u);   // (the last went: the one before)
    EXPECT_EQ(nearest(at("Add", 120), {}), std::nullopt);
}
