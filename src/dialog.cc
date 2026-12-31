#include "xkit/dialog.h"
#include "xkit/translator.h"
#include "xkit/overlay.h"
#include "xkit/widget.h"
#include "xkit/render_node.h"
#include "xkit/theme.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace fbx::xkit {

namespace {

// `text` in lines no wider than `width`: between words, or within one that's longer.
std::shared_ptr<Widget> lines(const std::string& text, float size, float width) {
    const auto fits = [&](const std::string& s) { return fbx::xrender::FontManager::measureText(s, size * textScale(), "", fbx::xrender::FontWeight::Regular, fbx::xrender::FontStyle::Normal) <= width; };
    auto column = std::make_shared<FlexColumn>();
    column->setGap(size * 0.35f);
    std::string line;
    const auto end = [&] { column->addChild(std::make_shared<TextWidget>(std::exchange(line, {}), size)); };
    for (size_t at = 0; at < text.size();) {
        if (text[at] == '\n') { end(); ++at; continue; }
        size_t to = text.find_first_of(" \n", at + 1);
        if (to == std::string::npos) to = text.size();
        std::string word = text.substr(at, to - at);
        at = to;
        if (fits(line + word)) { line += word; continue; }
        if (!line.empty()) { end(); if (word.starts_with(' ')) word.erase(0, 1); }
        while (!fits(word)) {
            size_t n = word.size();
            while (n > 1 && !fits(word.substr(0, n))) { do --n; while (n > 1 && (static_cast<unsigned char>(word[n]) & 0xC0) == 0x80); }
            line = word.substr(0, n);
            word.erase(0, n);
            end();
        }
        line = word;
    }
    if (!line.empty() || column->children().empty()) end();
    return column;
}

}  // namespace

static int g_open = 0;
bool Dialog::isOpen() noexcept { return g_open > 0; }

uint64_t Dialog::show(const std::string& title, const std::string& message,
                      std::vector<DialogAction> actions) noexcept {
    const Theme& th = ThemeManager::getInstance().getCurrentTheme();
    auto id_holder = std::make_shared<uint64_t>(0);

    const float width = 440.0f * std::max(1.0f, textScale()), inside = width - 40.0f;
    // (In the desktop's language: what the catalog has is shown in it; the rest as it is.)
    auto title_w = lines(tr(title), 17.0f, inside);
    auto msg_w = lines(tr(message), 13.0f, inside);

    // Action buttons, right-aligned along the bottom.
    std::vector<std::shared_ptr<Widget>> btns;
    btns.reserve(actions.size());
    std::function<void()> on_escape;
    for (auto& a : actions) {
        auto cb = a.on_tap;
        // Esc is its Cancel, if it has one.
        if (!on_escape && !a.primary && (a.label == "Cancel" || a.label == tr("Cancel")))
            on_escape = [cb, id_holder] {
                if (cb) cb();
                OverlayManager::instance().dismiss(*id_holder);
            };
        auto btn = std::make_shared<ButtonWidget>(tr(a.label), [cb, id_holder]() {
            if (cb) cb();
            OverlayManager::instance().dismiss(*id_holder);
        });
        btn->setFontSize(textSize(TextRole::Body));
        btn->setColor(a.primary ? th.accent : th.text);
        btns.push_back(std::move(btn));
    }
    auto btn_row = std::make_shared<FlexRow>(std::move(btns));
    btn_row->setGap(8.0f);
    btn_row->setMainAxisAlignment(MainAxisAlignment::End);

    auto card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        title_w, msg_w, btn_row});
    card->setFixedSize(width, 0);
    card->setGap(12.0f);
    card->setPadding(20.0f);
    card->setBackgroundColor(ThemeRole::SurfaceRaised);
    card->setRaised(true);
    card->setBorderRadius(radius::card);
    card->setCrossAxisAlignment(CrossAxisAlignment::Stretch);  // so End-aligned row spans the card

    OverlaySpec spec;
    spec.content  = std::move(card);
    spec.centered = true;
    spec.modal    = true;
    spec.on_escape = std::move(on_escape);
    spec.on_dismiss = [] { --g_open; };
    ++g_open;
    *id_holder = OverlayManager::instance().show(std::move(spec));
    return *id_holder;
}

uint64_t Dialog::confirm(const std::string& title, const std::string& message,
                         const std::string& confirm_label,
                         std::function<void()> on_confirm,
                         std::function<void()> on_cancel) noexcept {
    std::vector<DialogAction> actions;
        actions.push_back({tr("Cancel"), std::move(on_cancel), false});
    actions.push_back({confirm_label, std::move(on_confirm), true});
    return show(title, message, std::move(actions));
}

uint64_t Dialog::alert(const std::string& title, const std::string& message,
                       std::function<void()> on_ok) noexcept {
    std::vector<DialogAction> actions;
        actions.push_back({tr("OK"), std::move(on_ok), true});
    return show(title, message, std::move(actions));
}

}  // namespace fbx::xkit
