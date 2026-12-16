#pragma once
// syntax.h — colours for code, a line at a time, for MultilineTextInputWidget's
// setHighlighter(). Each language is one function from (what the line starts in, the
// line) to its coloured pieces and what the next line starts in. They look at
// spelling only: good enough to read by, never a parser, and they must never hang
// or read past a line whatever is in it.

#include "xkit/text_edit.h"
#include <array>
#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fbx::xkit::syntax {

enum class Language : uint8_t { None, C, JavaScript, Python, Shell, Json, Markdown, Html, Css };

[[nodiscard]] inline const char* nameOf(Language l) noexcept {
    switch (l) {
        case Language::C:          return "C/C++";
        case Language::JavaScript: return "JavaScript";
        case Language::Python:     return "Python";
        case Language::Shell:      return "Shell";
        case Language::Json:       return "JSON";
        case Language::Markdown:   return "Markdown";
        case Language::Html:       return "HTML";
        case Language::Css:        return "CSS";
        case Language::None:       break;
    }
    return "Plain text";
}

// By the file's name, else by its first line ("#!/bin/sh").
[[nodiscard]] inline Language languageOf(std::string_view name, std::string_view text = {}) {
    if (const auto slash = name.rfind('/'); slash != std::string_view::npos) name.remove_prefix(slash + 1);
    std::string ext;
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos) ext = name.substr(dot + 1);
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    struct Known { std::string_view ext; Language lang; };
    static constexpr Known known[] = {
        {"c", Language::C}, {"h", Language::C}, {"cc", Language::C}, {"cpp", Language::C}, {"cxx", Language::C},
        {"hh", Language::C}, {"hpp", Language::C}, {"hxx", Language::C}, {"m", Language::C}, {"mm", Language::C},
        {"js", Language::JavaScript}, {"mjs", Language::JavaScript}, {"ts", Language::JavaScript},
        {"py", Language::Python}, {"pyi", Language::Python},
        {"sh", Language::Shell}, {"bash", Language::Shell}, {"zsh", Language::Shell}, {"ksh", Language::Shell},
        {"shrc", Language::Shell}, {"profile", Language::Shell}, {"bashrc", Language::Shell}, {"zshrc", Language::Shell},
        {"json", Language::Json}, {"md", Language::Markdown}, {"markdown", Language::Markdown},
        {"html", Language::Html}, {"htm", Language::Html}, {"xml", Language::Html}, {"svg", Language::Html},
        {"css", Language::Css}};
    for (const Known& k : known) if (k.ext == ext) return k.lang;
    if (!text.starts_with("#!")) return Language::None;
    const std::string_view first = text.substr(0, text.find('\n'));
    if (first.find("python") != first.npos) return Language::Python;
    if (first.find("node") != first.npos) return Language::JavaScript;
    if (first.find("sh") != first.npos) return Language::Shell;
    return Language::None;
}

namespace detail {
using Spans = std::vector<TextSpan>;
using SV = std::string_view;

inline bool digit(char c) noexcept { return c >= '0' && c <= '9'; }
inline bool letter(char c) noexcept {   // (any byte of a non-ASCII character too: none is ever cut in two)
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || static_cast<unsigned char>(c) >= 0x80;
}
inline bool word(char c) noexcept { return letter(c) || digit(c); }
inline bool blank(char c) noexcept { return c == ' ' || c == '\t' || c == '\r'; }
inline std::size_t skipBlank(SV s, std::size_t i) noexcept { while (i < s.size() && blank(s[i])) ++i; return i; }
inline std::size_t wordEnd(SV s, std::size_t i) noexcept { while (i < s.size() && word(s[i])) ++i; return i; }
inline std::size_t numberEnd(SV s, std::size_t i) noexcept {
    while (i < s.size() && (word(s[i]) || s[i] == '.' || (s[i] == '\'' && i + 1 < s.size() && word(s[i + 1])))) ++i;
    return i;
}
inline void add(Spans& out, std::size_t b, std::size_t e, TextStyle st) {
    if (e > b) out.push_back({static_cast<uint32_t>(b), static_cast<uint32_t>(e), st});
}
// Past the closing quote `q` (a backslash hides what follows it); npos if it stays open.
inline std::size_t closeQuote(SV s, std::size_t i, char q) noexcept {
    for (; i < s.size(); ++i) {
        if (s[i] == '\\') { ++i; continue; }
        if (s[i] == q) return i + 1;
    }
    return SV::npos;
}
// Past the next `what` from i; npos if there's none.
inline std::size_t past(SV s, std::size_t i, SV what) noexcept {
    const std::size_t at = i <= s.size() ? s.find(what, i) : SV::npos;
    return at == SV::npos ? SV::npos : at + what.size();
}
template <std::size_t N>
bool oneOf(SV w, const std::array<SV, N>& sorted) noexcept { return std::binary_search(sorted.begin(), sorted.end(), w); }

template <std::size_t N>
constexpr std::array<SV, N> sorted(std::array<SV, N> a) { std::sort(a.begin(), a.end()); return a; }

inline constexpr auto kC = sorted(std::to_array<SV>({
    "alignas", "alignof", "asm", "break", "case", "catch", "class", "co_await", "co_return", "co_yield", "concept", "const",
    "const_cast", "consteval", "constexpr", "constinit", "continue", "decltype", "default", "delete", "do", "dynamic_cast",
    "else", "enum", "explicit", "export", "extern", "false", "final", "for", "friend", "goto", "if", "inline", "mutable",
    "namespace", "new", "noexcept", "nullptr", "operator", "override", "private", "protected", "public", "register",
    "reinterpret_cast", "requires", "restrict", "return", "sizeof", "static", "static_assert", "static_cast", "struct",
    "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union", "using",
    "virtual", "volatile", "while", "NULL"}));
inline constexpr auto kCTypes = sorted(std::to_array<SV>({
    "auto", "bool", "char", "char8_t", "char16_t", "char32_t", "double", "float", "int", "long", "short", "signed", "unsigned",
    "void", "wchar_t", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "intptr_t",
    "uintptr_t", "size_t", "ssize_t", "ptrdiff_t", "off_t", "FILE"}));
inline constexpr auto kJs = sorted(std::to_array<SV>({
    "as", "async", "await", "break", "case", "catch", "class", "const", "continue", "debugger", "default", "delete", "do",
    "else", "enum", "export", "extends", "false", "finally", "for", "from", "function", "get", "if", "implements", "import",
    "in", "instanceof", "interface", "let", "new", "null", "of", "private", "protected", "public", "readonly", "return",
    "set", "static", "super", "switch", "this", "throw", "true", "try", "type", "typeof", "undefined", "var", "void",
    "while", "with", "yield"}));
inline constexpr auto kJsTypes = sorted(std::to_array<SV>({
    "Array", "Boolean", "Date", "Error", "JSON", "Map", "Math", "Number", "Object", "Promise", "RegExp", "Set", "String",
    "Symbol", "any", "boolean", "console", "document", "number", "string", "unknown", "window"}));
inline constexpr auto kPython = sorted(std::to_array<SV>({
    "False", "None", "True", "and", "as", "assert", "async", "await", "break", "case", "class", "continue", "def", "del",
    "elif", "else", "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda", "match", "nonlocal",
    "not", "or", "pass", "raise", "return", "try", "while", "with", "yield"}));
inline constexpr auto kPythonTypes = sorted(std::to_array<SV>({
    "bool", "bytes", "dict", "enumerate", "float", "int", "len", "list", "object", "open", "print", "range", "self", "set",
    "str", "super", "tuple", "type", "zip"}));
inline constexpr auto kShell = sorted(std::to_array<SV>({
    "break", "case", "continue", "do", "done", "elif", "else", "esac", "exit", "export", "fi", "for", "function", "if", "in",
    "local", "readonly", "return", "select", "shift", "then", "trap", "unset", "until", "while"}));
inline constexpr auto kShellCommands = sorted(std::to_array<SV>({
    "alias", "cat", "cd", "chmod", "cp", "cut", "echo", "eval", "exec", "find", "grep", "kill", "ls", "mkdir", "mv", "printf",
    "pwd", "read", "rm", "sed", "set", "sort", "source", "sudo", "test", "xargs"}));

// C, C++ and JavaScript. 1: in /* */. 2: in a raw string, R"(…)". 3: in `…`.
inline uint32_t cLike(uint32_t state, SV s, Spans& out, bool js) {
    std::size_t i = 0;
    auto rest = [&](std::size_t from, std::size_t end, TextStyle st) {   // true: closed on this line
        add(out, from, std::min(end, s.size()), st);
        i = std::min(end, s.size());
        return end != SV::npos;
    };
    if (state == 1 && !rest(0, past(s, 0, "*/"), TextStyle::Comment)) return 1;
    if (state == 2 && !rest(0, past(s, 0, ")\""), TextStyle::String)) return 2;
    if (state == 3 && !rest(0, closeQuote(s, 0, '`'), TextStyle::String)) return 3;
    if (state == 0 && !js) {
        if (const std::size_t h = skipBlank(s, 0); h < s.size() && s[h] == '#') {
            const std::size_t e = wordEnd(s, skipBlank(s, h + 1));
            add(out, h, e, TextStyle::Meta);
            i = e;
            if (s.substr(h, e - h).ends_with("include"))
                if (const std::size_t f = skipBlank(s, e); f < s.size() && s[f] == '<' && s.find('>', f) != SV::npos)
                    (void)rest(f, s.find('>', f) + 1, TextStyle::String);
        }
    }
    while (i < s.size()) {
        const char c = s[i];
        const SV here = s.substr(i);
        if (here.starts_with("//")) { add(out, i, s.size(), TextStyle::Comment); return 0; }
        if (here.starts_with("/*")) { if (!rest(i, past(s, i + 2, "*/"), TextStyle::Comment)) return 1; continue; }
        if (js && c == '`') { if (!rest(i, closeQuote(s, i + 1, '`'), TextStyle::String)) return 3; continue; }
        if (!js && here.starts_with("R\"(")) { if (!rest(i, past(s, i + 3, ")\""), TextStyle::String)) return 2; continue; }
        if (c == '"' || c == '\'') { (void)rest(i, closeQuote(s, i + 1, c), TextStyle::String); continue; }
        if (digit(c) || (c == '.' && i + 1 < s.size() && digit(s[i + 1]))) { (void)rest(i, numberEnd(s, i), TextStyle::Number); continue; }
        if (letter(c)) {
            const std::size_t e = wordEnd(s, i);
            const SV w = s.substr(i, e - i);
            if (js ? oneOf(w, kJs) : oneOf(w, kC)) add(out, i, e, TextStyle::Keyword);
            else if (js ? oneOf(w, kJsTypes) : oneOf(w, kCTypes)) add(out, i, e, TextStyle::Type);
            i = e;
            continue;
        }
        ++i;
    }
    return 0;
}

// 1: in '''. 2: in """.
inline uint32_t python(uint32_t state, SV s, Spans& out) {
    std::size_t i = 0;
    if (state == 1 || state == 2) {
        const std::size_t e = past(s, 0, state == 1 ? "'''" : "\"\"\"");
        add(out, 0, std::min(e, s.size()), TextStyle::String);
        if (e == SV::npos) return state;
        i = e;
    } else if (const std::size_t a = skipBlank(s, 0); a < s.size() && s[a] == '@') {   // a decorator
        i = a + 1;
        while (i < s.size() && (word(s[i]) || s[i] == '.')) ++i;
        add(out, a, i, TextStyle::Meta);
    }
    while (i < s.size()) {
        const char c = s[i];
        if (c == '#') { add(out, i, s.size(), TextStyle::Comment); break; }
        if (c == '"' || c == '\'') {
            const SV three = c == '"' ? "\"\"\"" : "'''";
            const bool block = s.substr(i).starts_with(three);
            const std::size_t e = block ? past(s, i + 3, three) : closeQuote(s, i + 1, c);
            add(out, i, std::min(e, s.size()), TextStyle::String);
            if (e == SV::npos) return block ? (c == '"' ? 2u : 1u) : 0u;
            i = e;
            continue;
        }
        if (digit(c)) { const std::size_t e = numberEnd(s, i); add(out, i, e, TextStyle::Number); i = e; continue; }
        if (letter(c)) {
            const std::size_t e = wordEnd(s, i);
            const SV w = s.substr(i, e - i);
            if (oneOf(w, kPython)) add(out, i, e, TextStyle::Keyword);
            else if (oneOf(w, kPythonTypes)) add(out, i, e, TextStyle::Type);
            i = e;
            continue;
        }
        ++i;
    }
    return 0;
}

// 1: in '…'. 2: in "…". With the top bit: in a here-document, the rest a hash of
// the word that ends it.
inline constexpr uint32_t kHereDoc = 0x80000000u;
inline uint32_t hashOf(SV w) noexcept {
    uint32_t h = 2166136261u;
    for (char c : w) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    return h & ~kHereDoc;
}
inline uint32_t shell(uint32_t state, SV s, Spans& out) {
    if (state & kHereDoc) {
        SV w = s;
        while (!w.empty() && w.front() == '\t') w.remove_prefix(1);   // (<<- lets it be indented)
        const bool end = (kHereDoc | hashOf(w)) == state;
        add(out, 0, s.size(), end ? TextStyle::Meta : TextStyle::String);
        return end ? 0 : state;
    }
    std::size_t i = 0;
    auto string = [&](std::size_t from, std::size_t scan, char q) {
        const std::size_t e = q == '"' ? closeQuote(s, scan, q) : past(s, scan, "'");
        add(out, from, std::min(e, s.size()), TextStyle::String);
        i = std::min(e, s.size());
        return e != SV::npos;
    };
    if (state == 1 && !string(0, 0, '\'')) return 1;
    if (state == 2 && !string(0, 0, '"')) return 2;
    uint32_t next = 0;
    while (i < s.size()) {
        const char c = s[i];
        if (c == '\\') { i += 2; continue; }
        if (c == '#' && (i == 0 || blank(s[i - 1]) || s[i - 1] == ';')) { add(out, i, s.size(), TextStyle::Comment); break; }
        if (c == '\'' || c == '"') { if (!string(i, i + 1, c)) return c == '"' ? 2u : 1u; continue; }
        if (c == '$') {
            std::size_t e = i + 1;
            if (e < s.size() && s[e] == '{') { e = s.find('}', e); e = e == SV::npos ? s.size() : e + 1; }
            else if (e < s.size() && letter(s[e])) e = wordEnd(s, e);
            else if (e < s.size() && (digit(s[e]) || SV("?#@*!$-").find(s[e]) != SV::npos)) ++e;
            if (e > i + 1) add(out, i, e, TextStyle::Number);
            i = e;
            continue;
        }
        if (s.substr(i).starts_with("<<<")) { i += 3; continue; }
        if (s.substr(i).starts_with("<<")) {
            std::size_t b = i + 2;
            if (b < s.size() && s[b] == '-') ++b;
            b = skipBlank(s, b);
            const char q = b < s.size() && (s[b] == '\'' || s[b] == '"') ? s[b] : '\0';
            if (q || (b < s.size() && s[b] == '\\')) ++b;
            const std::size_t e = wordEnd(s, b);
            if (e > b && letter(s[b])) {                        // (1 << 2 is a shift)
                add(out, b, e, TextStyle::Meta);
                next = kHereDoc | hashOf(s.substr(b, e - b));
                i = e + (q && e < s.size() && s[e] == q ? 1 : 0);
                continue;
            }
            i += 2;
            continue;
        }
        if (letter(c)) {
            std::size_t e = i;
            while (e < s.size() && (word(s[e]) || s[e] == '-' || s[e] == '.' || s[e] == '/')) ++e;
            const SV w = s.substr(i, e - i);
            if (e < s.size() && s[e] == '=') add(out, i, e, TextStyle::Type);
            else if (oneOf(w, kShell)) add(out, i, e, TextStyle::Keyword);
            else if (oneOf(w, kShellCommands)) add(out, i, e, TextStyle::Type);
            i = e;
            continue;
        }
        if (word(c) || c == '-' || c == '/') {                  // an option or a path: all one word
            while (i < s.size() && (word(s[i]) || s[i] == '-' || s[i] == '/' || s[i] == '.')) ++i;
            continue;
        }
        ++i;
    }
    return next;
}

inline uint32_t json(SV s, Spans& out) {
    for (std::size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (s.substr(i).starts_with("//")) { add(out, i, s.size(), TextStyle::Comment); break; }
        if (c == '"') {
            const std::size_t e = std::min(closeQuote(s, i + 1, '"'), s.size());
            const std::size_t after = skipBlank(s, e);
            add(out, i, e, after < s.size() && s[after] == ':' ? TextStyle::Type : TextStyle::String);
            i = e;
        } else if (digit(c) || (c == '-' && i + 1 < s.size() && digit(s[i + 1]))) {
            std::size_t e = i + 1;
            while (e < s.size() && (word(s[e]) || s[e] == '.' || s[e] == '+' || s[e] == '-')) ++e;
            add(out, i, e, TextStyle::Number);
            i = e;
        } else if (letter(c)) {
            const std::size_t e = wordEnd(s, i);
            const SV w = s.substr(i, e - i);
            if (w == "true" || w == "false" || w == "null") add(out, i, e, TextStyle::Keyword);
            i = e;
        } else {
            ++i;
        }
    }
    return 0;
}

// 1: in a ``` block. 2: in a ~~~ one.
inline uint32_t markdown(uint32_t state, SV s, Spans& out) {
    const std::size_t a = skipBlank(s, 0);
    const SV t = s.substr(a);
    const uint32_t fence = t.starts_with("```") ? 1 : t.starts_with("~~~") ? 2 : 0;
    if (state) {
        add(out, 0, s.size(), fence == state ? TextStyle::Meta : TextStyle::String);
        return fence == state ? 0 : state;
    }
    if (fence) { add(out, 0, s.size(), TextStyle::Meta); return fence; }
    if (t.starts_with("#")) {
        const std::size_t n = std::min(t.find_first_not_of('#'), t.size());
        if (n <= 6 && (n == t.size() || blank(t[n]))) { add(out, 0, s.size(), TextStyle::Keyword); return 0; }
    }
    if (t.starts_with(">")) { add(out, 0, s.size(), TextStyle::Comment); return 0; }
    std::size_t i = a;
    if (t.size() > 1 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && blank(t[1])) { add(out, a, a + 1, TextStyle::Meta); i = a + 2; }
    else if (!t.empty() && digit(t[0])) {
        std::size_t e = a;
        while (e < s.size() && digit(s[e])) ++e;
        if (e + 1 < s.size() && s[e] == '.' && blank(s[e + 1])) { add(out, a, e + 1, TextStyle::Meta); i = e + 2; }
    }
    while (i < s.size()) {
        const SV here = s.substr(i);
        if (s[i] == '\\') { i += 2; continue; }
        if (s[i] == '`') {
            const std::size_t e = past(s, i + 1, "`");
            if (e != SV::npos) { add(out, i, e, TextStyle::String); i = e; continue; }
        } else if (here.starts_with("**") || here.starts_with("__")) {
            const std::size_t e = past(s, i + 2, here.substr(0, 2));
            if (e != SV::npos && e > i + 4) { add(out, i, e, TextStyle::Number); i = e; continue; }
        } else if (s[i] == '[') {
            const std::size_t mid = s.find("](", i), e = mid == SV::npos ? mid : past(s, mid, ")");
            if (e != SV::npos) { add(out, i, mid + 1, TextStyle::Type); add(out, mid + 1, e, TextStyle::Comment); i = e; continue; }
        }
        ++i;
    }
    return 0;
}

// 1: in a comment. 2 (bit): inside { }.
inline uint32_t css(uint32_t state, SV s, Spans& out) {
    std::size_t i = 0;
    uint32_t block = state & 2u;
    bool value = false;                                         // after a property's colon
    if (state & 1u) {
        const std::size_t e = past(s, 0, "*/");
        add(out, 0, std::min(e, s.size()), TextStyle::Comment);
        if (e == SV::npos) return state;
        i = e;
    }
    while (i < s.size()) {
        const char c = s[i];
        if (s.substr(i).starts_with("/*")) {
            const std::size_t e = past(s, i + 2, "*/");
            add(out, i, std::min(e, s.size()), TextStyle::Comment);
            if (e == SV::npos) return block | 1u;
            i = e;
        } else if (c == '"' || c == '\'') {
            const std::size_t e = std::min(closeQuote(s, i + 1, c), s.size());
            add(out, i, e, TextStyle::String);
            i = e;
        } else if (c == '{') { block = 2; value = false; ++i; }
        else if (c == '}') { block = 0; value = false; ++i; }
        else if (c == ';') { value = false; ++i; }
        else if (c == ':' && block) { value = true; ++i; }
        else if (c == '@') {
            std::size_t e = i + 1;
            while (e < s.size() && (word(s[e]) || s[e] == '-')) ++e;
            add(out, i, e, TextStyle::Meta);
            i = e;
        } else if (block && (digit(c) || c == '#')) {
            std::size_t e = i + 1;
            while (e < s.size() && (word(s[e]) || s[e] == '.' || s[e] == '%')) ++e;
            add(out, i, e, TextStyle::Number);
            i = e;
        } else if (letter(c) || c == '-' || c == '.' || c == '#') {
            std::size_t e = i + 1;
            while (e < s.size() && (word(s[e]) || s[e] == '-')) ++e;
            if (!block) add(out, i, e, TextStyle::Keyword);
            else if (!value) add(out, i, e, TextStyle::Type);
            i = e;
        } else {
            ++i;
        }
    }
    return block;
}

// The low four bits say where in the page: 0 text, 1 a comment, 2 in a tag, 3 in a
// tag's "value", 4 in its 'value', 5 a script, 6 a style sheet. Above them, whether
// the tag opens one of those two, or what the script or sheet itself is in.
inline uint32_t html(uint32_t state, SV s, Spans& out) {
    constexpr uint32_t kText = 0, kComment = 1, kTag = 2, kDouble = 3, kSingle = 4, kScript = 5, kStyle = 6;
    uint32_t at = state & 15u, more = state >> 4;
    auto lowerAt = [&](std::size_t p, SV what) {
        if (p + what.size() > s.size()) return false;
        for (std::size_t k = 0; k < what.size(); ++k) {
            const char ch = s[p + k] >= 'A' && s[p + k] <= 'Z' ? static_cast<char>(s[p + k] + 32) : s[p + k];
            if (ch != what[k]) return false;
        }
        return true;
    };
    std::size_t i = 0;
    while (true) {
        if (at == kScript || at == kStyle) {
            const SV close = at == kScript ? "</script" : "</style";
            std::size_t e = i;
            while (e < s.size() && !lowerAt(e, close)) ++e;
            Spans in;
            more = at == kScript ? cLike(more, s.substr(i, e - i), in, true) : css(more, s.substr(i, e - i), in);
            for (const TextSpan& sp : in) add(out, sp.begin + i, sp.end + i, sp.style);
            i = e;
            if (i >= s.size()) return at | (more << 4);
            at = kText; more = 0;
        }
        if (i >= s.size()) return at | (more << 4);
        if (at == kComment) {
            const std::size_t e = past(s, i, "-->");
            add(out, i, std::min(e, s.size()), TextStyle::Comment);
            if (e == SV::npos) return kComment;
            i = e; at = kText;
        } else if (at == kDouble || at == kSingle) {
            const std::size_t e = past(s, i, at == kDouble ? "\"" : "'");
            add(out, i, std::min(e, s.size()), TextStyle::String);
            if (e == SV::npos) return at | (more << 4);
            i = e; at = kTag;
        } else if (at == kTag) {
            const char c = s[i];
            if (c == '>') {
                add(out, i, i + 1, TextStyle::Keyword);
                at = (i > 0 && s[i - 1] == '/') || more == 0 ? kText : more;
                more = 0; ++i;
            } else if (c == '"' || c == '\'') {
                const std::size_t e = past(s, i + 1, SV(&s[i], 1));
                add(out, i, std::min(e, s.size()), TextStyle::String);
                if (e == SV::npos) return (c == '"' ? kDouble : kSingle) | (more << 4);
                i = e;
            } else if (letter(c)) {
                std::size_t e = i;
                while (e < s.size() && (word(s[e]) || s[e] == '-' || s[e] == ':')) ++e;
                add(out, i, e, TextStyle::Type);
                i = e;
            } else {
                ++i;
            }
        } else if (s.substr(i).starts_with("<!--")) {
            const std::size_t e = past(s, i + 4, "-->");
            add(out, i, std::min(e, s.size()), TextStyle::Comment);
            if (e == SV::npos) return kComment;
            i = e;
        } else if (s[i] == '<' && i + 1 < s.size() && (letter(s[i + 1]) || s[i + 1] == '/' || s[i + 1] == '!' || s[i + 1] == '?')) {
            std::size_t e = i + 2;
            while (e < s.size() && (word(s[e]) || s[e] == '-' || s[e] == ':')) ++e;
            add(out, i, e, TextStyle::Keyword);
            more = e - i == 7 && lowerAt(i, "<script") ? kScript : e - i == 6 && lowerAt(i, "<style") ? kStyle : 0;
            at = kTag; i = e;
        } else if (s[i] == '&') {
            std::size_t e = i + 1;
            while (e < s.size() && (word(s[e]) || s[e] == '#')) ++e;
            if (e < s.size() && s[e] == ';' && e > i + 1) add(out, i, ++e, TextStyle::Number);
            i = e;
        } else {
            ++i;
        }
    }
}
}  // namespace detail

// One line's coloured pieces; returns what the next line starts in.
inline uint32_t colour(Language l, uint32_t state, std::string_view line, std::vector<TextSpan>& out) {
    switch (l) {
        case Language::C:          return detail::cLike(state, line, out, false);
        case Language::JavaScript: return detail::cLike(state, line, out, true);
        case Language::Python:     return detail::python(state, line, out);
        case Language::Shell:      return detail::shell(state, line, out);
        case Language::Json:       return detail::json(line, out);
        case Language::Markdown:   return detail::markdown(state, line, out);
        case Language::Html:       return detail::html(state, line, out);
        case Language::Css:        return detail::css(state, line, out);
        case Language::None:       break;
    }
    return 0;
}

}  // namespace fbx::xkit::syntax
