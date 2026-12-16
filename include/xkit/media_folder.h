#pragma once
// A folder of the user's a player may read: they choose it once in the desktop's picker,
// the desktop remembers it, and the app gets a descriptor it can only read through, and
// only what's in that folder (openat() below it). For the built-in players.
//
//   MediaFolder::open(bus, [](MediaFolder::Got g) { if (g.fd) scan(g.fd.get()); });

#include "shared/protocol.h"
#include "xkit/xbus_client.h"

#include <cstring>
#include <functional>
#include <string>

namespace fbx::xkit {

class MediaFolder {
public:
    struct Got {
        xserver::UniqueFd fd;   // valid when there is one
        std::string folder;     // which, to show
        bool cancelled = false;
        std::string error;      // why not ("" if none was ever chosen)
    };
    // The one it has.
    static void open(XBusClient& bus, std::function<void(Got)> done) { ask(bus, shared::MediaFolderOpcode::Open, std::move(done)); }
    // The user chooses one (instead of the one it had).
    static void choose(XBusClient& bus, std::function<void(Got)> done) { ask(bus, shared::MediaFolderOpcode::Choose, std::move(done)); }
    // For the app's broadcast handler: the user took it back in Settings. Close it.
    [[nodiscard]] static bool isRevoked(const shared::XBusMessage& m) noexcept {
        return std::strcmp(m.service_name_, "com.freebsdx.MediaFolder") == 0 &&
               m.opcode_ == static_cast<uint32_t>(shared::MediaFolderOpcode::Revoked);
    }

private:
    static void ask(XBusClient& bus, shared::MediaFolderOpcode op, std::function<void(Got)> done) {
        bus.Call("com.freebsdx.MediaFolder", static_cast<uint32_t>(op), {}, [&bus, done = std::move(done)](const shared::XBusMessage& m) {
            shared::MediaFolderReply r{};
            std::memcpy(&r, m.payload_, sizeof(r));
            r.folder_[sizeof(r.folder_) - 1] = '\0';
            Got g;
            switch (static_cast<shared::MediaFolderState>(r.state_)) {
            case shared::MediaFolderState::Given:
                g.fd = bus.takeIncomingFd();
                g.folder = r.folder_;
                if (!g.fd) g.error = "The folder wasn't received.";
                break;
            case shared::MediaFolderState::Cancelled: g.cancelled = true; break;
            case shared::MediaFolderState::Failed: g.error = r.folder_[0] ? r.folder_ : "It can't be opened."; break;
            case shared::MediaFolderState::None: break;
            }
            if (done) done(std::move(g));
        });
    }
};

}  // namespace fbx::xkit
