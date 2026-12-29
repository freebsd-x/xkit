// Unit tests for the i18n message-catalog Translator (pure logic).

#include "xkit/translator.h"
#include "xkit/local_time.h"
#include "xkit/clock_text.h"
#include <cstdlib>
#include <set>
#include <sstream>
#include <gtest/gtest.h>
#include <fstream>
#include <map>
#include <cstdio>

using fbx::xkit::Translator;
using fbx::xkit::clockFrom;
using fbx::xkit::clockTextIn;

// ── languageOf ────────────────────────────────────────────────────────────────

TEST(TranslatorTest, LanguageOfExtractsSubtag) {
    EXPECT_EQ(Translator::languageOf("fr_FR.UTF-8"), "fr");
    EXPECT_EQ(Translator::languageOf("de_DE"), "de");
    EXPECT_EQ(Translator::languageOf("ja"), "ja");
    EXPECT_EQ(Translator::languageOf("en_US.UTF-8@euro"), "en");
    EXPECT_EQ(Translator::languageOf(""), "");
}

// ── parseCatalog ──────────────────────────────────────────────────────────────

TEST(TranslatorTest, ParsesKeyValues) {
    auto m = Translator::parseCatalog("greeting=Bonjour\nbye=Au revoir\n");
    EXPECT_EQ(m.at("greeting"), "Bonjour");
    EXPECT_EQ(m.at("bye"), "Au revoir");
}

TEST(TranslatorTest, IgnoresBlanksAndComments) {
    auto m = Translator::parseCatalog("# a comment\n\n  \nkey=val\n# another\n");
    EXPECT_EQ(m.size(), 1u);
    EXPECT_EQ(m.at("key"), "val");
}

TEST(TranslatorTest, TrimsAndAllowsEqualsInValue) {
    auto m = Translator::parseCatalog("  spaced  =  a = b  \n");
    EXPECT_EQ(m.at("spaced"), "a = b");   // key/value trimmed; '=' kept in value
}

TEST(TranslatorTest, UnescapesNewline) {
    auto m = Translator::parseCatalog("multi=line1\\nline2\n");
    EXPECT_EQ(m.at("multi"), "line1\nline2");
}

TEST(TranslatorTest, LastLineWithoutNewline) {
    auto m = Translator::parseCatalog("a=1\nb=2");
    EXPECT_EQ(m.at("b"), "2");
}

// ── tr() lookup + fallback ────────────────────────────────────────────────────

TEST(TranslatorTest, TrReturnsTranslationWhenPresent) {
    Translator t;
    t.loadFromText("save=Enregistrer\n");
    EXPECT_EQ(t.tr("save", "Save"), "Enregistrer");
}

TEST(TranslatorTest, TrFallsBackToProvidedText) {
    Translator t;
    t.loadFromText("save=Enregistrer\n");
    EXPECT_EQ(t.tr("open", "Open"), "Open");    // key absent → fallback
}

TEST(TranslatorTest, TrFallsBackToKeyWhenNoFallback) {
    Translator t;
    EXPECT_EQ(t.tr("missing.key"), "missing.key");
}

// ── setLocale ─────────────────────────────────────────────────────────────────

TEST(TranslatorTest, EnglishLocaleUsesFallbacks) {
    Translator t;
    t.loadFromText("save=SHOULD_NOT_SURVIVE\n");
    t.setLocale("en_US.UTF-8");                 // clears catalog
    EXPECT_EQ(t.language(), "en");
    EXPECT_EQ(t.tr("save", "Save"), "Save");
}

TEST(TranslatorTest, PosixAndEmptyLocaleClearCatalog) {
    Translator t;
    t.loadFromText("k=v\n");
    t.setLocale("C");
    EXPECT_EQ(t.tr("k", "K"), "K");
    t.loadFromText("k=v\n");
    t.setLocale("");
    EXPECT_EQ(t.tr("k", "K"), "K");
}

TEST(TranslatorTest, MissingCatalogFileLeavesFallbacks) {
    Translator t;
    t.setLocale("xx_XX.UTF-8", "/nonexistent/dir");   // no file → fallbacks, no crash
    EXPECT_EQ(t.language(), "xx");
    EXPECT_EQ(t.tr("hello", "Hello"), "Hello");
}

TEST(TranslatorTest, LoadsCatalogFromDir) {
    // Write a temp catalog and load it via setLocale.
    std::string dir = "/tmp";
    std::string path = dir + "/zz.lang";
    { std::ofstream f(path); f << "hello=ZZ-HELLO\n"; }
    Translator t;
    t.setLocale("zz_ZZ.UTF-8", dir);
    EXPECT_EQ(t.tr("hello", "Hello"), "ZZ-HELLO");
    ::remove(path.c_str());
}

// ── The desktop's words ───────────────────────────────────────────────────────

TEST(TranslatorTest, EnglishWordsAreTheirOwnKeys) {
    Translator t;
    t.loadFromText("Settings=설정\nOn until {0}={0}까지 켜짐\nTwo\\nlines=두\\n줄\n");
    EXPECT_EQ(t.tr("Settings"), "설정");
    EXPECT_EQ(t.tr("Wi-Fi"), "Wi-Fi");                       // not there: English
    EXPECT_EQ(t.tr("Two\nlines"), "두\n줄");
}

TEST(TranslatorTest, AnEqualsSignInAKey) {
    auto m = Translator::parseCatalog("a \\= b=가 = 나\n");
    EXPECT_EQ(m.at("a = b"), "가 = 나");
}

TEST(TranslatorTest, FillPutsValuesInTheirPlaces) {
    EXPECT_EQ(Translator::fill("In {0} minutes", {"5"}), "In 5 minutes");
    EXPECT_EQ(Translator::fill("{1}의 {0}", {"배터리", "마우스"}), "마우스의 배터리");
    EXPECT_EQ(Translator::fill("{} of {}", {"3", "7"}), "3 of 7");
    EXPECT_EQ(Translator::fill("{5} {x} {", {"a"}), "{5} {x} {");   // nothing to put: left
}

TEST(TranslatorTest, TheDesktopsCatalogIsFound) {
    // As a program in a build folder of the workspace finds it.
    const char* dir = std::getenv("FBX_XKIT_LOCALE_SRC");
    if (!dir) GTEST_SKIP() << "FBX_XKIT_LOCALE_SRC not set";
    Translator t;
    t.setLocale("ko_KR.UTF-8", dir);
    EXPECT_EQ(t.language(), "ko");
    EXPECT_EQ(t.tr("Settings"), "설정");
}

TEST(TranslatorTest, EveryTranslationKeepsItsPlaces) {
    // Each {0}, {1} of a key is in its translation, and nothing else of the kind.
    const char* dir = std::getenv("FBX_XKIT_LOCALE_SRC");
    if (!dir) GTEST_SKIP() << "FBX_XKIT_LOCALE_SRC not set";
    std::ifstream f(std::string(dir) + "/ko.lang");
    ASSERT_TRUE(f.is_open());
    std::stringstream s;
    s << f.rdbuf();
    const auto places = [](const std::string& x) {
        std::multiset<std::string> p;
        for (size_t i = x.find('{'); i != std::string::npos; i = x.find('{', i + 1))
            if (const size_t c = x.find('}', i); c != std::string::npos && c - i <= 3) p.insert(x.substr(i, c - i + 1));
        return p;
    };
    const auto all = Translator::parseCatalog(s.str());
    EXPECT_GT(all.size(), 50u);
    for (const auto& [key, ko] : all) {
        EXPECT_EQ(places(key), places(ko)) << key << " = " << ko;
        EXPECT_FALSE(ko.empty()) << key;
    }
}

TEST(TranslatorTest, EachWordIsInTheCatalogOnce) {
    // A key twice: only one of its translations would be used, and which isn't clear.
    const char* dir = std::getenv("FBX_XKIT_LOCALE_SRC");
    if (!dir) GTEST_SKIP() << "FBX_XKIT_LOCALE_SRC not set";
    std::ifstream f(std::string(dir) + "/ko.lang");
    ASSERT_TRUE(f.is_open());
    std::map<std::string, int> seen;
    for (std::string line; std::getline(f, line);) {
        if (line.empty() || line[0] == '#') continue;
        size_t eq = 0;
        while ((eq = line.find('=', eq)) != std::string::npos && eq > 0 && line[eq - 1] == '\\') ++eq;
        if (eq != std::string::npos) ++seen[line.substr(0, eq)];
    }
    for (const auto& [key, n] : seen) EXPECT_EQ(n, 1) << key;
}

// ── Times and days ────────────────────────────────────────────────────────────

TEST(LocalTimeTest, EnglishAsEachPlaceHadItKoreanInKoreanOrder) {
    std::tm tm{};
    tm.tm_year = 2026 - 1900, tm.tm_mon = 11, tm.tm_mday = 22, tm.tm_wday = 2, tm.tm_hour = 18, tm.tm_min = 5;
    using namespace fbx::xkit;
    EXPECT_EQ(localTimeIn(false, tm, "%I:%M %p", kClock, true), "06:05 PM");
    EXPECT_EQ(localTimeIn(true, tm, "%I:%M %p", kClock, true), "오후 6:05");
    EXPECT_EQ(localTimeIn(true, tm, "%H:%M", kClock, false), "18:05");
    EXPECT_EQ(localTimeIn(false, tm, "%A, %B %-d, %Y", kYear | kMonthDay | kWeekday, true), "Tuesday, December 22, 2026");
    EXPECT_EQ(localTimeIn(true, tm, "%A, %B %-d, %Y", kYear | kMonthDay | kWeekday, true), "2026년 12월 22일 화요일");
    EXPECT_EQ(localTimeIn(true, tm, "", kMonthDay | kShortDay | kClock, true), "12월 22일 (화) 오후 6:05");
    tm.tm_hour = 0;
    EXPECT_EQ(localTimeIn(true, tm, "", kClock, true), "오전 12:05");
    tm.tm_hour = 12;
    EXPECT_EQ(localTimeIn(true, tm, "", kClock, true), "오후 12:05");
}

TEST(ClockText, TwelveHoursOrTwentyFour) {
    EXPECT_EQ(clockTextIn(false, 870, true), "2:30 PM");
    EXPECT_EQ(clockTextIn(true, 870, true), "오후 2:30");
    EXPECT_EQ(clockTextIn(true, 870, false), "14:30");
    EXPECT_EQ(clockTextIn(false, 5, true), "12:05 AM");
    EXPECT_EQ(clockTextIn(false, 720, true), "12:00 PM");
}

// What's shown is read back, and what's typed otherwise.
TEST(ClockText, ReadAsTyped) {
    for (int m = 0; m < 1440; ++m)
        for (const bool korean : {false, true})
            for (const bool h12 : {false, true}) ASSERT_EQ(clockFrom(clockTextIn(korean, m, h12)), m);
    for (const auto& [typed, m] : {std::pair{"9", 540}, {"9 30", 570}, {" 0730 ", 450}, {"730", 450}, {"2pm", 840}, {"2.30 p.m.", 870}, {"14:30 PM", 870}, {"12 am", 0}})
        EXPECT_EQ(clockFrom(typed), m) << typed;
    for (const char* no : {"", "pm", "24:00", "7:5", "7:60", "x", "12345", ":30", "1:2:3", "14:30 am", "-1"}) EXPECT_FALSE(clockFrom(no)) << no;
}

TEST(TranslatorTest, TheSameLanguageAgainKeepsTheCatalog) {
    // (A sandboxed app is told its language again, and can't open the file then.)
    const char* dir = std::getenv("FBX_XKIT_LOCALE_SRC");
    if (!dir) GTEST_SKIP() << "FBX_XKIT_LOCALE_SRC not set";
    Translator t;
    t.setLocale("ko_KR.UTF-8", dir);
    ::setenv("FBX_LOCALE_DIR", "/nonexistent", 1);
    t.setLocale("ko_KR.UTF-8");
    ::unsetenv("FBX_LOCALE_DIR");
    EXPECT_EQ(t.tr("Settings"), "설정");
}
