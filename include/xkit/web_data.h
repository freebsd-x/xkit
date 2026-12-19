#pragma once
// The Browser's bookmarks and history, kept by the compositor (com.freebsdx.WebData; only
// the browser and xwebview may ask). UI thread; each `done` is called on it.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fbx::xkit::webdata {

struct Page {
    std::string url, title;
    uint64_t    last = 0;      // history: the last visit (unix seconds)
    uint32_t    visits = 0;    // history
    bool        bookmark = false;   // a suggestion: a bookmark (else from history)
};

// Kept or taken away (`add`); `done(ok)`.
void setBookmark(const std::string& url, const std::string& title, bool add, std::function<void(bool)> done = {}) noexcept;
void bookmarks(std::function<void(std::vector<Page>)> done) noexcept;
// A page shown (http and https only are kept).
void visited(const std::string& url, const std::string& title) noexcept;
// Newest first; `query`: words in the address or title ("" for all).
void history(const std::string& query, uint32_t most, std::function<void(std::vector<Page>)> done) noexcept;
// For what's typed in the address field, best first.
void suggest(const std::string& typed, uint32_t most, std::function<void(std::vector<Page>)> done) noexcept;
// That page out of history; "" for all of it.
void forget(const std::string& url, std::function<void(bool)> done = {}) noexcept;

// Whether a broadcast says bookmarks or history changed (another tab, the history list).
bool isChange(const char* service, uint32_t opcode) noexcept;

}  // namespace fbx::xkit::webdata
