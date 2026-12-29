#pragma once

// "Format…", the same question in Disk Manager and in Files: what to make of a partition, its
// name, and that everything on it goes. What the question names is what's erased, or nothing is:
// the drive is looked at again before, as another may have come in its place.
// For the apps the desktop lets do it; one question at a time.

#include "shared/file_systems.h"
#include "shared/icons.h"
#include "shared/protocol.h"
#include "xkit/application.h"
#include "xkit/overlay.h"
#include "xkit/theme.h"
#include "xkit/translator.h"
#include "xkit/widget.h"
#include "xkit/xbus_client.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fbx::xkit::format_disk {

// In the desktop's language: "FAT32", "Not formatted".
inline std::string typeWord(std::string_view key) { return tr(std::string(shared::fileSystemWord(key))); }

inline std::string sizeWord(uint64_t bytes) {
    const char* const units[] = {"B", "KB", "MB", "GB", "TB"};
    size_t u = 0;
    double v = static_cast<double>(bytes);
    while (v >= 1024.0 && u < 4) { v /= 1024.0; ++u; }
    char b[32];
    std::snprintf(b, sizeof(b), u == 0 ? "%.0f %s" : "%.1f %s", v, units[u]);
    return b;
}

// A partition and the drive it's on, or a whole drive (`part` is then all of it) and what's on
// it, as they are now.
struct What {
    shared::PartitionInfo part{};
    shared::DiskInfo      disk{};
    bool                  whole = false;
    std::vector<shared::PartitionInfo> on_it{};
};

namespace detail {

template <size_t N>
std::string text(const char (&s)[N]) { return {s, ::strnlen(s, N)}; }

// "da0s1" is on "da0", and "da10s1" isn't on "da1".
inline bool isOn(std::string_view part, std::string_view disk) {
    if (disk.empty() || !part.starts_with(disk)) return false;
    return part.size() == disk.size() || part[disk.size()] < '0' || part[disk.size()] > '9';
}

inline bool samePart(const shared::PartitionInfo& a, const shared::PartitionInfo& b) {
    return text(a.name_) == text(b.name_) && a.size_bytes_ == b.size_bytes_ && text(a.label_) == text(b.label_) && text(a.fs_type_) == text(b.fs_type_);
}
inline bool same(const What& a, const What& b) {
    return a.whole == b.whole && std::equal(a.on_it.begin(), a.on_it.end(), b.on_it.begin(), b.on_it.end(), samePart) && samePart(a.part, b.part) &&
           text(a.disk.name_) == text(b.disk.name_) && text(a.disk.model_) == text(b.disk.model_) && text(a.disk.serial_) == text(b.disk.serial_) &&
           a.disk.size_bytes_ == b.disk.size_bytes_;
}

inline bool goodName(std::string_view s) {
    const auto plain = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    if (s.size() > 11 || (!s.empty() && !plain(s[0]))) return false;
    for (const char c : s) if (!plain(c) && c != '-' && c != '_') return false;
    return true;
}

template <typename T>
void call(shared::DiskOpcode op, const T& ask, std::function<void(const shared::XBusMessage&)> then) {
    if (auto* bus = XApplication::getBus())
        bus->Call("com.freebsdx.Disk", static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&ask), sizeof(ask)}, std::move(then));
}

using Found = std::function<void(const std::optional<What>&)>;

inline void findPart(What so_far, const std::string& dev, uint32_t page, Found then) {
    shared::DiskPartitionsRequest ask{};
    std::memcpy(ask.disk_, so_far.disk.name_, sizeof(ask.disk_) - 1);
    ask.page_ = page;
    call(shared::DiskOpcode::ListPartitions, ask, [so_far, dev, page, then](const shared::XBusMessage& m) mutable {
        shared::PartitionListPage p{};
        if (m.opcode_ == static_cast<uint32_t>(shared::DiskOpcode::ListPartitions)) std::memcpy(&p, m.payload_, sizeof(p));
        if (so_far.whole) {
            if (p.count_ && p.partition_.name_[0]) so_far.on_it.push_back(p.partition_);
            if (p.has_more_ && page < 255) { findPart(so_far, dev, page + 1, then); return; }
            // (One that is the drive itself: it has no partitions, and is used whole or not at all.)
            if (so_far.on_it.size() == 1 && text(so_far.on_it[0].name_) == dev) so_far.part = so_far.on_it[0];
            else std::memcpy(so_far.part.name_, so_far.disk.name_, sizeof(so_far.part.name_));
            so_far.part.size_bytes_ = so_far.disk.size_bytes_;
            for (const auto& on : so_far.on_it) if (on.is_mounted_) so_far.part.is_mounted_ = 1;
            then(so_far);
        }
        else if (p.count_ && text(p.partition_.name_) == dev) { so_far.part = p.partition_; then(so_far); }
        else if (p.has_more_ && page < 255) findPart(so_far, dev, page + 1, then);
        else then(std::nullopt);
    });
}

inline void find(const std::string& dev, bool whole, Found then, uint32_t page = 0) {
    call(shared::DiskOpcode::ListDisks, page, [dev, whole, page, then](const shared::XBusMessage& m) {
        shared::DiskListPage p{};
        if (m.opcode_ == static_cast<uint32_t>(shared::DiskOpcode::ListDisks)) std::memcpy(&p, m.payload_, sizeof(p));
        if (p.count_ && (whole ? dev == text(p.disk_.name_) : isOn(dev, text(p.disk_.name_)))) findPart({.disk = p.disk_, .whole = whole}, dev, 0, then);
        else if (p.has_more_ && page < 255) find(dev, whole, then, page + 1);
        else then(std::nullopt);
    });
}

struct Question {
    uint64_t card = 0;
    What     about;
    std::function<void(const std::string&)> say;
};
inline Question& question() { static Question q; return q; }

inline void drop() {
    if (const uint64_t id = std::exchange(question().card, 0)) OverlayManager::instance().dismiss(id);
    XApplication::requestFrame();
}

inline constexpr const char* kChanged = "The drives changed, so nothing was erased.";

inline void closeThen(std::vector<std::string> open, std::function<bool(bool, const shared::XBusMessage&)> answer, std::function<void()> then) {
    if (open.empty()) { then(); return; }
    shared::DiskNameRequest ask{};
    std::strncpy(ask.name_, open.back().c_str(), sizeof(ask.name_) - 1);
    open.pop_back();
    call(shared::DiskOpcode::Unmount, ask, [open, answer, then](const shared::XBusMessage& m) { if (answer(false, m)) closeThen(open, answer, then); });
}

inline void doIt(const What& what, const std::string& fs, const std::string& name, std::function<void(const std::string&)> say, std::function<void(bool)> done) {
    say(tr("Erasing…"));
    const std::string dev = text(what.part.name_);
    find(dev, what.whole, [=](const std::optional<What>& now) {
        if (!now || !same(*now, what)) { say(tr(kChanged)); done(false); return; }
        const auto answer = [say, done](bool ok, const shared::XBusMessage& m) {
            shared::DiskStatusResponse r{};
            std::memcpy(&r, m.payload_, sizeof(r));
            if (r.success_ == 0) { say(trf("Error: {0}", {tr(text(r.message_))})); done(false); }
            else if (ok) { say(tr("Format complete.")); done(true); }
            return r.success_ != 0;
        };
        const auto format = [=] {
            shared::DiskFormatRequest ask{};
            std::strncpy(ask.device_, dev.c_str(), sizeof(ask.device_) - 1);
            std::strncpy(ask.fs_type_, fs.c_str(), sizeof(ask.fs_type_) - 1);
            std::strncpy(ask.label_, name.c_str(), sizeof(ask.label_) - 1);
            call(what.whole ? shared::DiskOpcode::FormatDisk : shared::DiskOpcode::Format, ask, [answer](const shared::XBusMessage& m) { (void)answer(true, m); });
        };
        // What's open on it is closed first, one after another.
        std::vector<std::string> open;
        for (const auto& on : now->whole ? now->on_it : std::vector{now->part}) if (on.is_mounted_) open.push_back(text(on.name_));
        closeThen(std::move(open), answer, format);
    });
}

inline void show(const What& what, std::function<void(bool)> done) {
    using Widgets = std::vector<std::shared_ptr<Widget>>;
    struct Kind { const char *key, *what; };
    static constexpr Kind kKinds[] = {
        {"fat32", "Works in nearly every computer, camera and TV. No file can be over 4 GB."},
        {"xtfs", "For FreeBSD-X. Files of any size, and it stands being pulled out. Windows needs our installer for it."},
        {"ufs", "For FreeBSD only. Keeps who owns each file."},
    };
    const float ts = std::max(1.0f, textScale()), width = 460.0f * ts, inside = width - 40.0f;
    const auto words = [inside](const std::string& s, TextRole size, ThemeRole colour, float w = 0) {
        auto t = std::make_shared<TextWidget>(s, textSize(size));
        t->setColor(colour);
        t->setWrap(true);
        t->setFixedSize(w > 0 ? w : inside, 0);
        return t;
    };
    const std::string dev = text(what.part.name_), label = text(what.part.label_), model = text(what.disk.model_), disk = text(what.disk.name_);

    // What it's now, if that can be made again; else what works in most places.
    auto chosen = std::make_shared<std::string>("fat32");
    for (const Kind& k : kKinds) if (text(what.part.fs_type_) == k.key) *chosen = k.key;

    // A drive with partitions: what's on it, each by its name and type.
    std::string on_it;
    size_t parts = 0;
    if (what.whole)
        for (const auto& p : what.on_it)
            if (text(p.name_) != dev && ++parts <= 6)
                on_it += (on_it.empty() ? "" : ", ") + (p.label_[0] ? text(p.label_) : text(p.name_)) + " (" + typeWord(text(p.fs_type_)) + ")";
    if (parts > 6) on_it += ", …";
    std::string about = trf("Size: {0}", {sizeWord(what.part.size_bytes_)}) + "\n" +
                        (parts ? trf("On it now: {0}", {on_it}) : trf("Type: {0}", {typeWord(text(what.part.fs_type_))})) + "\n" +
                        trf("Drive: {0}", {model.empty() ? disk : model + " (" + disk + ")"});
    if (what.part.is_mounted_) about += "\n" + tr("It's open now, and is closed first.");
    Widgets in{words(what.whole ? trf("Format the whole drive {0}", {dev}) : trf("Format {0}", {label.empty() ? dev : label + " (" + dev + ")"}), TextRole::Title, ThemeRole::Text),
               words(about, TextRole::Body, ThemeRole::TextSecondary)};

    struct Row { std::string key; std::shared_ptr<ButtonWidget> button; std::shared_ptr<TextWidget> mark; };
    auto rows = std::make_shared<std::vector<Row>>();
    const auto pick = [weak = std::weak_ptr(rows), chosen](const std::string& key) {
        const auto all = weak.lock();
        if (!all) return;
        *chosen = key;
        for (const Row& r : *all) {
            const bool on = r.key == key;
            const std::string word = typeWord(r.key);
            r.button->setBackgroundColor(on ? ThemeRole::AccentSubtle : ThemeRole::Surface);
            r.button->setAccessibilityLabel(on ? trf("{0}, chosen", {word}) : word);
            r.mark->setText(on ? ICON_CHECK : "");
        }
        XApplication::requestFrame();
    };
    for (const Kind& k : kKinds) {
        auto mark = std::make_shared<TextWidget>("", textSize(TextRole::Body));
        mark->setColor(ThemeRole::AccentText);
        const float w = inside - 60.0f;
        auto texts = std::make_shared<FlexColumn>(Widgets{words(typeWord(k.key), TextRole::Body, ThemeRole::Text, w),
                                                         words(tr(k.what), TextRole::Caption, ThemeRole::TextSecondary, w)});
        texts->setGap(2);
        auto line = std::make_shared<FlexRow>(Widgets{texts, std::make_shared<Spacer>(1, 1, true), mark});
        line->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto b = std::make_shared<ButtonWidget>(line, [pick, key = std::string(k.key)] { pick(key); });
        b->setPadding(10);
        b->setBorderRadius(radius::control);
        rows->push_back({k.key, b, mark});
        in.push_back(b);
    }
    pick(*chosen);

    auto name = std::make_shared<TextInputWidget>("");
    name->setPlaceholder(tr("Name (optional)"));
    name->setAccessibilityLabel(tr("Name (optional)"));
    name->setPadding(8);
    name->setFixedSize(inside, 40);
    name->setBorderRadius(radius::control);
    name->setBackgroundColor(ThemeRole::Background);
    auto wrong = words("", TextRole::Caption, ThemeRole::Danger);
    in.push_back(name);
    in.push_back(wrong);
    in.push_back(words(parts > 1 ? trf("All {0} partitions and everything on them will be gone. This can't be undone.", {std::to_string(parts)})
                                 : tr("Everything on it will be gone. This can't be undone."), TextRole::Body, ThemeRole::Danger));

    auto cancel = std::make_shared<ButtonWidget>(tr("Cancel"), [] { XApplication::post(drop); });
    // (`rows` is kept by this button, and goes with the card.)
    auto erase = std::make_shared<ButtonWidget>(tr("Erase and format"), [what, rows, chosen, name, wrong, done] {
        if (!question().card) return;                              // (pressed twice)
        if (!goodName(name->text())) {
            wrong->setText(tr("A name can have up to 11 letters (a-z), digits, - and _, and starts with a letter or a digit."));
            XApplication::requestFrame();
            return;
        }
        const auto say = question().say;
        XApplication::post([what, fs = *chosen, label = name->text(), say, done] {
            if (!question().card) return;                          // (it changed just now, and said so)
            drop();
            doIt(what, fs, label, say, done);
        });
    });
    erase->setBackgroundColor(ThemeRole::DangerFill);
    erase->setColor(ThemeManager::getInstance().getCurrentTheme().onDanger);
    for (const auto& b : {cancel, erase}) { b->setFontSize(textSize(TextRole::Body)); b->setPadding(10); b->setBorderRadius(radius::control); }
    auto end = std::make_shared<FlexRow>(Widgets{cancel, erase});
    end->setGap(8);
    end->setMainAxisAlignment(MainAxisAlignment::End);
    in.push_back(end);

    auto card = std::make_shared<FlexColumn>(std::move(in));
    card->setGap(10);
    card->setPadding(20);
    card->setBackgroundColor(ThemeRole::SurfaceRaised);
    card->setRaised(true);
    card->setBorderRadius(radius::card);
    card->setFixedSize(width, 0);
    card->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    OverlaySpec spec;
    spec.content = card;
    spec.centered = spec.modal = spec.escapes = true;
    spec.on_dismiss = [] { question().card = 0; };
    question().about = what;
    question().card = OverlayManager::instance().show(std::move(spec));
    XApplication::requestFrame();
}

}  // namespace detail

[[nodiscard]] inline bool asking() { return detail::question().card != 0; }

// Asks about the partition `dev` ("da0s1"), and formats it if that's the answer. `say`: how it goes,
// in the desktop's language; `done`: it ended, formatted or not (not called for Cancel).
// `whole`: `dev` is a drive ("da0"), and one partition takes the place of all that's on it.
inline void ask(const std::string& dev, std::function<void(const std::string&)> say, std::function<void(bool)> done, bool whole = false) {
    if (asking()) return;
    detail::question().say = say;
    detail::find(dev, whole, [dev, say, done](const std::optional<What>& what) {
        if (asking()) return;
        if (!what) { say(tr("There is no such partition any more.")); return; }
        if (!what->part.size_bytes_) { say(tr("There's no card or disk in it. Put one in, and it shows up here.")); return; }
        // (The computer's own: refused by the system too, and not even asked about.)
        for (const auto& on : what->whole ? what->on_it : std::vector{what->part}) {
            const bool system = on.is_mounted_ ? !detail::text(on.mount_point_).starts_with("/media/")
                                               : what->whole && (detail::text(on.fs_type_) == "freebsd-zfs" || detail::text(on.fs_type_) == "freebsd-swap") && !what->disk.is_removable_;
            if (!system) continue;
            say(tr("The system uses that disk, so it can't be changed from here."));
            return;
        }
        detail::show(*what, done);
    });
}

// The drives changed: a question about one that isn't there as it was goes, and says so.
inline void changed() {
    if (!asking()) return;
    const uint64_t card = detail::question().card;
    detail::find(detail::text(detail::question().about.part.name_), detail::question().about.whole, [card](const std::optional<What>& now) {
        auto& q = detail::question();
        if (q.card != card || (now && detail::same(*now, q.about) && now->part.is_mounted_ == q.about.part.is_mounted_)) return;
        const auto say = q.say;
        detail::drop();
        if (say) say(tr(detail::kChanged));
    });
}

}  // namespace fbx::xkit::format_disk
