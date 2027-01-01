#include <algorithm>
#include <poll.h>
#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <optional>
#include "xkit/fetch.h"
#include "xkit/application.h"
#include "xkit/xbus_client.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <future>
#include <atomic>
#include <cerrno>
#include <mutex>
#include <thread>
#include <unordered_map>
#include "xserver/ipc_socket.h"
#include <memory>

namespace fbx::xkit {

namespace {

// The body xfetch attached to the reply (read-only shm; at most its stated size).
std::string readBody(int fd, uint64_t size) {
    std::string body;
    struct stat st{};
    if (fd < 0 || ::fstat(fd, &st) != 0 || st.st_size < 0) return body;
    size_t want = std::min<uint64_t>(size, static_cast<uint64_t>(st.st_size));
    body.resize(want);
    size_t got = 0;
    while (got < want) {
        ssize_t r = ::pread(fd, body.data() + got, want - got, static_cast<off_t>(got));
        if (r <= 0) break;
        got += static_cast<size_t>(r);
    }
    body.resize(got);
    return body;
}

}  // namespace

namespace {

// The request for `url` (or a kFetchPost's whole request, in a descriptor; or a URL too
// long for the message, in one). False: `failed` says why it can't be sent.
bool buildRequest(const std::string& url, uint32_t flags, const std::string* post, shared::FetchRequest& req,
                  std::optional<xserver::UniqueFd>& long_url, FetchResult& failed) noexcept {
    req = shared::FetchRequest{};
    req.flags_ = flags;
    if (post) {
        xserver::UniqueFd fd(shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
        void* map = MAP_FAILED;
        if (fd && !post->empty() && ::ftruncate(fd.get(), static_cast<off_t>(post->size())) == 0)
            map = ::mmap(nullptr, post->size(), PROT_WRITE, MAP_SHARED, fd.get(), 0);
        if (map == MAP_FAILED) {
            failed.status = shared::FetchStatus::BadRequest;
            return false;
        }
        std::memcpy(map, post->data(), post->size());
        ::munmap(map, post->size());
        if (!(flags & shared::kFetchScript)) req.flags_ |= shared::kFetchPost;   // a script's request says so itself
        long_url = std::move(fd);
    } else if (url.size() < sizeof(req.url_)) {
        std::strncpy(req.url_, url.c_str(), sizeof(req.url_) - 1);
    } else {
        // Too long for the message. Browsing can send it in a descriptor; anything else
        // would be truncated, and we never fetch a different URL.
        xserver::UniqueFd fd((flags & shared::kFetchWeb) ? shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600) : -1);
        void* map = MAP_FAILED;
        if (fd && ::ftruncate(fd.get(), static_cast<off_t>(url.size())) == 0)
            map = ::mmap(nullptr, url.size(), PROT_WRITE, MAP_SHARED, fd.get(), 0);
        if (map == MAP_FAILED) {
            failed.status = shared::FetchStatus::BadRequest;
            return false;
        }
        std::memcpy(map, url.data(), url.size());
        ::munmap(map, url.size());
        req.flags_ |= shared::kFetchUrlInFd;
        long_url = std::move(fd);
    }
    return true;
}

// The broker's answer, and the body xfetch attached to it.
FetchResult resultOf(const shared::XBusMessage& m, const xserver::UniqueFd& fd) noexcept {
    shared::FetchReply rep{};
    std::memcpy(&rep, m.payload_, sizeof(rep));
    FetchResult r;
    r.status = static_cast<shared::FetchStatus>(rep.status_);
    r.http_status = rep.http_status_;
    r.from_cache = rep.from_cache_ != 0;
    if (r.ok() || r.status == shared::FetchStatus::Download) {
        if (fd) r.body = readBody(fd.get(), rep.size_);
        else r.status = shared::FetchStatus::NetworkError;   // ok without a body
    }
    return r;
}

// `post`: the whole request for a kFetchPost, in a descriptor.
void fetchWithFlags(const std::string& url, uint32_t flags, std::function<void(FetchResult)> done,
                    const std::string* post = nullptr) noexcept {
    XBusClient* bus = XApplication::getBus();
    if (!bus) { if (done) done({}); return; }
    shared::FetchRequest req{};
    std::optional<xserver::UniqueFd> long_url;
    FetchResult failed;
    if (!buildRequest(url, flags, post, req, long_url, failed)) {
        if (done) done(std::move(failed));
        return;
    }
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::Get),
              {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [bus, done = std::move(done)](const shared::XBusMessage& m) {
                  const xserver::UniqueFd fd = bus->takeIncomingFd();
                  if (done) done(resultOf(m, fd));
              },
              std::move(long_url));
}

// ── The fetch channel ──
// A connection of the app's own for its web fetches, apart from its window's: sent from
// the thread that wants one, answered on a thread of its own. Through the window's, each
// waited for the UI thread twice, to be sent and to be answered: on a page whose scripts
// were running that was half a second a picture (aladin.co.kr's took 530 ms to xfetch's 100).
struct FetchChannel {
    std::shared_ptr<xserver::IpcSocket> socket;
    std::mutex mutex;
    uint32_t next = 1;
    bool dead = false;
    std::unordered_map<uint32_t, std::function<void(const shared::XBusMessage*, xserver::UniqueFd)>> pending;

    void read() {
        while (true) {
            auto got = socket->receiveMessage();
            if (!got) {
                const int e = got.error().value();
                if (e == EAGAIN || e == EWOULDBLOCK || e == EINTR) continue;
                break;
            }
            auto& [data, fd] = *got;
            if (data.size() < sizeof(shared::XBusMessage)) continue;
            shared::XBusMessage msg;
            std::memcpy(&msg, data.data(), sizeof(msg));
            if (msg.magic_ != shared::XBUS_MAGIC) continue;
            std::function<void(const shared::XBusMessage*, xserver::UniqueFd)> cb;
            {
                std::lock_guard<std::mutex> lock(mutex);
                auto it = pending.find(msg.transaction_id_);
                if (it == pending.end()) continue;   // a broadcast: the window's business
                cb = std::move(it->second);
                pending.erase(it);
            }
            cb(&msg, std::move(fd));
        }
        // Gone: whatever's waiting hears nothing came.
        std::unordered_map<uint32_t, std::function<void(const shared::XBusMessage*, xserver::UniqueFd)>> left;
        {
            std::lock_guard<std::mutex> lock(mutex);
            dead = true;
            left.swap(pending);
        }
        for (auto& [id, cb] : left) cb(nullptr, {});
    }

    // False: not sent (the channel's gone), and `done` isn't called.
    bool call(const shared::FetchRequest& req, std::optional<xserver::UniqueFd> fd,
              std::function<void(const shared::XBusMessage*, xserver::UniqueFd)> done) {
        shared::XBusMessage msg{};
        msg.magic_ = shared::XBUS_MAGIC;
        std::strncpy(msg.service_name_, "com.freebsdx.Fetch", sizeof(msg.service_name_) - 1);
        msg.opcode_ = static_cast<uint32_t>(shared::FetchOpcode::Get);
        std::memcpy(msg.payload_, &req, sizeof(req));
        std::lock_guard<std::mutex> lock(mutex);
        if (dead) return false;
        msg.transaction_id_ = next++;
        pending[msg.transaction_id_] = std::move(done);
        if (!socket->sendMessage({reinterpret_cast<const uint8_t*>(&msg), sizeof(msg)}, fd ? fd->get() : -1)) {
            pending.erase(msg.transaction_id_);
            return false;
        }
        return true;
    }
};

std::atomic<bool> g_channel_wanted{false};
std::atomic<FetchChannel*> g_channel{nullptr};   // made once, kept for the process's life

}  // namespace

void useFetchChannel() noexcept { g_channel_wanted = true; }

namespace detail {

bool fetchChannelWanted() noexcept { return g_channel_wanted.load(); }

int openFetchChannel(const std::string& socket_path) noexcept {
    if (g_channel.load()) return g_channel.load()->socket->fd();
    auto socket = std::make_shared<xserver::IpcSocket>(socket_path);
    if (!socket->connect()) return -1;
    auto* channel = new FetchChannel;
    channel->socket = std::move(socket);
    try {
        std::thread([channel] { channel->read(); }).detach();
    } catch (...) {
        return -1;   // (leaked: it's never used)
    }
    g_channel = channel;
    return channel->socket->fd();
}

}  // namespace detail

void fetch(const std::string& url, std::function<void(FetchResult)> done) noexcept {
    fetchWithFlags(url, 0, std::move(done));
}

namespace {

// A web answer's body taken apart into `out`: "<final url>\n<content type>\n", for a
// script's request "<n>\n" and n bytes of "name: value\r\n" headers, then the body itself.
bool splitWebBody(const std::string& body, bool script, WebFetchResult& out) noexcept {
    // "<final url>\n<content type>\n<body>"
    const size_t first = body.find('\n');
    const size_t second = first == std::string::npos ? std::string::npos : body.find('\n', first + 1);
    if (second == std::string::npos) {
        out.status = shared::FetchStatus::NetworkError;
        return false;
    }
    out.final_url = body.substr(0, first);
    out.content_type = body.substr(first + 1, second - first - 1);
    out.body = body.substr(second + 1);
    if (script) {
        // "<n>\n" and n bytes of "name: value\r\n" headers, then the body.
        const size_t eol = out.body.find('\n');
        const size_t n = eol == std::string::npos ? std::string::npos : static_cast<size_t>(std::strtoull(out.body.c_str(), nullptr, 10));
        if (eol == std::string::npos || n > out.body.size() - eol - 1) {
            out.status = shared::FetchStatus::NetworkError;
            return false;
        }
        const std::string block = out.body.substr(eol + 1, n);
        out.body.erase(0, eol + 1 + n);
        size_t at = 0;
        while (at < block.size()) {
            size_t end = block.find("\r\n", at);
            if (end == std::string::npos) end = block.size();
            const std::string line = block.substr(at, end - at);
            const size_t colon = line.find(':');
            if (colon != std::string::npos) out.headers.emplace_back(line.substr(0, colon), line.substr(colon + 2 <= line.size() ? colon + 2 : line.size()));
            at = end + 2;
        }
    }
    return true;
}

WebFetchResult webBlocking(const std::string& url, std::optional<std::string> post, std::chrono::milliseconds timeout, bool cookies = false,
                           bool script = false, bool navigate = false, bool keep = false) noexcept {
    WebFetchResult out;
    // On the UI thread only through the channel, answered on a thread of its own (the
    // window's connection would be waiting on this thread).
    const bool ui = XApplication::onUiThread();
    if (ui && !g_channel.load()) return out;
    auto promise = std::make_shared<std::promise<FetchResult>>();
    auto future = promise->get_future();
    const uint32_t flags = shared::kFetchWeb | (cookies ? shared::kFetchCookies : 0u) | (script ? shared::kFetchScript : 0u) |
                           (navigate ? shared::kFetchNavigate : 0u) | (keep ? shared::kFetchKeep : 0u);
    bool sent = false;
    if (FetchChannel* channel = g_channel.load()) {
        shared::FetchRequest req{};
        std::optional<xserver::UniqueFd> long_url;
        FetchResult failed;
        if (!buildRequest(url, flags, post ? &*post : nullptr, req, long_url, failed)) return out;
        sent = channel->call(req, std::move(long_url), [promise](const shared::XBusMessage* m, xserver::UniqueFd fd) {
            promise->set_value(m ? resultOf(*m, fd) : FetchResult{});
        });
    }
    if (!sent && ui) return out;
    if (!sent)
        XApplication::post([url, promise, post = std::move(post), flags] {
            fetchWithFlags(url, flags, [promise](FetchResult r) { promise->set_value(std::move(r)); }, post ? &*post : nullptr);
        });
    if (future.wait_for(timeout) != std::future_status::ready) return out;
    FetchResult r = future.get();
    out.status = r.status;
    out.http_status = r.http_status;
    if (r.status == shared::FetchStatus::Download) {
        // "<final url>\n<content type>\n<size, or empty>\n<file name, or empty>\n", then
        // "attachment\n" if it said it's one (an older compositor: nothing).
        std::vector<std::string> lines;
        for (size_t at = 0; at < r.body.size();) {
            const size_t eol = r.body.find('\n', at);
            if (eol == std::string::npos) break;
            lines.push_back(r.body.substr(at, eol - at));
            at = eol + 1;
        }
        if (lines.size() < 4) {
            out.status = shared::FetchStatus::NetworkError;
            return out;
        }
        out.final_url = lines[0];
        out.content_type = lines[1];
        out.download_size = std::strtoull(lines[2].c_str(), nullptr, 10);
        out.download_name = lines[3];
        out.download_attachment = lines.size() > 4 && lines[4] == "attachment";
        return out;
    }
    if (!r.ok()) return out;
    (void)splitWebBody(r.body, script, out);
    return out;
}

}  // namespace

namespace {

// What a page's site keeps (`which`: its cookies, or its storage), read or, with `set`, changed.
std::optional<std::string> askForPage(uint32_t which, const std::string& url, const std::string* set, std::chrono::milliseconds timeout, const char* how = "W") noexcept {
    FetchChannel* channel = g_channel.load();
    if (!channel || url.find('\n') != std::string::npos) return std::nullopt;   // the window's connection would wait on this thread
    const std::string text = url + "\n" + (set ? how + *set : std::string("R"));
    shared::FetchRequest req{};
    req.flags_ = shared::kFetchWeb | shared::kFetchCookies | which;
    xserver::UniqueFd fd(shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
    void* map = MAP_FAILED;
    if (fd && ::ftruncate(fd.get(), static_cast<off_t>(text.size())) == 0)
        map = ::mmap(nullptr, text.size(), PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (map == MAP_FAILED) return std::nullopt;
    std::memcpy(map, text.data(), text.size());
    ::munmap(map, text.size());
    auto promise = std::make_shared<std::promise<FetchResult>>();
    auto future = promise->get_future();
    if (!channel->call(req, std::move(fd), [promise](const shared::XBusMessage* m, xserver::UniqueFd got) {
            promise->set_value(m ? resultOf(*m, got) : FetchResult{});
        }))
        return std::nullopt;
    if (future.wait_for(timeout) != std::future_status::ready) return std::nullopt;
    FetchResult r = future.get();
    if (!r.ok()) return std::nullopt;
    // "<page url>\ntext/plain\n<cookies>"
    const size_t first = r.body.find('\n');
    const size_t second = first == std::string::npos ? std::string::npos : r.body.find('\n', first + 1);
    if (second == std::string::npos) return std::nullopt;
    return r.body.substr(second + 1);
}

}  // namespace

std::optional<std::string> documentCookie(const std::string& url, const std::string* set, std::chrono::milliseconds timeout) noexcept {
    return askForPage(shared::kFetchDocCookie, url, set, timeout);
}

std::optional<std::string> siteStorage(const std::string& url, const std::string* changes, std::chrono::milliseconds timeout) noexcept {
    return askForPage(shared::kFetchDocStorage, url, changes, timeout);
}

std::optional<std::string> siteDatabaseBlocking(const std::string& url, const std::string& request, std::chrono::milliseconds timeout) noexcept {
    return askForPage(shared::kFetchDocStorage, url, &request, timeout, "I");
}

WebFetchResult fetchWebBlocking(const std::string& url, std::chrono::milliseconds timeout) noexcept {
    return webBlocking(url, std::nullopt, timeout);
}

WebFetchResult fetchWebBlocking(const std::string& url, bool cookies, std::chrono::milliseconds timeout) noexcept {
    return webBlocking(url, std::nullopt, timeout, cookies);
}

WebFetchResult fetchPageBlocking(const std::string& url, bool cookies, std::chrono::milliseconds timeout) noexcept {
    return webBlocking(url, std::nullopt, timeout, cookies, false, true);
}

namespace {

// A text in an anonymous memory object, to go with a request.
xserver::UniqueFd textObject(const std::string& text) {
    xserver::UniqueFd fd(shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
    if (!fd || ::ftruncate(fd.get(), static_cast<off_t>(text.size())) != 0) return {};
    void* map = ::mmap(nullptr, text.size(), PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (map == MAP_FAILED) return {};
    std::memcpy(map, text.data(), text.size());
    ::munmap(map, text.size());
    return fd;
}

void downloadCall(shared::FetchOpcode op, const shared::FetchRequest& req, std::optional<xserver::UniqueFd> fd,
                  std::function<void(FetchResult)> done) {
    XBusClient* bus = XApplication::getBus();
    if (!bus) {
        if (done) done({});
        return;
    }
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [bus, done = std::move(done)](const shared::XBusMessage& m) {
                  const xserver::UniqueFd got = bus->takeIncomingFd();
                  FetchResult r = resultOf(m, got);
                  if (done) done(std::move(r));
              },
              std::move(fd));
}

}  // namespace

void startDownload(const std::string& url, const std::string& name, bool cookies,
                   std::function<void(std::optional<DownloadInfo>)> done, bool ask) noexcept {
    if (url.find('\n') != std::string::npos || name.find('\n') != std::string::npos) {
        if (done) done(std::nullopt);
        return;
    }
    xserver::UniqueFd asked = textObject(url + "\n" + name + "\n");
    if (!asked) {
        if (done) done(std::nullopt);
        return;
    }
    shared::FetchRequest req{};
    req.flags_ = (cookies ? shared::kFetchCookies : 0u) | (ask ? shared::kDownloadAskWhere : 0u);
    downloadCall(shared::FetchOpcode::Download, req, std::move(asked), [done = std::move(done)](FetchResult r) {
        if (r.status == shared::FetchStatus::Cancelled) {
            DownloadInfo none;
            none.state = shared::DownloadState::Cancelled;
            if (done) done(none);
            return;
        }
        // "<id>\n<file name>\n"
        const size_t eol = r.body.find('\n');
        if (!r.ok() || eol == std::string::npos) {
            if (done) done(std::nullopt);
            return;
        }
        DownloadInfo d;
        d.id = static_cast<uint32_t>(std::strtoul(r.body.c_str(), nullptr, 10));
        d.name = r.body.substr(eol + 1);
        if (!d.name.empty() && d.name.back() == '\n') d.name.pop_back();
        if (done) done(d);
    });
}

void listDownloads(std::function<void(std::vector<DownloadInfo>)> done) noexcept {
    downloadCall(shared::FetchOpcode::DownloadList, {}, std::nullopt, [done = std::move(done)](FetchResult r) {
        std::vector<DownloadInfo> out;
        // "<id>\t<state>\t<received>\t<total>\t<file name>\n" each
        for (size_t at = 0; r.ok() && at < r.body.size();) {
            size_t eol = r.body.find('\n', at);
            if (eol == std::string::npos) eol = r.body.size();
            const std::string line = r.body.substr(at, eol - at);
            at = eol + 1;
            std::vector<std::string> f;
            for (size_t p = 0, tab; f.size() < 4 && (tab = line.find('\t', p)) != std::string::npos; p = tab + 1) f.push_back(line.substr(p, tab - p));
            if (f.size() < 4) continue;
            size_t name_at = 0;
            for (int i = 0; i < 4; ++i) name_at = line.find('\t', name_at) + 1;
            DownloadInfo d;
            d.id = static_cast<uint32_t>(std::strtoul(f[0].c_str(), nullptr, 10));
            d.state = static_cast<shared::DownloadState>(std::strtoul(f[1].c_str(), nullptr, 10));
            d.received = std::strtoull(f[2].c_str(), nullptr, 10);
            d.total = std::strtoull(f[3].c_str(), nullptr, 10);
            d.name = line.substr(name_at);
            out.push_back(std::move(d));
        }
        if (done) done(std::move(out));
    });
}

void clearCookies(std::function<void(bool)> done) noexcept {
    downloadCall(shared::FetchOpcode::ClearCookies, {}, std::nullopt, [done = std::move(done)](FetchResult r) {
        if (done) done(r.ok());
    });
}

void clearKeptFiles(std::function<void(bool)> done) noexcept {
    downloadCall(shared::FetchOpcode::ClearKept, {}, std::nullopt, [done = std::move(done)](FetchResult r) {
        if (done) done(r.ok());
    });
}

void cancelDownload(uint32_t id) noexcept {
    shared::FetchRequest req{};
    req.flags_ = id;
    downloadCall(shared::FetchOpcode::DownloadCancel, req, std::nullopt, nullptr);
}

void openDownload(uint32_t id, bool file) noexcept {
    shared::FetchRequest req{};
    req.flags_ = id;
    req.url_[0] = file ? shared::kDownloadOpenFile : '\0';
    downloadCall(shared::FetchOpcode::DownloadOpen, req, std::nullopt, nullptr);
}

WebFetchResult fetchFileBlocking(const std::string& url, bool cookies, const std::string& referrer, std::chrono::milliseconds timeout) noexcept {
    if (referrer.empty()) return webBlocking(url, std::nullopt, timeout, cookies, false, false, true);
    if (url.find('\n') != std::string::npos || referrer.find_first_of("\r\n") != std::string::npos) return {};
    return webBlocking(url, "GET\n" + url + "\nReferer: " + referrer + "\n\n", timeout, cookies, true, false, true);
}

WebFetchResult postWebBlocking(const std::string& url, const std::string& content_type, const std::string& body,
                               std::chrono::milliseconds timeout) noexcept {
    if (url.find('\n') != std::string::npos || content_type.find_first_of("\r\n") != std::string::npos) return {};
    return webBlocking(url, url + "\n" + content_type + "\n" + body, timeout, true);
}

WebFetchResult postWebBlocking(const std::string& url, const std::string& content_type, const std::string& body, bool cookies,
                               std::chrono::milliseconds timeout) noexcept {
    if (url.find('\n') != std::string::npos || content_type.find_first_of("\r\n") != std::string::npos) return {};
    return webBlocking(url, url + "\n" + content_type + "\n" + body, timeout, cookies);
}

WebFetchResult scriptWebBlocking(const std::string& method, const std::string& url, const std::vector<std::pair<std::string, std::string>>& headers,
                                 const std::string& body, bool cookies, std::chrono::milliseconds timeout) noexcept {
    if (method.find('\n') != std::string::npos || url.find('\n') != std::string::npos) return {};
    std::string request = method + "\n" + url + "\n";
    for (const auto& [name, value] : headers) {
        if (name.find_first_of("\r\n:") != std::string::npos || value.find_first_of("\r\n") != std::string::npos) continue;
        request += name + ": " + value + "\n";
    }
    request += "\n" + body;
    return webBlocking(url, std::move(request), timeout, cookies, true);
}

WebFetchStream scriptWebStreamBlocking(const std::string& method, const std::string& url, const std::vector<std::pair<std::string, std::string>>& headers,
                                       const std::string& body, bool cookies, std::chrono::milliseconds timeout) noexcept {
    WebFetchStream out;
    FetchChannel* channel = g_channel.load();
    if (!channel || XApplication::onUiThread() || method.find('\n') != std::string::npos || url.find('\n') != std::string::npos) {
        out.head = scriptWebBlocking(method, url, headers, body, cookies, timeout);
        return out;
    }
    std::string request = method + "\n" + url + "\n";
    for (const auto& [name, value] : headers) {
        if (name.find_first_of("\r\n:") != std::string::npos || value.find_first_of("\r\n") != std::string::npos) continue;
        request += name + ": " + value + "\n";
    }
    request += "\n" + body;
    // Either the whole answer, or what it is and the stream its body comes on.
    struct Got {
        FetchResult       whole;
        uint32_t          http_status = 0;
        xserver::UniqueFd stream;
    };
    auto promise = std::make_shared<std::promise<Got>>();
    auto future = promise->get_future();
    shared::FetchRequest req{};
    std::optional<xserver::UniqueFd> long_url;
    FetchResult failed;
    const uint32_t flags = shared::kFetchWeb | (cookies ? shared::kFetchCookies : 0u) | shared::kFetchScript | shared::kFetchStream;
    if (!buildRequest(url, flags, &request, req, long_url, failed)) return out;
    const bool sent = channel->call(req, std::move(long_url), [promise](const shared::XBusMessage* m, xserver::UniqueFd fd) {
        Got got;
        if (m) {
            shared::FetchReply rep{};
            std::memcpy(&rep, m->payload_, sizeof(rep));
            if (rep.streamed_ == 1 && rep.status_ == static_cast<int32_t>(shared::FetchStatus::Ok) && fd) {
                got.http_status = rep.http_status_;
                got.stream = std::move(fd);
            } else {
                got.whole = resultOf(*m, fd);
            }
        }
        promise->set_value(std::move(got));
    });
    if (!sent || future.wait_for(timeout) != std::future_status::ready) return out;
    Got got = future.get();
    if (!got.stream) {
        out.head.status = got.whole.status;
        out.head.http_status = got.whole.http_status;
        if (got.whole.ok()) (void)splitWebBody(got.whole.body, true, out.head);
        return out;
    }
    // Its head is first on the stream.
    const auto head = shared::fetch_stream::readMessage(got.stream.get(), out.reader_);
    out.head.http_status = got.http_status;
    if (!head || head->kind != 'H') {
        out.head.status = shared::FetchStatus::NetworkError;
        return out;
    }
    out.head.status = shared::FetchStatus::Ok;
    if (splitWebBody(head->payload, true, out.head)) out.stream = std::move(got.stream);
    return out;
}

WebFetchStream::Piece WebFetchStream::next(std::string& out, std::chrono::milliseconds wait) noexcept {
    if (ended_ || !stream) return std::exchange(ended_, Piece::Failed) == Piece::End ? Piece::End : Piece::Failed;
    bool any = false;
    for (;;) {
        // Whatever has come, all of it.
        while (auto m = reader_.next()) {
            if (m->kind == 'D') {
                out += m->payload;
                any = true;
                continue;
            }
            stream.reset();
            const Piece how = m->kind == 'E' ? Piece::End : Piece::Failed;
            if (!any) return how;
            ended_ = how;   // said next time: what came before it first
            return Piece::Data;
        }
        if (any) return Piece::Data;
        if (reader_.bad()) {
            stream.reset();
            return Piece::Failed;
        }
        pollfd p{stream.get(), POLLIN, 0};
        const int ready = ::poll(&p, 1, wait.count() < 0 ? -1 : static_cast<int>(std::min<long long>(wait.count(), 1 << 30)));
        if (ready == 0) return Piece::Waiting;
        if (ready < 0 && errno == EINTR) continue;
        char buf[65536];
        const ssize_t got = ready < 0 ? -1 : ::read(stream.get(), buf, sizeof(buf));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) {   // ended without saying how: it stopped short
            stream.reset();
            return Piece::Failed;
        }
        reader_.feed(std::string_view(buf, static_cast<size_t>(got)));
    }
}

static void sendBrowsing(shared::FetchOpcode op, const std::string& state, std::function<void(bool)> done, uint32_t flags = 0) noexcept;

void handOffBrowsing(const std::string& state, std::function<void(bool)> done) noexcept {
    sendBrowsing(shared::FetchOpcode::Handoff, state, std::move(done));
}

void openTab(const std::string& state, std::function<void(bool)> done, bool behind) noexcept {
    sendBrowsing(shared::FetchOpcode::TabOpen, state, std::move(done), behind ? shared::kTabBehind : 0);
}

void showTab(uint32_t index, std::function<void(bool)> done) noexcept {
    XBusClient* bus = XApplication::getBus();
    if (!bus) {
        if (done) done(false);
        return;
    }
    shared::FetchRequest req{};
    req.flags_ = index;
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::TabShow), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [done = std::move(done)](const shared::XBusMessage& m) {
                  shared::FetchReply rep{};
                  std::memcpy(&rep, m.payload_, sizeof(rep));
                  if (done) done(rep.status_ == static_cast<int32_t>(shared::FetchStatus::Ok));
              });
}

void moveTab(uint32_t from, uint32_t to, std::function<void(bool)> done) noexcept {
    XBusClient* bus = XApplication::getBus();
    if (!bus || from > 0xffff || to > 0xffff) {
        if (done) done(false);
        return;
    }
    shared::FetchRequest req{};
    req.flags_ = (from << 16) | to;
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::TabMove), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [done = std::move(done)](const shared::XBusMessage& m) {
                  shared::FetchReply rep{};
                  std::memcpy(&rep, m.payload_, sizeof(rep));
                  if (done) done(rep.status_ == static_cast<int32_t>(shared::FetchStatus::Ok));
              });
}

void listTabs(std::function<void(std::optional<TabGroup>)> done) noexcept {
    XBusClient* bus = XApplication::getBus();
    if (!bus) {
        if (done) done(std::nullopt);
        return;
    }
    shared::FetchRequest req{};
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::TabList), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [bus, done = std::move(done)](const shared::XBusMessage& m) {
                  shared::FetchReply rep{};
                  std::memcpy(&rep, m.payload_, sizeof(rep));
                  auto fd = bus->takeIncomingFd();
                  std::optional<std::string> text;
                  if (rep.status_ == static_cast<int32_t>(shared::FetchStatus::Ok) && fd) text = readBody(fd.get(), rep.size_);
                  if (!text) {
                      if (done) done(std::nullopt);
                      return;
                  }
                  std::vector<std::string> lines;
                  for (size_t at = 0; at < text->size();) {
                      size_t eol = text->find('\n', at);
                      if (eol == std::string::npos) eol = text->size();
                      lines.push_back(text->substr(at, eol - at));
                      at = eol + 1;
                  }
                  if (lines.empty()) {
                      if (done) done(std::nullopt);
                      return;
                  }
                  TabGroup group;
                  char* at = lines[0].data();   // "<own index> <id> <id>..."
                  group.shown = std::strtoul(at, &at, 10);
                  for (size_t i = 1; i < lines.size(); ++i) group.ids.push_back(static_cast<uint32_t>(std::strtoul(at, &at, 10)));
                  lines.erase(lines.begin());
                  group.titles = std::move(lines);
                  if (done) done(std::move(group));
              });
}

void saveTabState(const std::string& state) noexcept {
    sendBrowsing(shared::FetchOpcode::TabState, state, nullptr);
}

void closeTab(uint32_t id, std::function<void(bool)> done) noexcept {
    XBusClient* bus = XApplication::getBus();
    if (!bus) {
        if (done) done(false);
        return;
    }
    shared::FetchRequest req{};
    req.flags_ = id;
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::TabClose), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [done = std::move(done)](const shared::XBusMessage& m) {
                  shared::FetchReply rep{};
                  std::memcpy(&rep, m.payload_, sizeof(rep));
                  if (done) done(rep.status_ == static_cast<int32_t>(shared::FetchStatus::Ok));
              });
}

// A request whose answer is text attached (nothing if it says no).
static void askText(shared::FetchOpcode op, std::function<void(std::optional<std::string>)> done, uint32_t flags = 0) noexcept {
    XBusClient* bus = XApplication::getBus();
    if (!bus) {
        if (done) done(std::nullopt);
        return;
    }
    shared::FetchRequest req{};
    req.flags_ = flags;
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [bus, done = std::move(done)](const shared::XBusMessage& m) {
                  shared::FetchReply rep{};
                  std::memcpy(&rep, m.payload_, sizeof(rep));
                  auto fd = bus->takeIncomingFd();
                  std::optional<std::string> text;
                  if (rep.status_ == static_cast<int32_t>(shared::FetchStatus::Ok) && fd) text = readBody(fd.get(), rep.size_);
                  if (done) done(std::move(text));
              });
}

void reopenClosedTab(std::function<void(std::optional<std::string>)> done) noexcept {
    askText(shared::FetchOpcode::TabReopen, std::move(done));
}

void restoreSession(std::function<void(std::vector<std::string>)> done, bool look) noexcept {
    askText(shared::FetchOpcode::SessionRestore, [done = std::move(done)](std::optional<std::string> text) {
        // "<length>\n<state>" each (as xserver/tab_session.h packs them).
        std::vector<std::string> states;
        std::string_view rest = text ? std::string_view(*text) : std::string_view{};
        while (!rest.empty() && states.size() < 100) {
            const size_t eol = rest.find('\n');
            if (eol == std::string_view::npos || eol == 0 || eol > 7) break;
            const size_t n = std::strtoul(std::string(rest.substr(0, eol)).c_str(), nullptr, 10);
            rest.remove_prefix(eol + 1);
            if (n == 0 || n > rest.size()) break;
            states.emplace_back(rest.substr(0, n));
            rest.remove_prefix(n);
        }
        if (done) done(std::move(states));
    }, look ? shared::kSessionLook : 0);
}

static void sendBrowsing(shared::FetchOpcode op, const std::string& state, std::function<void(bool)> done, uint32_t flags) noexcept {
    XBusClient* bus = XApplication::getBus();
    xserver::UniqueFd fd(bus && !state.empty() ? shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600) : -1);
    void* map = MAP_FAILED;
    if (fd && ::ftruncate(fd.get(), static_cast<off_t>(state.size())) == 0)
        map = ::mmap(nullptr, state.size(), PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (map == MAP_FAILED) {
        if (done) done(false);
        return;
    }
    std::memcpy(map, state.data(), state.size());
    ::munmap(map, state.size());
    shared::FetchRequest req{};
    req.flags_ = flags;
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(op),
              {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [done = std::move(done)](const shared::XBusMessage& m) {
                  shared::FetchReply rep{};
                  std::memcpy(&rep, m.payload_, sizeof(rep));
                  if (done) done(rep.status_ == static_cast<int32_t>(shared::FetchStatus::Ok));
              },
              std::move(fd));
}

void takeBrowsing(const std::string& token, std::function<void(std::optional<std::string>)> done) noexcept {
    XBusClient* bus = XApplication::getBus();
    shared::FetchRequest req{};
    if (!bus || token.empty() || token.size() >= sizeof(req.url_)) {
        if (done) done(std::nullopt);
        return;
    }
    std::memcpy(req.url_, token.data(), token.size());
    bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::TakeHandoff),
              {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
              [bus, done = std::move(done)](const shared::XBusMessage& m) {
                  shared::FetchReply rep{};
                  std::memcpy(&rep, m.payload_, sizeof(rep));
                  auto fd = bus->takeIncomingFd();
                  if (rep.status_ != static_cast<int32_t>(shared::FetchStatus::Ok) || !fd) {
                      if (done) done(std::nullopt);
                      return;
                  }
                  if (done) done(readBody(fd.get(), rep.size_));
              });
}

FetchResult fetchBlocking(const std::string& url, std::chrono::milliseconds timeout) noexcept {
    if (XApplication::onUiThread()) return {};
    auto promise = std::make_shared<std::promise<FetchResult>>();
    auto future = promise->get_future();
    XApplication::post([url, promise] {
        fetch(url, [promise](FetchResult r) { promise->set_value(std::move(r)); });
    });
    if (future.wait_for(timeout) != std::future_status::ready) return {};
    return future.get();
}

WebSocketResult openWebSocketBlocking(const std::string& url, const std::string& origin, const std::string& protocols, bool cookies,
                                      std::chrono::milliseconds timeout) noexcept {
    WebSocketResult failed;
    if (XApplication::onUiThread() || (url + origin + protocols).find('\n') != std::string::npos) return failed;
    const std::string asked = url + "\n" + origin + "\n" + protocols + "\n";
    xserver::UniqueFd fd(shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
    void* map = MAP_FAILED;
    if (fd && ::ftruncate(fd.get(), static_cast<off_t>(asked.size())) == 0)
        map = ::mmap(nullptr, asked.size(), PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (map == MAP_FAILED) return failed;
    std::memcpy(map, asked.data(), asked.size());
    ::munmap(map, asked.size());
    shared::FetchRequest req{};
    req.flags_ = cookies ? shared::kFetchCookies : 0;
    auto promise = std::make_shared<std::promise<WebSocketResult>>();
    auto future = promise->get_future();
    auto shared_fd = std::make_shared<xserver::UniqueFd>(std::move(fd));
    XApplication::post([req, promise, shared_fd] {
        XBusClient* bus = XApplication::getBus();
        if (!bus) { promise->set_value({}); return; }
        bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::WebSocket),
                  {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                  [bus, promise](const shared::XBusMessage& m) {
                      shared::FetchReply rep{};
                      std::memcpy(&rep, m.payload_, sizeof(rep));
                      WebSocketResult r;
                      r.status = static_cast<shared::FetchStatus>(rep.status_);
                      r.stream = bus->takeIncomingFd();
                      promise->set_value(std::move(r));
                  },
                  std::move(*shared_fd));
    });
    if (future.wait_for(timeout) != std::future_status::ready) return failed;
    return future.get();
}

ConnectResult connectBlocking(const std::string& host, uint16_t port, std::chrono::milliseconds timeout) noexcept {
    ConnectResult failed;
    shared::NetConnectRequest req{};
    if (XApplication::onUiThread() || host.size() >= sizeof(req.host_)) {
        failed.error = "can't connect from here";
        return failed;
    }
    req.port_ = port;
    std::strncpy(req.host_, host.c_str(), sizeof(req.host_) - 1);
    auto promise = std::make_shared<std::promise<ConnectResult>>();
    auto future = promise->get_future();
    XApplication::post([req, promise] {
        XBusClient* bus = XApplication::getBus();
        if (!bus) { ConnectResult none; none.error = "not connected"; promise->set_value(std::move(none)); return; }
        bus->Call("com.freebsdx.Fetch", static_cast<uint32_t>(shared::FetchOpcode::Connect),
                  {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                  [bus, promise](const shared::XBusMessage& m) {
                      shared::NetConnectReply rep{};
                      std::memcpy(&rep, m.payload_, sizeof(rep));
                      rep.error_[sizeof(rep.error_) - 1] = '\0';
                      ConnectResult r;
                      r.status = static_cast<shared::FetchStatus>(rep.status_);
                      r.error = rep.error_;
                      r.socket = bus->takeIncomingFd();
                      promise->set_value(std::move(r));
                  });
    });
    if (future.wait_for(timeout) != std::future_status::ready) {
        failed.error = "the connection timed out";
        return failed;
    }
    return future.get();
}

}  // namespace fbx::xkit
