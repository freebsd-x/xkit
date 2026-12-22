#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>

namespace fbx::xkit {

// Lightweight message-catalog translator for app strings.
//
// The desktop's words are their own keys: tr("Settings") is "Settings" in English
// and the catalog's "설정" in Korean; a word the catalog hasn't is shown in English.
// (tr("key", "English") also works: the fallback is then the English.)
// Catalogs are `key=value` text files named <lang>.lang (ko.lang); a key may hold
// "=" as "\=", and "\n" is a newline in either. setLocale("ko_KR.UTF-8") loads
// ko.lang from the first of: $FBX_LOCALE_DIR, <program>/../share/freebsdx/locale
// (installed), <program>/../sdk/xkit/locale and ../../ (a build folder in the
// workspace), /usr/local/share/freebsdx/locale. English needs no catalog.
// The global one starts in $FBX_LOCALE, which the compositor gives the shell.
//
// One process-wide instance via global(); the parsing/lookup is pure and does
// not depend on the singleton, so it is unit-testable directly.
class Translator {
public:
    // Parse a `key=value` catalog from text (public for testing). Lines that are
    // blank or start with '#' are ignored; the value runs to end-of-line and may
    // contain '='. Leading/trailing spaces around key and value are trimmed;
    // "\n" escapes in the value become newlines.
    static std::unordered_map<std::string, std::string>
        parseCatalog(std::string_view text) noexcept;

    // Reduce a locale string to its language subtag: "fr_FR.UTF-8" → "fr",
    // "en" → "en", "" → "".
    static std::string languageOf(std::string_view locale) noexcept;

    // Set the active locale and load its catalog from base_dir (default path if
    // empty). An empty/"C"/"POSIX"/"en*" locale clears the catalog (fallbacks).
    void setLocale(std::string_view locale, std::string_view base_dir = "") noexcept;

    // Look up key; returns the translation, else fallback, else the key.
    std::string tr(std::string_view key, std::string_view fallback = "") const noexcept;

    // Put the values in for "{0}", "{1}", … (or "{}" each in turn): a translation can
    // put them in another order ("In {0} minutes" → "{0}분 후").
    static std::string fill(std::string_view text, std::initializer_list<std::string_view> values) noexcept;

    // Load a catalog directly from text (bypasses the file; for tests / embedding).
    void loadFromText(std::string_view text) noexcept;

    const std::string& language() const noexcept { return language_; }

    static Translator& global() noexcept;

private:
    std::string language_;
    std::unordered_map<std::string, std::string> catalog_;
};

// Convenience free function on the global translator.
inline std::string tr(std::string_view key, std::string_view fallback = "") noexcept {
    return Translator::global().tr(key, fallback);
}
// tr, then fill: trf("In {0} minutes", {std::to_string(n)}).
inline std::string trf(std::string_view key, std::initializer_list<std::string_view> values) noexcept {
    return Translator::fill(Translator::global().tr(key), values);
}
// The desktop's words are in Korean.
inline bool korean() noexcept { return Translator::global().language() == "ko"; }

}  // namespace fbx::xkit
