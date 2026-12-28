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
    EXPECT_EQ(Language::Meson, syntax::languageOf("a/meson.build"));
    EXPECT_EQ(Language::Make, syntax::languageOf("GNUmakefile"));
    EXPECT_EQ(Language::Toml, syntax::languageOf("Cargo.toml"));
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

TEST(Syntax, CppInFull) {
    EXPECT_EQ("{t:int} n = {n:1'000'000} + {n:0xFF'FFu} + {n:1.5e-3f} - {n:0x1p-2} + {n:.5}, c = {s:'\\''};",
              show(Language::C, "int n = 1'000'000 + 0xFF'FFu + 1.5e-3f - 0x1p-2 + .5, c = '\\'';"));
    EXPECT_EQ("{n:0xE}+{n:1}", show(Language::C, "0xE+1"));                       // (a sum, not an exponent)
    EXPECT_EQ("{m:[[nodiscard]]} {t:bool} ok(a[b[{n:0}]]);", show(Language::C, "[[nodiscard]] bool ok(a[b[0]]);"));
    EXPECT_EQ("std::{t:vector}<{t:Widget}*> list; w.Show(); kMost = MAX; {t:time_t} at; {t:T} t;",
              show(Language::C, "std::vector<Widget*> list; w.Show(); kMost = MAX; time_t at; T t;"));
    EXPECT_EQ("{k:enum} {k:class} {t:colour} : {t:uint8_t} { red }; {k:struct} {t:stat} st; {k:struct} { {t:int} a; } b;",
              show(Language::C, "enum class colour : uint8_t { red }; struct stat st; struct { int a; } b;"));
    EXPECT_EQ("{k:template} <{k:class}> {t:void} f(); {k:class} {m:[[x]]} {t:foo};", show(Language::C, "template <class> void f(); class [[x]] foo;"));
    // Strings: their kinds, their endings, and the ones that go on.
    EXPECT_EQ("{s:u8\"a\"sv} {s:L'x'} {s:\"b\"_s} lx", show(Language::C, "u8\"a\"sv L'x' \"b\"_s lx"));
    EXPECT_EQ("{s:R\"sql(a )\" b}\n{s:)sq\" (c)}\n{s:x)sql\"} + {n:1}", show(Language::C, "R\"sql(a )\" b\n)sq\" (c)\nx)sql\" + 1"));
    EXPECT_EQ("{s:\"a \\}\n{s:b\"} {k:if}\n{c:// why \\}\n{c:int}\n{t:int}", show(Language::C, "\"a \\\nb\" if\n// why \\\nint\nint"));
    EXPECT_EQ("{s:\"open}\n{t:int}", show(Language::C, "\"open\nint"));             // (one left open colours its own line only)
    EXPECT_EQ("{m:#error} {s:don't}\n{t:int}", show(Language::C, "#error don't\nint"));
    EXPECT_EQ("{k:import} std;\n{t:int} import = {n:1}; import(x);", show(Language::C, "import std;\nint import = 1; import(x);"));
}

TEST(Syntax, JavaScript) {
    EXPECT_EQ("{k:const} a = {s:`x}\n{s:y`} + {n:1}; {c:/* b}\n{c:*/} {t:Math}.PI", show(Language::JavaScript, "const a = `x\ny` + 1; /* b\n*/ Math.PI"));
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

TEST(Syntax, RustAndGo) {
    EXPECT_EQ("{m:#[test]}\n{k:fn} f<{m:'a}>(x: &{m:'a} {t:str}) { {t:println!}({s:\"{}\"}, {s:'x'}); }",
              show(Language::Rust, "#[test]\nfn f<'a>(x: &'a str) { println!(\"{}\", 'x'); }"));
    EXPECT_EQ("{k:for} i {k:in} {n:0}..{n:10} {c:/* a}\n{c:b */} a != {n:1.5}", show(Language::Rust, "for i in 0..10 /* a\nb */ a != 1.5"));
    EXPECT_EQ("{s:r#\"if \"}\n{s:x\"#};", show(Language::Rust, "r#\"if \"\nx\"#;"));
    EXPECT_EQ("{k:func} f() {t:error} { {k:return} {s:`a}\n{s:\\`} } {c:// end}", show(Language::Go, "func f() error { return `a\n\\` } // end"));
}

TEST(Syntax, MesonTomlYamlMake) {
    EXPECT_EQ("{t:project}({s:'a'}, {s:'cpp'})  {c:# why}\n{k:if} x.{t:found}() {k:and} n == {n:3}\n{s:'''if}\n{s:it's'''}",
              show(Language::Meson, "project('a', 'cpp')  # why\nif x.found() and n == 3\n'''if\nit's'''"));
    EXPECT_EQ("{m:[a.b]} {c:# c}\n{t:name} = {s:\"x # y\"}\n{t:on} = {k:true}\n{t:at} = {n:2026-12-28}",
              show(Language::Toml, "[a.b] # c\nname = \"x # y\"\non = true\nat = 2026-12-28"));
    EXPECT_EQ("{m:-} {t:name}: Build it {c:# c}\n  {t:run}: {m:|}\n    {s:make: all}\n\n  {t:on}: [{k:true}, {n:12}, a:b, {s:\"c\"}]",
              show(Language::Yaml, "- name: Build it # c\n  run: |\n    make: all\n\n  on: [true, 12, a:b, \"c\"]"));
    EXPECT_EQ("{t:CC} ?= cc {c:# c}\n{k:all}: {n:$(OBJ:.c=.o)} x\n\t{t:echo} {s:\"$@\"}\n{m:.PHONY}: all\n{k:.if} {n:${A}}",
              show(Language::Make, "CC ?= cc # c\nall: $(OBJ:.c=.o) x\n\techo \"$@\"\n.PHONY: all\n.if ${A}"));
}

TEST(Syntax, AnythingIsSafeAndNoCharacterIsCutInTwo) {
    std::mt19937 r(7);
    const std::string bits[] = {"\"", "'", "`", "\\", "/*", "*/", "//", "<", ">", "</script", "<script>", "<style>", "<<", "EOF", "#", "-", "$",
                                "{", "}", ":", "@", "한글", "é", "a", "1", ".", " ", "\t", "'''", "\"\"\"", "```", "[", "](", ")", "&", ";", "R\"(", "R\"ab(", ")ab\"", "u8", "[[", "]]", "std::", "r#\"", "#[", "|", "=", ".if", ",", "$(", "- ", "---", "\xff", "<!--", "-->"};
    for (int l = 0; l <= static_cast<int>(Language::Make); ++l)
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
