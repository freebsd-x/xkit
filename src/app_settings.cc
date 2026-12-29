#include "xkit/app_settings.h"
#include "xkit/application.h"
#include "xkit/xbus_client.h"
#include "shared/protocol.h"
#include "shared/logger.h"
#include <chrono>
#include <cstring>
#include <map>

namespace fbx::xkit {

namespace {

constexpr const char* kService = "com.freebsdx.AppSettings";
constexpr int kSoonMs = 400;

std::map<std::string, std::string> g_unsent;
// What this app saved since it started, sent or not: its own newest value is the
// answer, whatever the service still had when it was asked.
std::map<std::string, std::string> g_saved;
std::chrono::steady_clock::time_point g_due;

bool fits(const std::string& name, const std::string& value) {
    const bool ok = !name.empty() && name.size() < sizeof(shared::AppSetting::name_) && value.size() < sizeof(shared::AppSetting::value_);
    if (!ok) LOG_WARN("AppSettings: '{}' isn't kept: its name or its value is too long", name);
    return ok;
}

void call(shared::AppSettingsOpcode op, const std::string& name, const std::string& value, XBusClient::ResponseCallback done) {
    XBusClient* bus = XApplication::getBus();
    if (!bus) return;
    shared::AppSetting s{};
    std::memcpy(s.name_, name.data(), name.size());
    std::memcpy(s.value_, value.data(), value.size());
    bus->Call(kService, static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&s), sizeof(s)}, std::move(done));
}

}  // namespace

void AppSettings::load(const std::string& name, std::function<void(const std::string&)> got) noexcept { load(name, std::move(got), {}); }
void AppSettings::load(const std::string& name, std::function<void(const std::string&)> got, std::function<void()> none) noexcept {
    if (!got || !fits(name, "")) return;
    call(shared::AppSettingsOpcode::Get, name, "", [name, got = std::move(got), none = std::move(none)](const shared::XBusMessage& m) {
        shared::AppSetting s{};
        std::memcpy(&s, m.payload_, sizeof(s));
        // Saved here meanwhile, or not yet sent: that value stands (the service's could
        // be older; it was dropped, and nothing given, before). "" is none.
        if (const auto it = g_saved.find(name); it != g_saved.end()) {
            if (!it->second.empty()) got(it->second);
            else if (none) none();
        } else if (s.found_ == 1) {
            got(std::string(s.value_, ::strnlen(s.value_, sizeof(s.value_))));
        } else if (none) {
            none();
        }
    });
}

void AppSettings::save(const std::string& name, const std::string& value) noexcept {
    if (!fits(name, value)) return;
    if (g_unsent.empty()) {
        g_due = std::chrono::steady_clock::now() + std::chrono::milliseconds(kSoonMs);
        XApplication::wakeIn(kSoonMs);
    }
    g_unsent[name] = value;
    g_saved[name] = value;
}

void AppSettings::tick() noexcept {
    if (!g_unsent.empty() && std::chrono::steady_clock::now() >= g_due) flush();
}

void AppSettings::flush() noexcept {
    auto unsent = std::move(g_unsent);
    g_unsent.clear();
    for (const auto& [name, value] : unsent)
        call(shared::AppSettingsOpcode::Set, name, value, [](const shared::XBusMessage&) {});
}

}  // namespace fbx::xkit
