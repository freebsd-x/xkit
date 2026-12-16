#pragma once
// A call whose question or answer is too long for a message: the text goes, and comes,
// in shared memory beside it.
//
//   callWithText<NotesStatusResponse>("com.freebsdx.Notes", NotesOpcode::Update, 0u, text,
//       [](const NotesStatusResponse& r, const std::string& answer) { … });

#include "xkit/application.h"
#include "xkit/xbus_client.h"
#include "xserver/shared_text.h"

#include <cstring>
#include <functional>
#include <string>

namespace fbx::xkit {

// `then` runs on the UI thread; not at all if there's no connection. Nothing in `text`:
// nothing goes with it.
template <typename Answer, typename Op, typename Payload>
void callWithText(const char* service, Op op, const Payload& payload, const std::string& text,
                  std::function<void(const Answer&, const std::string& with)> then) {
    auto* bus = XApplication::getBus();
    if (!bus) return;
    std::optional<xserver::UniqueFd> fd;
    if (!text.empty()) fd = xserver::toShared(text);
    bus->Call(service, static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&payload), sizeof(payload)},
              [bus, then = std::move(then)](const shared::XBusMessage& m) {
                  Answer a{};
                  static_assert(sizeof(a) <= sizeof(m.payload_));
                  std::memcpy(&a, m.payload_, sizeof(a));
                  const auto with = bus->takeIncomingFd();
                  if (then) then(a, with.isValid() ? xserver::fromShared(with.get(), 256u << 20).value_or("") : std::string{});
              },
              std::move(fd));
}

// Put all of it in a file the user picked (XFileDialog::pickToSave). False if it didn't fit.
inline bool writeWhole(int fd, const std::string& text) {
    if (fd < 0 || ::ftruncate(fd, 0) != 0) return false;
    for (size_t at = 0; at < text.size();) {
        const ssize_t n = ::pwrite(fd, text.data() + at, text.size() - at, static_cast<off_t>(at));
        if (n <= 0) return false;
        at += static_cast<size_t>(n);
    }
    return ::fsync(fd) == 0 || errno == EINVAL || errno == ENOTCAPABLE;
}

}  // namespace fbx::xkit
