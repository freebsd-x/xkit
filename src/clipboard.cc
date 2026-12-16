#include "xkit/clipboard.h"

#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstring>
#include <span>

namespace fbx::xkit {

static xserver::UniqueFd inMemory(const std::string& bytes) {
    xserver::UniqueFd fd(::shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
    if (!fd || ::ftruncate(fd.get(), static_cast<off_t>(bytes.size())) != 0) return {};
    for (size_t put = 0; put < bytes.size();) {
        const ssize_t n = ::pwrite(fd.get(), bytes.data() + put, bytes.size() - put, static_cast<off_t>(put));
        if (n <= 0) return {};
        put += static_cast<size_t>(n);
    }
    return fd;
}

// Text longer than a message holds goes in an anonymous shared-memory file sent with
// the message, both ways (the compositor's reply to a get still has the first 255
// bytes in its payload).
void Clipboard::setString(XBusClient& bus, const std::string& text) noexcept {
    if (text.size() + 1 <= sizeof(shared::XBusMessage::payload_)) {
        // We send the string including the null terminator
        std::span<const uint8_t> payload(reinterpret_cast<const uint8_t*>(text.c_str()), text.length() + 1);
        bus.Call("com.freebsdx.Clipboard", 0x01, payload, nullptr);
        return;
    }
    if (auto fd = inMemory(text)) bus.Call("com.freebsdx.Clipboard", 0x01, {}, nullptr, std::move(fd));
}

void Clipboard::setPicture(XBusClient& bus, const std::string& png) noexcept {
    if (auto fd = inMemory(png)) bus.Call("com.freebsdx.Clipboard", static_cast<uint32_t>(shared::ClipboardOpcode::SetPicture), {}, nullptr, std::move(fd));
}

void Clipboard::getPicture(XBusClient& bus, std::function<void(xserver::UniqueFd)> callback) noexcept {
    bus.Call("com.freebsdx.Clipboard", static_cast<uint32_t>(shared::ClipboardOpcode::GetPicture), {}, [&bus, callback = std::move(callback)](const shared::XBusMessage&) {
        if (callback) callback(bus.takeIncomingFd());
    });
}

void Clipboard::getString(XBusClient& bus, std::function<void(const std::string&)> callback) noexcept {
    bus.Call("com.freebsdx.Clipboard", 0x02, {}, [&bus, callback = std::move(callback)](const shared::XBusMessage& msg) {
        if (!callback) return;
        const char* p = reinterpret_cast<const char*>(msg.payload_);
        std::string text(p, ::strnlen(p, sizeof(msg.payload_)));
        if (xserver::UniqueFd fd = bus.takeIncomingFd()) {
            struct stat st{};
            if (::fstat(fd.get(), &st) == 0 && st.st_size > 0) {
                std::string full(static_cast<size_t>(st.st_size), '\0');
                size_t got = 0;
                while (got < full.size()) {
                    const ssize_t n = ::pread(fd.get(), full.data() + got, full.size() - got, static_cast<off_t>(got));
                    if (n <= 0) break;
                    got += static_cast<size_t>(n);
                }
                full.resize(got);
                if (got > text.size()) text = std::move(full);
            }
        }
        callback(text);
    });
}

} // namespace fbx::xkit
