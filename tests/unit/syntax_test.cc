// Tests for the syntax colours (xkit/syntax.h): which pieces get which style, what
// carries over to the next line, and that no input breaks the rules the field
// relies on.
#include "xkit/syntax.h"
#include <gtest/gtest.h>
#include <random>
#include <string>

using namespace fbx::xkit;
using syntax::Language;

namespace {
// The text with each coloured piece as {k:piece}; lines joined back with '\n'.
std::string show(Language l, const std::string& text) {
    std::string out;
    uint32_t state = 0;
    for (std::size_t b = 0;;) {
        const std::size_t nl = text.find('\n', b);
        const std::string line = text.substr(b, nl == std::string::npos ? nl : nl - b);
        std::vector<TextSpan> spans;
        state = syntax::colour(l, state, line, spans);
        std::size_t at = 0;
        for (const auto& s : spans) {
            out += line.substr(at, s.begin - at) + "{" + "pktsncm"[static_cast<int>(s.style)] + ":" + line.substr(s.begin, s.end - s.begin) + "}";
            at = s.end;
        }
        out += line.substr(at);
        if (nl == std::string::npos) return out;
        out += '\n';
        b = nl + 1;
    }
}
}  // namespace

TEST(Syntax, LanguageByNameOrFirstLine) {
    EXPECT_EQ(Language::C, syntax::languageOf("/a/b/main.CC"));
    EXPECT_EQ(Language::Python, syntax::languageOf("x.py"));
    EXPECT_EQ(Language::Shell, syntax::languageOf("configure", "#!/bin/sh\necho"));
    EXPECT_EQ(Language::Python, syntax::languageOf("tool", "#!/usr/bin/env python3\n"));
    EXPECT_EQ(Language::None, syntax::languageOf("notes.txt", "c is a letter"));
    EXPECT_EQ(Language::None, syntax::languageOf("dir.py/readme"));
}

TEST(Syntax, C) {
    EXPECT_EQ("{m:#include} {s:<vector>}", show(Language::C, "#include <vector>"));
    EXPECT_EQ("{k:return} x + {n:0x1F}; {c:// why}", show(Language::C, "return x + 0x1F; // why"));
    EXPECT_EQ("{t:int} returned = {s:\"a \\\" b\"};", show(Language::C, "int returned = \"a \\\" b\";"));
    EXPECT_EQ("a {c:/* one}\n{c:two */} {k:if}", show(Language::C, "a /* one\ntwo */ if"));
    EXPECT_EQ("{s:R\"(if}\n{s:x)\"};", show(Language::C, "R\"(if\nx)\";"));
}

TEST(Syntax, Python) {
    EXPECT_EQ("{m:@cache}\n{k:def} f({t:self}): {c:# it's}", show(Language::Python, "@cache\ndef f(self): # it's"));
    EXPECT_EQ("x = {s:\"\"\"if}\n{s:end\"\"\"} {k:or} {n:1}", show(Language::Python, "x = \"\"\"if\nend\"\"\" or 1"));
}

TEST(Syntax, Shell) {
    EXPECT_EQ("{k:if} [ {n:$x} = {s:\"a\"} ]; {k:then} {t:NAME}={s:'b'} {c:# don't}",
              show(Language::Shell, "if [ $x = \"a\" ]; then NAME='b' # don't"));
    EXPECT_EQ("{t:cat} << {m:EOF}\n{s:don't if}\n{m:EOF}\n{k:fi}", show(Language::Shell, "cat << EOF\ndon't if\nEOF\nfi"));
    EXPECT_EQ("foo.sh --if", show(Language::Shell, "foo.sh --if"));
}

TEST(Syntax, JsonMarkdownCssHtml) {
    EXPECT_EQ("{{t:\"a\"}: [{n:-1.5e3}, {s:\"b\"}, {k:true}]}", show(Language::Json, "{\"a\": [-1.5e3, \"b\", true]}"));
    EXPECT_EQ("{k:# Title}\n{m:-} a {s:`code`} {t:[l]}{c:(u)}\n{m:```c}\n{s:if}\n{m:```}\nend",
              show(Language::Markdown, "# Title\n- a `code` [l](u)\n```c\nif\n```\nend"));
    EXPECT_EQ("{k:h1}, {k:.big} { {t:color}: {n:#fff}; {t:margin}: {n:2px} }", show(Language::Css, "h1, .big { color: #fff; margin: 2px }"));
    EXPECT_EQ("{k:<a} {t:href}={s:\"x>y\"}{k:>}if {n:&amp;}{k:</a}{k:>}", show(Language::Html, "<a href=\"x>y\">if &amp;</a>"));
    EXPECT_EQ("{k:<script}{k:>}{k:let} a;\n{c:/* x}\n{c:*/}{k:</script}{k:>}let", show(Language::Html, "<script>let a;\n/* x\n*/</script>let"));
    EXPECT_EQ("{k:<p} {t:title}={s:\"a}\n{s:b\"}{k:>}", show(Language::Html, "<p title=\"a\nb\">"));
}

TEST(Syntax, AnythingIsSafeAndNoCharacterIsCutInTwo) {
    std::mt19937 r(7);
    const std::string bits[] = {"\"", "'", "`", "\\", "/*", "*/", "//", "<", ">", "</script", "<script>", "<style>", "<<", "EOF", "#", "-", "$",
                                "{", "}", ":", "@", "한글", "é", "a", "1", ".", " ", "\t", "'''", "\"\"\"", "```", "[", "](", ")", "&", ";", "R\"(", "\xff", "<!--", "-->"};
    for (int l = 0; l <= static_cast<int>(Language::Css); ++l)
        for (int n = 0; n < 3000; ++n) {
            uint32_t state = 0;
            for (int line = 0; line < 4; ++line) {
                std::string s;
                for (unsigned k = r() % 12; k > 0; --k) s += bits[r() % std::size(bits)];
                std::vector<TextSpan> spans;
                state = syntax::colour(static_cast<Language>(l), state, s, spans);
                uint32_t at = 0;
                for (const auto& sp : spans) {
                    ASSERT_LE(at, sp.begin) << s;
                    ASSERT_LT(sp.begin, sp.end) << s;
                    ASSERT_LE(sp.end, s.size()) << s;
                    for (uint32_t edge : {sp.begin, sp.end})
                        if (edge < s.size()) ASSERT_NE(0x80, static_cast<unsigned char>(s[edge]) & 0xC0) << s << " cut at " << edge;
                    at = sp.end;
                }
            }
        }
}
