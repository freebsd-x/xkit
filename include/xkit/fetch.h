#pragma once

#include "shared/fetch_stream.h"
#include "shared/protocol.h"
#include "xserver/unique_fd.h"
#include <utility>
#include <vector>
#include <cstdint>
#include <chrono>
#include <functional>
#include <optional>
#include <string>

// HTTP(S) for apps, through com.freebsdx.Fetch: a sandboxed app can't open
// sockets, so the compositor relays the request (if the app's host allowlist
// permits it — xserver/fetch_policy.h) to the xfetch daemon.
namespace fbx::xkit {

struct FetchResult {
    shared::FetchStatus status = shared::FetchStatus::Unavailable;
    uint32_t            http_status = 0;
    bool                from_cache = false;
    std::string         body;
    [[nodiscard]] bool ok() const noexcept { return status == shared::FetchStatus::Ok; }
};

// Asynchronous; call it on the UI thread. `done` runs on the UI thread.
void fetch(const std::string& url, std::function<void(FetchResult)> done) noexcept;

// Blocking, for worker threads only (on the UI thread it would wait on itself
// and returns Unavailable instead): hands the request to the UI thread and
// waits for the answer, up to `timeout`.
FetchResult fetchBlocking(const std::string& url,
                          std::chrono::milliseconds timeout = std::chrono::seconds(30)) noexcept;

// Browsing: any public web address, for the one client allowed to (fetch_policy.h).
// Blocking, for worker threads. Redirects are followed: `final_url` is where it ended up.
struct WebFetchResult {
    shared::FetchStatus status = shared::FetchStatus::Unavailable;
    uint32_t            http_status = 0;
    std::string         final_url;
    std::string         content_type;
    std::string         body;
    std::vector<std::pair<std::string, std::string>> headers;   // a script's request only (lower-case names)
    // status Download (fetchPageBlocking): the file's size if it said (else 0) and the name it gives.
    uint64_t            download_size = 0;
    std::string         download_name;
    bool                download_attachment = false;   // it said it's one (Content-Disposition)
    [[nodiscard]] bool ok() const noexcept { return status == shared::FetchStatus::Ok; }
};
WebFetchResult fetchWebBlocking(const std::string& url,
                                std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;
// The same, with cookies sent and kept (kFetchCookies): for pages, forms and the
// page's own site's files.
WebFetchResult fetchWebBlocking(const std::string& url, bool cookies,
                                std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;
// A page's file (a script, style sheet, picture or font): the same, but it may come from
// those kept between visits, and be kept, as its server allows (kFetchKeep). `referrer`:
// the Referer it's sent with, if any.
WebFetchResult fetchFileBlocking(const std::string& url, bool cookies, const std::string& referrer = {},
                                 std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;
// A form's POST, the same way, cookies with it: `content_type` is one a form sends (form-urlencoded,
// multipart/form-data or text/plain). The answer is followed like any page's.
WebFetchResult postWebBlocking(const std::string& url, const std::string& content_type, const std::string& body,
                               std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;
// A page gone to (fetchWebBlocking's, with kFetchNavigate): one that's a file to keep (an
// attachment, or a type the engine doesn't show) comes back as status Download, with its
// final_url, content_type, download_size and download_name, and nothing more is fetched.
WebFetchResult fetchPageBlocking(const std::string& url, bool cookies,
                                 std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;

// The Browser's downloads, which the compositor keeps (FetchOpcode::Download): a file in
// ~/Downloads, however big. UI thread; `done` is called on it.
struct DownloadInfo {
    uint32_t             id = 0;
    shared::DownloadState state = shared::DownloadState::Active;
    uint64_t             received = 0, total = 0;   // total 0: not known
    std::string          name;                      // the file's, in the folder
};
// Started (nothing if it couldn't be): `name` is the one suggested ("" for the address's).
// `ask`: the user picks where it goes (the shell's save dialog) first; not picked, `done`
// gets one with id 0 and state Cancelled.
void startDownload(const std::string& url, const std::string& name, bool cookies,
                   std::function<void(std::optional<DownloadInfo>)> done, bool ask = false) noexcept;
// Every site's cookies forgotten (the Browser's settings). `done(ok)` on the UI thread.
void clearCookies(std::function<void(bool)> done) noexcept;
// The pages' files kept between visits removed (the same).
void clearKeptFiles(std::function<void(bool)> done) noexcept;
void listDownloads(std::function<void(std::vector<DownloadInfo>)> done) noexcept;
void cancelDownload(uint32_t id) noexcept;
// The finished file opened with its app (`file`), or the Downloads folder in Files.
void openDownload(uint32_t id, bool file) noexcept;
// The same, choosing whether cookies go with it (a page's script posting to another site: not).
WebFetchResult postWebBlocking(const std::string& url, const std::string& content_type, const std::string& body, bool cookies,
                               std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;

// A script's request (fetch, XMLHttpRequest): any method the broker allows, the page's
// headers (the broker drops those a page may not set), and the response's headers back.
// (These may wait on the UI thread too once useFetchChannel's connection is open: a
// synchronous XMLHttpRequest's.)
WebFetchResult scriptWebBlocking(const std::string& method, const std::string& url,
                                 const std::vector<std::pair<std::string, std::string>>& headers, const std::string& body, bool cookies,
                                 std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;

// The same, its answer taken as it arrives where that can be (a video's bytes as they
// come, a chat's words as they're written): `head` is the answer without its body once
// the headers are in, and the body comes on `stream`, a piece each next(). No stream: the
// whole answer is in `head`, as scriptWebBlocking's (nothing of it had come when it ended,
// or it can't be streamed here). For worker threads only. Dropping it stops the transfer.
struct WebFetchStream {
    WebFetchResult    head;
    xserver::UniqueFd stream;
    enum class Piece { Data, End, Failed, Waiting };
    // Waits for the body's next bytes and appends all that have come to `out` (Data); End
    // once all of it has come; Failed if it stopped short. Nothing follows End or Failed.
    // Waiting: nothing came within `wait` (negative: as long as it takes), so whoever
    // reads can see whether it's still wanted.
    Piece next(std::string& out, std::chrono::milliseconds wait = std::chrono::milliseconds(-1)) noexcept;

    shared::fetch_stream::Reader reader_{shared::fetch_stream::kMaxHead};
    std::optional<Piece>         ended_;
};
WebFetchStream scriptWebStreamBlocking(const std::string& method, const std::string& url,
                                       const std::vector<std::pair<std::string, std::string>>& headers, const std::string& body, bool cookies,
                                       std::chrono::milliseconds timeout = std::chrono::seconds(60)) noexcept;

// document.cookie for a page at `url` (this process's site only): with `set` null, what
// its scripts may read; otherwise sets the cookie a script assigned and gives back "".
// Nothing if it couldn't be asked. Blocks, briefly: unlike the rest it may be called on
// the UI thread, where scripts run, once useFetchChannel's connection is open.
std::optional<std::string> documentCookie(const std::string& url, const std::string* set,
                                          std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) noexcept;
// The same way, what a page's address keeps with localStorage: with `changes` null, all of
// it; otherwise what its scripts changed, giving back "" (both as in shared/site_storage.h).
std::optional<std::string> siteStorage(const std::string& url, const std::string* changes,
                                       std::chrono::milliseconds timeout = std::chrono::seconds(2)) noexcept;
// And its IndexedDB: a request to the address's store and the answer (xweb's script_idb.h
// says what they are). Not for the UI thread: a large change may take a while.
std::optional<std::string> siteDatabaseBlocking(const std::string& url, const std::string& request,
                                                std::chrono::milliseconds timeout = std::chrono::seconds(30)) noexcept;

// Browsing carried on in a new process: a browser process is one site's (the compositor
// sends cookies for no other), so a link to another site opens in a new one, which
// takes this one's window. `state` is the browser's own (where to go, its history).
// UI thread. `done(true)` once the new process has it: this one should then go;
// `done(false)` if it couldn't be started.
void handOffBrowsing(const std::string& state, std::function<void(bool taken)> done) noexcept;
// The new process's side: what came with "xweb-handoff:<token>". UI thread; `done`
// gets nothing if the token is unknown or used.
void takeBrowsing(const std::string& token, std::function<void(std::optional<std::string>)> done) noexcept;
// Tabs (a process each): a new tab with `state` (as handOffBrowsing's), shown in
// this one's place (or, `behind`, opened behind it); the tab at `index` of this one's group
// shown; and the group's tabs, which of them is this one, and an id for each that's its own
// while it's open. closeTab: the one with that id closed, busy or not (this one too: its
// window is then closed), to be opened again with reopenClosedTab; `done(false)` if it's
// the only one. UI thread.
void openTab(const std::string& state, std::function<void(bool opened)> done, bool behind = false) noexcept;
void showTab(uint32_t index, std::function<void(bool shown)> done) noexcept;
void moveTab(uint32_t from, uint32_t to, std::function<void(bool moved)> done) noexcept;
struct TabGroup {
    size_t                   shown = 0;
    std::vector<uint32_t>    ids;      // as many as titles
    std::vector<std::string> titles;
};
void listTabs(std::function<void(std::optional<TabGroup>)> done) noexcept;
void closeTab(uint32_t id, std::function<void(bool closed)> done) noexcept;
// Tabs kept for later, by the compositor: this tab's state as each page is shown (the
// open ones are there to restore after a sudden end); the tab closed last (Ctrl+Shift+T),
// nothing if none; and, for a Browser just started, the tabs open when it last ended
// suddenly (none if other tabs are open): `look`, to ask the user, or taken for good.
// UI thread.
void saveTabState(const std::string& state) noexcept;
void reopenClosedTab(std::function<void(std::optional<std::string>)> done) noexcept;
void restoreSession(std::function<void(std::vector<std::string>)> done, bool look = false) noexcept;

// Web fetches (fetchWebBlocking and the rest) over a connection of the app's own, sent
// and answered off the UI thread, which a busy page's had to wait for. Asked for before
// XApplication::Run, which opens it (before the sandbox, which then keeps it).
void useFetchChannel() noexcept;
namespace detail {
[[nodiscard]] bool fetchChannelWanted() noexcept;
// Its descriptor (to be limited and told of the sandbox like the window's), or -1.
int openFetchChannel(const std::string& socket_path) noexcept;
}  // namespace detail

// A page's WebSocket (ws: or wss:), the Browser's: xfetch connects and speaks the protocol,
// and `stream` carries the connection's messages (shared/web_socket_stream.h), the first
// saying whether it opened. `origin` goes in the handshake; `protocols` are the page's,
// comma-separated; `cookies`: the page's site's, if it's this process's. Blocking, for
// worker threads only.
struct WebSocketResult {
    shared::FetchStatus status = shared::FetchStatus::Unavailable;
    xserver::UniqueFd   stream;
    [[nodiscard]] bool ok() const noexcept { return status == shared::FetchStatus::Ok && stream; }
};
WebSocketResult openWebSocketBlocking(const std::string& url, const std::string& origin, const std::string& protocols, bool cookies,
                                      std::chrono::milliseconds timeout = std::chrono::seconds(20)) noexcept;

// A TCP connection, for what fetch can't carry (Mail's IMAP and SMTP). The app's
// sandbox can't open sockets, so the compositor connects, if policy allows that
// port for this app, and hands over the socket. Blocking, for worker threads only.
struct ConnectResult {
    shared::FetchStatus status = shared::FetchStatus::Unavailable;
    xserver::UniqueFd   socket;
    std::string         error;
    [[nodiscard]] bool ok() const noexcept { return status == shared::FetchStatus::Ok && socket; }
};
ConnectResult connectBlocking(const std::string& host, uint16_t port,
                              std::chrono::milliseconds timeout = std::chrono::seconds(20)) noexcept;

}  // namespace fbx::xkit
