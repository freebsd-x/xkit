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

void AppSettings::load(const std::string& name, std::function<void(const std::string&)> got) noexcept {
    if (!got || !fits(name, "")) return;
    call(shared::AppSettingsOpcode::Get, name, "", [name, got = std::move(got)](const shared::XBusMessage& m) {
        shared::AppSetting s{};
        std::memcpy(&s, m.payload_, sizeof(s));
        // (Changed since it was asked for: the user's newer choice stands.)
        if (s.found_ == 1 && !g_unsent.contains(name)) got(std::string(s.value_, ::strnlen(s.value_, sizeof(s.value_))));
    });
}

void AppSettings::save(const std::string& name, const std::string& value) noexcept {
    if (!fits(name, value)) return;
    if (g_unsent.empty()) {
        g_due = std::chrono::steady_clock::now() + std::chrono::milliseconds(kSoonMs);
        XApplication::wakeIn(kSoonMs);
    }
    g_unsent[name] = value;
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
