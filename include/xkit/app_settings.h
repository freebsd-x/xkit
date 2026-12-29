#pragma once

#include <functional>
#include <string>

// What an app remembers between starts: its zoom, its volume. Small values by name,
// kept for it by the compositor (com.freebsdx.AppSettings), so it needs no file and no
// permission, and no other app sees them. Settings > "Reset App Settings" empties them,
// so every value needs a default, and can be anything: check what comes back.
//
//   AppSettings::load("zoom", [=](const std::string& v) { setZoom(std::atoi(v.c_str())); });
//   AppSettings::save("zoom", std::to_string(zoom));
//
// Names: 1-31 of a-z 0-9 . _ - ; values: up to 215 bytes, no control characters; 64 of
// them. Not for documents or secrets. UI thread, from on_init on.
namespace fbx::xkit {

class AppSettings {
public:
    // `got` runs with the value kept, soon after; not at all if there is none.
    static void load(const std::string& name, std::function<void(const std::string&)> got) noexcept;
    // And `none` if there is none. (Of its own: apps built before it ask for the one above.)
    static void load(const std::string& name, std::function<void(const std::string&)> got, std::function<void()> none) noexcept;
    // Kept within half a second (a slider being dragged saves once or twice, not each
    // step), and before the app ends.
    static void save(const std::string& name, const std::string& value) noexcept;

    // For XApplication's loop: send what's due, or all of it.
    static void tick() noexcept;
    static void flush() noexcept;
};

}  // namespace fbx::xkit
