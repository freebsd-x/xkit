#include "xkit/web_data.h"
#include "xkit/application.h"
#include "xkit/xbus_client.h"
#include "shared/protocol.h"
#include "xserver/unique_fd.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <optional>

namespace fbx::xkit::webdata {

namespace {

constexpr const char* kService = "com.freebsdx.WebData";
using shared::WebDataOpcode;

xserver::UniqueFd textObject(const std::string& text) {
    xserver::UniqueFd fd(::shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
    if (!fd || ::ftruncate(fd.get(), static_cast<off_t>(text.size())) != 0) return {};
    for (size_t at = 0; at < text.size();) {
        const ssize_t n = ::pwrite(fd.get(), text.data() + at, text.size() - at, static_cast<off_t>(at));
        if (n <= 0) return {};
        at += static_cast<size_t>(n);
    }
    return fd;
}

std::string readAll(int fd) {
    std::string out;
    struct stat st{};
    if (fd < 0 || ::fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > 64 * 1024 * 1024) return out;
    out.resize(static_cast<size_t>(st.st_size));
    for (size_t at = 0; at < out.size();) {
        const ssize_t n = ::pread(fd, out.data() + at, out.size() - at, static_cast<off_t>(at));
        if (n <= 0) return {};
        at += static_cast<size_t>(n);
    }
    return out;
}

// One request; `done(ok, text that came)`.
void call(WebDataOpcode op, const shared::WebDataRequest& req, std::optional<xserver::UniqueFd> fd,
          std::function<void(bool, std::string)> done) {
    XBusClient* bus = XApplication::getBus();
    if (!bus) {
        if (done) done(false, {});
        return;
    }
    bus->Call(kService, static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [bus, done = std::move(done)](const shared::XBusMessage& m) {
                  const xserver::UniqueFd got = bus->takeIncomingFd();
                  shared::WebDataReply r{};
                  std::memcpy(&r, m.payload_, sizeof(r));
                  if (done) done(r.ok_ == 1, got ? readAll(got.get()) : std::string{});
              },
              std::move(fd));
}

std::vector<std::vector<std::string>> lines(const std::string& text) {
    std::vector<std::vector<std::string>> out;
    for (size_t at = 0; at < text.size();) {
        size_t eol = text.find('\n', at);
        if (eol == std::string::npos) eol = text.size();
        std::vector<std::string>& f = out.emplace_back();
        for (size_t p = at;;) {
            const size_t tab = text.find('\t', p);
            if (tab == std::string::npos || tab > eol) {
                f.push_back(text.substr(p, eol - p));
                break;
            }
            f.push_back(text.substr(p, tab - p));
            p = tab + 1;
        }
        at = eol + 1;
    }
    return out;
}

shared::WebDataRequest request(const std::string& query, uint32_t most, uint32_t flags = 0) {
    shared::WebDataRequest req{};
    req.flags_ = flags;
    req.limit_ = most;
    std::strncpy(req.query_, query.c_str(), sizeof(req.query_) - 1);
    return req;
}

bool oneLine(const std::string& s) { return s.find('\n') == std::string::npos; }

}  // namespace

void setBookmark(const std::string& url, const std::string& title, bool add, std::function<void(bool)> done) noexcept {
    xserver::UniqueFd text = oneLine(url) ? textObject(url + "\n" + (oneLine(title) ? title : std::string{}) + "\n") : xserver::UniqueFd{};
    if (!text) {
        if (done) done(false);
        return;
    }
    call(WebDataOpcode::Bookmark, request({}, 0, add ? shared::kWebDataAdd : 0u), std::move(text),
         [done = std::move(done)](bool ok, std::string) { if (done) done(ok); });
}

void bookmarks(std::function<void(std::vector<Page>)> done) noexcept {
    call(WebDataOpcode::Bookmarks, request({}, 0), std::nullopt, [done = std::move(done)](bool, std::string text) {
        std::vector<Page> out;
        for (auto& f : lines(text))
            if (f.size() >= 2) out.push_back({f[0], f[1], 0, 0, true});
        if (done) done(std::move(out));
    });
}

void visited(const std::string& url, const std::string& title) noexcept {
    if (!oneLine(url)) return;
    xserver::UniqueFd text = textObject(url + "\n" + (oneLine(title) ? title : std::string{}) + "\n");
    if (text) call(WebDataOpcode::Visit, request({}, 0), std::move(text), nullptr);
}

void history(const std::string& query, uint32_t most, std::function<void(std::vector<Page>)> done) noexcept {
    call(WebDataOpcode::History, request(query, most), std::nullopt, [done = std::move(done)](bool, std::string text) {
        std::vector<Page> out;
        for (auto& f : lines(text))
            if (f.size() >= 4)
                out.push_back({f[0], f[1], std::strtoull(f[2].c_str(), nullptr, 10),
                               static_cast<uint32_t>(std::strtoul(f[3].c_str(), nullptr, 10)), false});
        if (done) done(std::move(out));
    });
}

void suggest(const std::string& typed, uint32_t most, std::function<void(std::vector<Page>)> done) noexcept {
    call(WebDataOpcode::Suggest, request(typed, most), std::nullopt, [done = std::move(done)](bool, std::string text) {
        std::vector<Page> out;
        for (auto& f : lines(text))
            if (f.size() >= 3) out.push_back({f[1], f[2], 0, 0, f[0] == "b"});
        if (done) done(std::move(out));
    });
}

void forget(const std::string& url, std::function<void(bool)> done) noexcept {
    std::optional<xserver::UniqueFd> text;
    if (!url.empty()) {
        xserver::UniqueFd t = oneLine(url) ? textObject(url + "\n") : xserver::UniqueFd{};
        if (!t) {
            if (done) done(false);
            return;
        }
        text = std::move(t);
    }
    call(WebDataOpcode::Forget, request({}, 0), std::move(text), [done = std::move(done)](bool ok, std::string) { if (done) done(ok); });
}

bool isChange(const char* service, uint32_t opcode) noexcept {
    return std::strcmp(service, kService) == 0 && opcode == static_cast<uint32_t>(WebDataOpcode::Changed);
}

}  // namespace fbx::xkit::webdata
