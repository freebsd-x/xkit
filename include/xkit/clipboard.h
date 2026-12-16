#pragma once

#include "xkit/xbus_client.h"
#include <string>
#include <functional>

namespace fbx::xkit {

class Clipboard {
public:
    static void setString(XBusClient& bus, const std::string& text) noexcept;
    static void getString(XBusClient& bus, std::function<void(const std::string&)> callback) noexcept;
    // A picture, as a PNG, in the place of any text.
    static void setPicture(XBusClient& bus, const std::string& png) noexcept;
    // A file with the PNG in it, for reading; none if it's text that was copied, or nothing.
    static void getPicture(XBusClient& bus, std::function<void(xserver::UniqueFd png)> callback) noexcept;
};

} // namespace fbx::xkit
