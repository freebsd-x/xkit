// To Do: a list that changes. Things are typed in, ticked off and removed, and are there
// again the next time.

#include <xkit/app_settings.h>
#include <xkit/application.h>
#include <xkit/component.h>
#include <xkit/ui.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace fbx::xkit;
using namespace fbx::xkit::ui;

struct Task {
    int id = 0;              // tells its row from the others', whatever happens to them
    std::string what;
    bool done = false;
};

class Screen : public Component {
public:
    // What was there last time: "task.0" is the first, "0" or "1" (done) and its words.
    // (Kept for an installed app: ./bundle.sh installs it.)
    void start() {
        for (int i = 0; i < kMost; ++i)
            AppSettings::load("task." + std::to_string(i), [this](const std::string& kept) {
                if (kept.size() > 1) setState([&] { tasks_.push_back({++last_id_, kept.substr(1), kept[0] == '1'}); });
            });
    }

private:
    static constexpr int kMost = 40;                 // (an app may keep 64 values)
    std::vector<Task> tasks_;
    std::string typed_;
    int last_id_ = 0;

    void keep() {
        for (int i = 0; i < kMost; ++i) {
            const auto n = static_cast<size_t>(i);
            AppSettings::save("task." + std::to_string(i), n < tasks_.size() ? (tasks_[n].done ? "1" : "0") + tasks_[n].what : "");
        }
    }
    void add() {
        if (typed_.empty() || tasks_.size() >= kMost) return;
        setState([this] {
            tasks_.push_back({++last_id_, typed_.substr(0, 200), false});
            typed_.clear();
        });
        keep();
    }
    void tick(int id, bool done) {
        setState([&] {
            for (Task& t : tasks_)
                if (t.id == id) t.done = done;
        });
        keep();
    }
    void remove(int id) {
        setState([&] { std::erase_if(tasks_, [id](const Task& t) { return t.id == id; }); });
        keep();
    }

    std::shared_ptr<Widget> build() override {
        const auto left = std::count_if(tasks_.begin(), tasks_.end(), [](const Task& t) { return !t.done; });
        return Column{
            Text("To Do", TextRole::Title),
            Row{
                Field(typed_, [this](const std::string& now) { setState([&] { typed_ = now; }); }).grow().padding(8)
                    .with([this](auto& field) {
                        field.setPlaceholder("What is to be done?");
                        field.setAutofocus(true);
                        field.setOnSubmit([this](const std::string&) { add(); });
                    }),
                Button("Add", [this] { add(); }).padding(8).enabled(!typed_.empty()),
            }.gap(8).cross(CrossAxisAlignment::Center),
            Text(tasks_.empty() ? "Nothing yet" : std::to_string(left) + " left", TextRole::Caption),
            Scroll(Column{
                each(tasks_, [this](const Task& t) {
                    return Row{
                        Checkbox(t.done, [this, id = t.id](bool on) { tick(id, on); }).label(t.what),
                        Text(t.what).grow().with([&t](auto& text) { text.setColor(t.done ? ThemeRole::TextSecondary : ThemeRole::Text); }),
                        Button("Remove", [this, id = t.id] { remove(id); }).padding(6),
                    }.gap(8).cross(CrossAxisAlignment::Center).key(std::to_string(t.id));
                }),
            }.gap(6)).grow(),
        }.padding(24).gap(12);
    }
};

int main() {
    auto screen = std::make_shared<Screen>();
    return XApplication::Run(screen, "/tmp/freebsdx.sock", false, false, [screen](XBusClient&) {
        XApplication::setTitle("To Do");
        screen->start();
    });
}
