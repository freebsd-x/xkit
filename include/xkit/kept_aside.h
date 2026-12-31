// Text that isn't saved, kept aside while it's written, for an app that crashes, is made to
// end or loses the desktop under it: the next time the app opens, it's there to bring back.
//
//   KeptAside aside;                      aside.open("com.freebsdx.texteditor");   // before the sandbox
//   a document has an Aside: touch() at each change, and
//   if (doc.aside.isDue()) aside.keep(doc.aside, {name, place, note, text});       // each frame
//   aside.drop(doc.aside);                // saved, or let go by the person
//   for (auto& lost : aside.take([](const Unsaved&) { return true; })) …           // when it opens
//
// The copies are in the app's own folder, the person's alone (0600). They say where a file was
// only in words: nothing is opened by it, since what's in an app's folder is the app's to write,
// and no way out of its sandbox. Two windows of one app each have their own; one's are the
// other's to take only once it's gone.
#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fbx::xkit {

struct Unsaved {
    std::string name, place;   // the file's, and its folder's (or project's), to be shown
    std::string note;          // the app's own: its encoding, say
    std::string text;
};

// Of one document: which copy is its, and when it's to be written again.
struct Aside {
    using Clock = std::chrono::steady_clock;
    static constexpr auto kPause = std::chrono::seconds(1), kLongest = std::chrono::seconds(4);
    std::string id;            // "": there's none
    bool due = false;
    Clock::time_point changed{}, since{};
    void touch(Clock::time_point now = Clock::now()) {
        if (!std::exchange(due, true)) since = now;
        changed = now;
    }
    // A moment after the last change, or while they go on.
    [[nodiscard]] bool isDue(Clock::time_point now = Clock::now()) const { return due && (now - changed >= kPause || now - since >= kLongest); }
};

class KeptAside {
public:
    static constexpr size_t kMost = 32u << 20;   // a larger text isn't kept
    static constexpr int    kTries = 3;          // brought back this often and lost at once again, it's left alone

    KeptAside() = default;
    ~KeptAside();
    KeptAside(const KeptAside&) = delete;
    KeptAside& operator=(const KeptAside&) = delete;

    // The app's folder for them, before the sandbox starts. False: nothing will be kept.
    bool open(std::string_view app_id);
    bool openAt(const std::string& folder);      // (that one)

    bool keep(Aside& a, const Unsaved& u);       // false: it couldn't be (tried again after a while)
    void drop(Aside& a);

    // What programs that are gone left, and `wanted` says yes to. Each is this one's now, and
    // there until it's dropped.
    struct Lost {
        Unsaved unsaved;
        Aside   aside;
    };
    std::vector<Lost> take(const std::function<bool(const Unsaved&)>& wanted);

    // Those brought back didn't bring the app down: after a while of running, each frame.
    void settle(Aside::Clock::time_point now = Aside::Clock::now());

private:
    struct Folder { int fd = -1; int next = 0; };
    std::string mine();                          // the folder new ones go to
    void letGo(std::string name);                // and it goes, if nothing's in it

    int root_ = -1;
    std::string mine_;
    std::map<std::string, Folder> folders_;      // held (locked): made here, or taken over
    std::map<std::string, int> tries_;           // by id, of those that are a document's
    Aside::Clock::time_point taken_{};
};

}  // namespace fbx::xkit
