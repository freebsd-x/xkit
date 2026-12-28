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

enum class Language : uint8_t { None, C, JavaScript, Python, Shell, Json, Markdown, Html, Css, Rust, Go, Meson, Toml, Yaml, Make };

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
        case Language::Rust:       return "Rust";
        case Language::Go:         return "Go";
        case Language::Meson:      return "Meson";
        case Language::Toml:       return "TOML";
        case Language::Yaml:       return "YAML";
        case Language::Make:       return "Makefile";
        case Language::None:       break;
    }
    return "Plain text";
}

// By the file's name, else by its first line ("#!/bin/sh").
[[nodiscard]] inline Language languageOf(std::string_view name, std::string_view text = {}) {
    if (const auto slash = name.rfind('/'); slash != std::string_view::npos) name.remove_prefix(slash + 1);
    if (name == "meson.build" || name == "meson.options" || name == "meson_options.txt") return Language::Meson;
    if (name == "Makefile" || name == "makefile" || name == "GNUmakefile" || name.starts_with("Makefile.")) return Language::Make;
    if (name == "Cargo.lock") return Language::Toml;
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
        {"css", Language::Css}, {"rs", Language::Rust}, {"go", Language::Go}, {"mk", Language::Make},
        {"toml", Language::Toml}, {"ini", Language::Toml}, {"yaml", Language::Yaml}, {"yml", Language::Yaml}};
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
    "alignas", "alignof", "and", "asm", "bitand", "bitor", "break", "case", "catch", "class", "co_await", "co_return", "co_yield", "concept", "const",
    "const_cast", "consteval", "constexpr", "constinit", "continue", "decltype", "default", "delete", "do", "dynamic_cast",
    "else", "enum", "explicit", "export", "extern", "false", "final", "for", "friend", "goto", "if", "inline", "mutable",
    "namespace", "new", "noexcept", "not", "nullptr", "operator", "or", "override", "private", "protected", "public", "register",
    "reinterpret_cast", "requires", "restrict", "return", "sizeof", "static", "static_assert", "static_cast", "struct",
    "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union", "using",
    "virtual", "volatile", "while", "xor", "NULL"}));
inline constexpr auto kCTypes = sorted(std::to_array<SV>({
    "auto", "bool", "char", "char8_t", "char16_t", "char32_t", "double", "float", "int", "long", "short", "signed", "unsigned",
    "void", "wchar_t", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "intptr_t",
    "uintptr_t", "size_t", "ssize_t", "ptrdiff_t", "off_t", "FILE"}));
inline constexpr auto kStdTypes = sorted(std::to_array<SV>({      // after std::
    "any", "array", "atomic", "bitset", "byte", "condition_variable", "deque", "error_code", "exception", "expected",
    "forward_list", "fstream", "function", "future", "hash", "ifstream", "initializer_list", "invalid_argument", "istream",
    "istringstream", "jthread", "list", "lock_guard", "logic_error", "map", "monostate", "move_only_function", "multimap",
    "multiset", "mutex", "numeric_limits", "ofstream", "optional", "ostream", "ostringstream", "out_of_range", "pair",
    "priority_queue", "promise", "queue", "recursive_mutex", "reference_wrapper", "runtime_error", "scoped_lock", "set",
    "shared_lock", "shared_mutex", "shared_ptr", "source_location", "span", "stack", "stop_token", "string", "string_view",
    "stringstream", "thread", "tuple", "unexpected", "unique_lock", "unique_ptr", "unordered_map", "unordered_set",
    "variant", "vector", "weak_ptr", "wstring"}));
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

// A word as a number that a line's state can hold (its top bit is free): what a here-document or a
// raw string ends with.
inline constexpr uint32_t kUntilWord = 0x80000000u;
inline uint32_t hashOf(SV w) noexcept {
    uint32_t h = 2166136261u;
    for (char c : w) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    return h & ~kUntilWord;
}

// C++'s numbers: 1'000'000, 0x1F, 1.5e-3f, 0x1p-2, 10ms.
inline std::size_t cppNumberEnd(SV s, std::size_t i) noexcept {
    const bool hex = s.substr(i).starts_with("0x") || s.substr(i).starts_with("0X");
    for (; i < s.size(); ++i) {
        const char c = s[i], before = i > 0 ? s[i - 1] : '\0';
        if (word(c) || c == '.' || (c == '\'' && i + 1 < s.size() && word(s[i + 1]))) continue;
        if ((c == '+' || c == '-') && (hex ? before == 'p' || before == 'P' : before == 'e' || before == 'E')) continue;
        break;
    }
    return i;
}
// Is it written as types are: Widget, T, time_t? (Not kWidth, not MAX.)
inline bool typeName(SV w) noexcept {
    if (w.size() > 2 && w.ends_with("_t")) return true;
    return w[0] >= 'A' && w[0] <= 'Z' && (w.size() == 1 || std::ranges::any_of(w, [](char c) { return c >= 'a' && c <= 'z'; }));
}

// C and C++. 1: in /* */. 2: in a // that goes on, after a \. 3: in a "…" that does. With the top
// bit: in a raw string, R"end(…)end", the rest a hash of its end.
inline uint32_t cpp(uint32_t state, SV s, Spans& out) {
    std::size_t i = 0;
    const bool goes_on = s.ends_with('\\');
    auto rest = [&](std::size_t from, std::size_t end, TextStyle st) {   // true: closed on this line
        add(out, from, std::min(end, s.size()), st);
        i = std::min(end, s.size());
        return end != SV::npos;
    };
    const auto suffixed = [&](std::size_t end) { return end != SV::npos && end < s.size() && letter(s[end]) ? wordEnd(s, end) : end; };   // "…"sv
    const auto rawEnd = [&](std::size_t from, uint32_t hash) {
        for (std::size_t p = s.find(')', from); p != SV::npos; p = s.find(')', p + 1)) {
            const std::size_t q = s.find('"', p);
            if (q == SV::npos) break;
            if (q - p <= 17 && hashOf(s.substr(p + 1, q - p - 1)) == hash) return suffixed(q + 1);
        }
        return SV::npos;
    };
    if (state == 1 && !rest(0, past(s, 0, "*/"), TextStyle::Comment)) return 1;
    if (state == 2) { add(out, 0, s.size(), TextStyle::Comment); return goes_on ? 2 : 0; }
    if (state == 3 && !rest(0, suffixed(closeQuote(s, 0, '"')), TextStyle::String)) return goes_on ? 3 : 0;
    if ((state & kUntilWord) && !rest(0, rawEnd(0, state & ~kUntilWord), TextStyle::String)) return state;

    const std::size_t first = skipBlank(s, 0);
    if (state == 0 && first < s.size() && s[first] == '#') {
        const std::size_t b = skipBlank(s, first + 1), e = wordEnd(s, b);
        const SV what = s.substr(b, e - b);
        add(out, first, e, TextStyle::Meta);
        i = e;
        if (what == "error" || what == "warning") { add(out, skipBlank(s, e), s.size(), TextStyle::String); return 0; }   // (words, with any ' in them)
        if (what.starts_with("include"))
            if (const std::size_t f = skipBlank(s, e); f < s.size() && s[f] == '<' && s.find('>', f) != SV::npos)
                (void)rest(f, s.find('>', f) + 1, TextStyle::String);
    }
    bool names_type = false;      // the next name is a type's: after class, struct, typename…
    while (i < s.size()) {
        const char c = s[i];
        const SV here = s.substr(i);
        if (here.starts_with("//")) { add(out, i, s.size(), TextStyle::Comment); return goes_on ? 2 : 0; }
        if (here.starts_with("/*")) { if (!rest(i, past(s, i + 2, "*/"), TextStyle::Comment)) return 1; continue; }
        if (here.starts_with("[["))
            if (const std::size_t e = past(s, i + 2, "]]"); e != SV::npos) { (void)rest(i, e, TextStyle::Meta); continue; }   // [[nodiscard]]
        if (digit(c) || (c == '.' && i + 1 < s.size() && digit(s[i + 1]))) { (void)rest(i, cppNumberEnd(s, i), TextStyle::Number); continue; }
        const std::size_t e = letter(c) ? wordEnd(s, i) : i;
        const SV w = s.substr(i, e - i);
        const char q = e < s.size() ? s[e] : '\0';
        // A string, and what may be before it: L"…", u8R"(…)".
        if ((q == '"' || q == '\'') && (w.empty() || w == "L" || w == "u" || w == "U" || w == "u8" ||
                                        (q == '"' && (w == "R" || w == "LR" || w == "uR" || w == "UR" || w == "u8R")))) {
            names_type = false;
            if (w.ends_with('R')) {
                const std::size_t open = s.find('(', e + 1);
                if (const SV end = s.substr(e + 1, open == SV::npos ? open : open - e - 1);
                    open != SV::npos && end.size() <= 16 && end.find_first_of(" \t\\)\"") == SV::npos) {
                    const uint32_t hash = hashOf(end);
                    if (!rest(i, rawEnd(open + 1, hash), TextStyle::String)) return kUntilWord | hash;
                    continue;
                }
            }
            if (!rest(i, suffixed(closeQuote(s, e + 1, q)), TextStyle::String)) return q == '"' && goes_on ? 3 : 0;
            continue;
        }
        if (w.empty()) { names_type = names_type && blank(c); ++i; continue; }
        const char after = skipBlank(s, e) < s.size() ? s[skipBlank(s, e)] : '\0';
        const bool member = (i > 0 && s[i - 1] == '.') || (i > 1 && s.substr(i - 2, 2) == "->");
        const bool of_std = i >= 5 && s.substr(i - 5, 5) == "std::" && (i == 5 || !word(s[i - 6]));
        const bool module = i == first && (w == "import" || w == "module") && blank(q) && (letter(after) || after == '<' || after == '"');
        if (oneOf(w, kC) || module) {
            add(out, i, e, TextStyle::Keyword);
            names_type = w == "class" || w == "struct" || w == "union" || w == "enum" || w == "typename" || w == "concept";
        } else {
            if (oneOf(w, kCTypes) || names_type || (of_std && oneOf(w, kStdTypes)) || (!member && typeName(w))) add(out, i, e, TextStyle::Type);
            names_type = false;
        }
        i = e;
    }
    return 0;
}

// 1: in /* */. 3: in `…`.
inline uint32_t javaScript(uint32_t state, SV s, Spans& out) {
    std::size_t i = 0;
    auto rest = [&](std::size_t from, std::size_t end, TextStyle st) {   // true: closed on this line
        add(out, from, std::min(end, s.size()), st);
        i = std::min(end, s.size());
        return end != SV::npos;
    };
    if (state == 1 && !rest(0, past(s, 0, "*/"), TextStyle::Comment)) return 1;
    if (state == 3 && !rest(0, closeQuote(s, 0, '`'), TextStyle::String)) return 3;
    while (i < s.size()) {
        const char c = s[i];
        const SV here = s.substr(i);
        if (here.starts_with("//")) { add(out, i, s.size(), TextStyle::Comment); return 0; }
        if (here.starts_with("/*")) { if (!rest(i, past(s, i + 2, "*/"), TextStyle::Comment)) return 1; continue; }
        if (c == '`') { if (!rest(i, closeQuote(s, i + 1, '`'), TextStyle::String)) return 3; continue; }
        if (c == '"' || c == '\'') { (void)rest(i, closeQuote(s, i + 1, c), TextStyle::String); continue; }
        if (digit(c) || (c == '.' && i + 1 < s.size() && digit(s[i + 1]))) { (void)rest(i, numberEnd(s, i), TextStyle::Number); continue; }
        if (letter(c)) {
            const std::size_t e = wordEnd(s, i);
            const SV w = s.substr(i, e - i);
            if (oneOf(w, kJs)) add(out, i, e, TextStyle::Keyword);
            else if (oneOf(w, kJsTypes)) add(out, i, e, TextStyle::Type);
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
inline uint32_t shell(uint32_t state, SV s, Spans& out) {
    if (state & kUntilWord) {
        SV w = s;
        while (!w.empty() && w.front() == '\t') w.remove_prefix(1);   // (<<- lets it be indented)
        const bool end = (kUntilWord | hashOf(w)) == state;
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
        if (c == '\\') {                                        // hides the next character, all its bytes
            for (i += 2; i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80;) ++i;
            continue;
        }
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
                next = kUntilWord | hashOf(s.substr(b, e - b));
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
            more = at == kScript ? javaScript(more, s.substr(i, e - i), in) : css(more, s.substr(i, e - i), in);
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
inline constexpr auto kRust = sorted(std::to_array<SV>({
    "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern", "false", "fn", "for", "if",
    "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self", "static", "struct", "super",
    "trait", "true", "type", "unsafe", "use", "where", "while"}));
inline constexpr auto kRustTypes = sorted(std::to_array<SV>({
    "Box", "Err", "None", "Ok", "Option", "Result", "Self", "Some", "String", "Vec", "bool", "char", "f32", "f64", "i128", "i16",
    "i32", "i64", "i8", "isize", "str", "u128", "u16", "u32", "u64", "u8", "usize"}));
inline constexpr auto kGo = sorted(std::to_array<SV>({
    "break", "case", "chan", "const", "continue", "default", "defer", "else", "fallthrough", "false", "for", "func", "go", "goto",
    "if", "import", "interface", "iota", "map", "nil", "package", "range", "return", "select", "struct", "switch", "true", "type",
    "var"}));
inline constexpr auto kGoTypes = sorted(std::to_array<SV>({
    "any", "append", "bool", "byte", "cap", "close", "complex128", "complex64", "copy", "delete", "error", "float32", "float64",
    "int", "int16", "int32", "int64", "int8", "len", "make", "new", "panic", "print", "println", "recover", "rune", "string",
    "uint", "uint16", "uint32", "uint64", "uint8", "uintptr"}));
inline constexpr auto kMeson = sorted(std::to_array<SV>({
    "and", "break", "continue", "elif", "else", "endforeach", "endif", "false", "foreach", "if", "in", "not", "or", "true"}));
inline constexpr auto kMake = sorted(std::to_array<SV>({
    "define", "elif", "else", "endef", "endfor", "endif", "error", "export", "for", "if", "ifdef", "ifeq", "ifndef", "ifneq",
    "include", "override", "undef", "unexport", "warning"}));

// Rust and Go. 1: in /* */. 2: in Go's `…`. 8 and up: in Rust's r"…", with that many less 8
// of # after its end.
inline uint32_t rustOrGo(uint32_t state, SV s, Spans& out, bool rust) {
    std::size_t i = 0;
    const auto rest = [&](std::size_t from, std::size_t end, TextStyle st) {   // true: closed on this line
        add(out, from, std::min(end, s.size()), st);
        i = std::min(end, s.size());
        return end != SV::npos;
    };
    const auto rawEnd = [&](std::size_t from, uint32_t marks) { return past(s, from, "\"" + std::string(marks, '#')); };
    if (state == 1 && !rest(0, past(s, 0, "*/"), TextStyle::Comment)) return 1;
    if (state == 2 && !rest(0, past(s, 0, "`"), TextStyle::String)) return 2;
    if (state >= 8 && !rest(0, rawEnd(0, state - 8), TextStyle::String)) return state;
    while (i < s.size()) {
        const char c = s[i];
        const SV here = s.substr(i);
        if (here.starts_with("//")) { add(out, i, s.size(), TextStyle::Comment); return 0; }
        if (here.starts_with("/*")) { if (!rest(i, past(s, i + 2, "*/"), TextStyle::Comment)) return 1; continue; }
        if (!rust && c == '`') { if (!rest(i, past(s, i + 1, "`"), TextStyle::String)) return 2; continue; }
        if (rust && (here.starts_with("#[") || here.starts_with("#!["))) {                  // an attribute
            (void)rest(i, past(s, i, "]"), TextStyle::Meta);
            continue;
        }
        if (rust && c == 'r') {
            std::size_t q = i + 1;
            while (q < s.size() && s[q] == '#' && q - i <= 16) ++q;
            if (q < s.size() && s[q] == '"') {
                const auto marks = static_cast<uint32_t>(q - i - 1);
                if (!rest(i, rawEnd(q + 1, marks), TextStyle::String)) return 8 + marks;
                continue;
            }
        }
        if (rust && c == '\'' && i + 1 < s.size() && letter(s[i + 1])) {      // 'a' is a letter, 'a alone a lifetime
            const std::size_t e = wordEnd(s, i + 1);
            const bool closed = e < s.size() && s[e] == '\'';
            add(out, i, closed ? e + 1 : e, closed ? TextStyle::String : TextStyle::Meta);
            i = closed ? e + 1 : e;
            continue;
        }
        if (c == '"' || c == '\'') { (void)rest(i, closeQuote(s, i + 1, c), TextStyle::String); continue; }
        if (digit(c)) {
            std::size_t e = i;                                                // (0..9 is two numbers)
            while (e < s.size() && (word(s[e]) || (s[e] == '.' && e + 1 < s.size() && digit(s[e + 1])))) ++e;
            (void)rest(i, e, TextStyle::Number);
            continue;
        }
        if (letter(c)) {
            std::size_t e = wordEnd(s, i);
            const SV w = s.substr(i, e - i);
            if (rust ? oneOf(w, kRust) : oneOf(w, kGo)) add(out, i, e, TextStyle::Keyword);
            else if (rust && e + 1 < s.size() && s[e] == '!' && s[e + 1] != '=') add(out, i, ++e, TextStyle::Type);   // println!
            else if (rust ? oneOf(w, kRustTypes) : oneOf(w, kGoTypes)) add(out, i, e, TextStyle::Type);
            i = e;
            continue;
        }
        ++i;
    }
    return 0;
}

// 1: in a string of three quotes.
inline uint32_t meson(uint32_t state, SV s, Spans& out) {
    std::size_t i = 0;
    if (state == 1) {
        const std::size_t e = past(s, 0, "\'\'\'");
        add(out, 0, std::min(e, s.size()), TextStyle::String);
        if (e == SV::npos) return 1;
        i = e;
    }
    while (i < s.size()) {
        const char c = s[i];
        if (c == '#') { add(out, i, s.size(), TextStyle::Comment); break; }
        if (c == '\'') {
            const bool block = s.substr(i).starts_with("\'\'\'");
            const std::size_t e = block ? past(s, i + 3, "\'\'\'") : closeQuote(s, i + 1, c);
            add(out, i, std::min(e, s.size()), TextStyle::String);
            if (e == SV::npos) return block ? 1 : 0;
            i = e;
        } else if (digit(c)) {
            const std::size_t e = numberEnd(s, i);
            add(out, i, e, TextStyle::Number);
            i = e;
        } else if (letter(c)) {
            const std::size_t e = wordEnd(s, i), after = skipBlank(s, e);
            if (oneOf(s.substr(i, e - i), kMeson)) add(out, i, e, TextStyle::Keyword);
            else if (after < s.size() && s[after] == '(') add(out, i, e, TextStyle::Type);     // what's called
            i = e;
        } else {
            ++i;
        }
    }
    return 0;
}

// TOML, and the .ini and .conf files that look like it. 1: in """. 2: in three single quotes.
inline uint32_t toml(uint32_t state, SV s, Spans& out) {
    constexpr SV kThree[] = {"\"\"\"", "\'\'\'"};
    std::size_t i = 0;
    if (state == 1 || state == 2) {
        const std::size_t e = past(s, 0, kThree[state - 1]);
        add(out, 0, std::min(e, s.size()), TextStyle::String);
        if (e == SV::npos) return state;
        i = e;
    } else if (const std::size_t a = skipBlank(s, 0); a < s.size()) {
        if (s[a] == '#' || s[a] == ';') { add(out, a, s.size(), TextStyle::Comment); return 0; }
        const std::size_t end = s[a] == '[' ? s.rfind(']') : SV::npos;
        if (end != SV::npos) { add(out, a, end + 1, TextStyle::Meta); i = end + 1; }
        else if (word(s[a]) || s[a] == '"' || s[a] == '\'') {
            std::size_t e = a;                                                // a.b-c."d e" = …
            while (e < s.size() && (word(s[e]) || s[e] == '.' || s[e] == '-' || s[e] == '"' || s[e] == '\'' || blank(s[e]))) ++e;
            if (e < s.size() && s[e] == '=') {
                std::size_t to = e;
                while (to > a && blank(s[to - 1])) --to;
                add(out, a, to, TextStyle::Type);
                i = e + 1;
            }
        }
    }
    while (i < s.size()) {
        const char c = s[i];
        if (c == '#') { add(out, i, s.size(), TextStyle::Comment); break; }
        if (c == '"' || c == '\'') {
            const uint32_t kind = c == '"' ? 1 : 2;
            const bool block = s.substr(i).starts_with(kThree[kind - 1]);
            const std::size_t e = block ? past(s, i + 3, kThree[kind - 1]) : c == '"' ? closeQuote(s, i + 1, c) : past(s, i + 1, "'");
            add(out, i, std::min(e, s.size()), TextStyle::String);
            if (e == SV::npos) return block ? kind : 0;
            i = e;
        } else if (digit(c)) {                                                // (a date and time too)
            std::size_t e = i;
            while (e < s.size() && (word(s[e]) || s[e] == '.' || ((s[e] == '-' || s[e] == ':' || s[e] == '+') && e + 1 < s.size() && digit(s[e + 1])))) ++e;
            add(out, i, e, TextStyle::Number);
            i = e;
        } else if (letter(c)) {
            const std::size_t e = wordEnd(s, i);
            if (const SV w = s.substr(i, e - i); w == "true" || w == "false") add(out, i, e, TextStyle::Keyword);
            i = e;
        } else {
            ++i;
        }
    }
    return 0;
}

// 1 and up: in the text after a "|" or ">", which goes on while lines are further in than the
// state less 1.
inline uint32_t yaml(uint32_t state, SV s, Spans& out) {
    const std::size_t in = std::min(s.find_first_not_of(' '), s.size());
    if (state) {
        if (skipBlank(s, 0) == s.size()) return state;
        if (in > state - 1) { add(out, in, s.size(), TextStyle::String); return state; }
    }
    if (s == "---" || s == "..." || s.starts_with("--- ") || s.starts_with("%")) { add(out, 0, s.size(), TextStyle::Meta); return 0; }
    std::size_t i = in;
    while (i + 1 < s.size() && s[i] == '-' && blank(s[i + 1])) { add(out, i, i + 1, TextStyle::Meta); i = skipBlank(s, i + 1); }
    bool first = true;                                                        // what's next may be a key, or a value
    while (i < s.size()) {
        const char c = s[i];
        if (blank(c)) { ++i; continue; }
        if (c == '#' && (i == 0 || blank(s[i - 1]))) { add(out, i, s.size(), TextStyle::Comment); break; }
        if (c == '{' || c == '[' || c == ',' || c == '}' || c == ']') { first = true; ++i; continue; }
        std::size_t e;
        const bool quoted = c == '"' || c == '\'';
        if (quoted) {
            e = std::min(c == '"' ? closeQuote(s, i + 1, c) : past(s, i + 1, "'"), s.size());
        } else {
            e = i;                                                            // a plain word or several, to ": " or " #"
            while (e < s.size() && SV("{}[],").find(s[e]) == SV::npos && !(s[e] == ':' && (e + 1 == s.size() || blank(s[e + 1]))) &&
                   !(s[e] == '#' && e > i && blank(s[e - 1]))) ++e;
            if (e == i) { ++i; continue; }
        }
        std::size_t to = e;
        while (!quoted && to > i && blank(s[to - 1])) --to;
        const SV w = s.substr(i, to - i);
        const std::size_t colon = skipBlank(s, e);
        if (first && colon < s.size() && s[colon] == ':' && (colon + 1 == s.size() || blank(s[colon + 1]))) {
            add(out, i, to, TextStyle::Type);
            i = colon + 1;
            first = false;
            continue;
        }
        if (quoted) add(out, i, to, TextStyle::String);
        else if (c == '&' || c == '*' || c == '!') add(out, i, std::min(to, s.find(' ', i)), TextStyle::Meta);
        else if (w == "true" || w == "false" || w == "null" || w == "yes" || w == "no" || w == "~") add(out, i, to, TextStyle::Keyword);
        else if ((c == '|' || c == '>') && w.size() <= 3) { add(out, i, to, TextStyle::Meta); return static_cast<uint32_t>(in) + 1; }
        else if (w.find_first_not_of("0123456789.-+eExXabcdefABCDEF_:") == SV::npos && (digit(c) || (w.size() > 1 && c == '-' && digit(w[1])))) add(out, i, to, TextStyle::Number);
        i = std::max(e, i + 1);
        first = false;
    }
    return 0;
}

// A Makefile: make's own lines, and the shell's under a target. 1: a line that goes on.
inline uint32_t makefile(uint32_t state, SV s, Spans& out) {
    const auto goesOn = [&] { return !s.empty() && s.back() == '\\' ? 1u : 0u; };
    if (s.starts_with("\t")) { (void)shell(0, s, out); return 0; }
    std::size_t i = skipBlank(s, 0);
    if (!state && i < s.size()) {
        if (s[i] == '#') { add(out, i, s.size(), TextStyle::Comment); return 0; }
        const std::size_t name = s[i] == '.' ? skipBlank(s, i + 1) : i;       // (.if of BSD's make, .PHONY)
        const std::size_t e = wordEnd(s, name);
        if (oneOf(s.substr(name, e - name), kMake)) {
            add(out, i, e, TextStyle::Keyword);
            i = e;
        } else {
            // NAME = …, NAME != …, or the targets before a colon; whichever comes first.
            const std::size_t eq = s.find('=', i), colon = s.find(':', i), hash = s.find('#', i);
            if (eq != SV::npos && eq < hash && (colon == SV::npos || eq < colon || eq == colon + 1)) {
                std::size_t to = eq;
                while (to > i && (blank(s[to - 1]) || SV(":?+!").find(s[to - 1]) != SV::npos)) --to;
                add(out, i, to, TextStyle::Type);
                i = eq + 1;
            } else if (colon != SV::npos && colon < hash && s.find('$', i) > colon) {
                add(out, i, colon, s[i] == '.' ? TextStyle::Meta : TextStyle::Keyword);
                i = colon + 1;
            }
        }
    }
    while (i < s.size()) {
        if (s[i] == '#' && (i == 0 || s[i - 1] != '\\')) { add(out, i, s.size(), TextStyle::Comment); return 0; }
        if (s[i] == '$' && i + 1 < s.size()) {
            const char open = s[i + 1];
            std::size_t e = i + 1;
            if (open == '(' || open == '{') {
                int depth = 0;
                for (; e < s.size(); ++e) {
                    if (s[e] == open) ++depth;
                    else if (s[e] == (open == '(' ? ')' : '}') && --depth == 0) { ++e; break; }
                }
            } else if (word(open) && static_cast<unsigned char>(open) < 0x80) {
                e = i + 2;
            } else if (SV("@<*^?$!.").find(open) != SV::npos) {
                e = i + 2;
            }
            if (e > i + 1) add(out, i, e, TextStyle::Number);
            i = e;
            continue;
        }
        ++i;
    }
    return goesOn();
}
}  // namespace detail

// One line's coloured pieces; returns what the next line starts in.
inline uint32_t colour(Language l, uint32_t state, std::string_view line, std::vector<TextSpan>& out) {
    switch (l) {
        case Language::C:          return detail::cpp(state, line, out);
        case Language::JavaScript: return detail::javaScript(state, line, out);
        case Language::Python:     return detail::python(state, line, out);
        case Language::Shell:      return detail::shell(state, line, out);
        case Language::Json:       return detail::json(line, out);
        case Language::Markdown:   return detail::markdown(state, line, out);
        case Language::Html:       return detail::html(state, line, out);
        case Language::Css:        return detail::css(state, line, out);
        case Language::Rust:       return detail::rustOrGo(state, line, out, true);
        case Language::Go:         return detail::rustOrGo(state, line, out, false);
        case Language::Meson:      return detail::meson(state, line, out);
        case Language::Toml:       return detail::toml(state, line, out);
        case Language::Yaml:       return detail::yaml(state, line, out);
        case Language::Make:       return detail::makefile(state, line, out);
        case Language::None:       break;
    }
    return 0;
}

}  // namespace fbx::xkit::syntax
