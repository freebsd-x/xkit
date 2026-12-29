// XApplication::post from a thread of the app's own while the program ends. exit() runs the
// destructors of what's static; the post queue's mutex was one of them, and a tick thread
// (the second screen's taskbar has one, detached) then made post() throw in noexcept: an
// abort, twice in each full test run (2026-12-29). Each child here ends so, with a thread
// posting as fast as it can; all of them must end with exit(0).

#include "xkit/application.h"
#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>
#include <chrono>
#include <cstdlib>
#include <thread>

using fbx::xkit::XApplication;

TEST(PostAtExit, AThreadPostingWhileTheProgramEndsIsNoAbort) {
    int aborted = 0, other = 0;
    for (int i = 0; i < 60; ++i) {
        const pid_t pid = ::fork();
        ASSERT_GE(pid, 0);
        if (pid == 0) {
            XApplication::post([] {});                 // (the queue made, as an app's would be)
            std::thread([] { for (;;) XApplication::post([] {}); }).detach();
            std::this_thread::sleep_for(std::chrono::microseconds(200 * (i % 5)));
            std::exit(0);
        }
        int status = 0;
        ASSERT_EQ(pid, ::waitpid(pid, &status, 0));
        if (WIFSIGNALED(status)) ++aborted;
        else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) ++other;
    }
    EXPECT_EQ(0, aborted) << "ended by a signal";
    EXPECT_EQ(0, other);
}
