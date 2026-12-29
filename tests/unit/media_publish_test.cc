// The publisher's side of our own protected media (xkit/media_publish.h), by the two tools
// as a publisher runs them: a film locked, its key shelved, the server started, and a
// device that fetches a licence over a connection and plays the film. And who gets none.
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include "xkit/media_publish.h"

#include "xkit/video_decoder.h"

#include <arpa/inet.h>
#include <csignal>
#include <fcntl.h>
#include <fstream>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace licence = fbx::xkit::licence;

namespace {

struct Folder {
    std::string path;
    Folder() {
        char name[] = "/tmp/xkit-publish-XXXXXX";
        path = ::mkdtemp(name);
    }
    ~Folder() { (void)std::system(("rm -rf '" + path + "'").c_str()); }
    std::string operator/(const char* name) const { return path + "/" + name; }
};

// Runs a program to its end: its exit status and what it printed.
int run(const std::vector<std::string>& args, std::string& printed) {
    int out[2];
    EXPECT_EQ(::pipe(out), 0);
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(out[1], 1);
        ::dup2(out[1], 2);
        ::close(out[0]);
        std::vector<char*> argv;
        for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ::close(out[1]);
    char buffer[512];
    for (ssize_t n; (n = ::read(out[0], buffer, sizeof(buffer))) > 0;) printed.append(buffer, static_cast<size_t>(n));
    ::close(out[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// What a caller gets for `sent`, written as it is: the status and the body.
int call(uint16_t port, const std::string& sent, std::vector<uint8_t>& body, bool then_wait = false) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) return ::close(fd), -1;
    (void)::send(fd, sent.data(), sent.size(), MSG_NOSIGNAL);
    if (!then_wait) ::shutdown(fd, SHUT_WR);
    std::string got;
    char buffer[1024];
    for (ssize_t n; (n = ::recv(fd, buffer, sizeof(buffer), 0)) > 0;) got.append(buffer, static_cast<size_t>(n));
    ::close(fd);
    const size_t end = got.find("\r\n\r\n");
    if (end == std::string::npos || !got.starts_with("HTTP/1.1 ")) return -2;
    body.assign(got.begin() + static_cast<ptrdiff_t>(end) + 4, got.end());
    return std::atoi(got.c_str() + 9);
}

std::string post(std::span<const uint8_t> request, const char* path = "/licence") {
    return std::string("POST ") + path + " HTTP/1.1\r\nHost: x\r\nContent-Length: " + std::to_string(request.size()) + "\r\n\r\n" +
           std::string(request.begin(), request.end());
}

bool hasBytes(const std::string& path, std::span<const uint8_t> what) {
    std::ifstream in(path, std::ios::binary);
    const std::string all((std::istreambuf_iterator<char>(in)), {});
    return std::search(all.begin(), all.end(), what.begin(), what.end()) != all.end();
}

}  // namespace

TEST(MediaPublish, AFilmIsLockedShelvedAndPlaysByAFetchedLicence) {
    Folder f;
    std::string printed;
    // The publisher: its keys, two films locked, one device listed.
    ASSERT_EQ(run({XKIT_LICENCE_SERVER, "--new-publisher", f / "publisher"}, printed), 0) << printed;
    std::array<uint8_t, 32> publisher_pub{};
    ASSERT_TRUE(licence::unhex(std::string_view(printed).substr(0, 64), publisher_pub)) << printed;
    printed.clear();
    EXPECT_NE(run({XKIT_LICENCE_SERVER, "--new-publisher", f / "publisher"}, printed), 0) << "a publisher's keys written over";
    printed.clear();
    ASSERT_EQ(run({XKIT_MEDIA_LOCK, XKIT_TEST_DATA "/tone.mp4", f / "film.mp4", f / "shelf"}, printed), 0) << printed;
    ASSERT_EQ(run({XKIT_MEDIA_LOCK, XKIT_TEST_DATA "/tone.mp4", f / "other.mp4", f / "shelf"}, printed), 0) << printed;
    printed.clear();
    EXPECT_NE(run({XKIT_MEDIA_LOCK, XKIT_TEST_DATA "/tone.mp4", f / "film.mp4", f / "shelf"}, printed), 0) << "a locked film written over";
    struct stat st {};
    ASSERT_EQ(::stat((f / "shelf").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
    ASSERT_EQ(::stat((f / "publisher").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
    licence::Shelf shelf;
    std::string why;
    ASSERT_TRUE(licence::loadShelf(f / "shelf", shelf, why)) << why;
    ASSERT_EQ(shelf.keys.size(), 3u) << "(the refused third film's key stays shelved: harmless, and never the other way about)";
    EXPECT_NE(shelf.keys[0].key, shelf.keys[1].key);

    // The film is locked: it doesn't open, it says which key it wants, and it isn't the
    // same file under another name.
    const int film = ::open((f / "film.mp4").c_str(), O_RDONLY | O_CLOEXEC);
    ASSERT_GE(film, 0);
    std::vector<licence::KeyId> wanted;
    {
        fbx::xkit::VideoDecoder locked;
        EXPECT_FALSE(locked.open(film, "film.mp4"));
        wanted = locked.keysWanted();
    }
    ASSERT_EQ(wanted, (std::vector<licence::KeyId>{shelf.keys[0].id}));
    EXPECT_FALSE(hasBytes(f / "film.mp4", shelf.keys[0].key)) << "the key is in the film";

    const licence::Device device = *licence::newDevice(), stranger = *licence::newDevice();
    std::ofstream(f / "devices") << "# who has paid\n" << licence::hex(device.pub) << " the test's own\n";

    // The server, on a port of its own choosing... it has none: one that's free now.
    uint16_t port = 0;
    {
        const int probe = licence::listenOn("127.0.0.1", port, why);
        ASSERT_GE(probe, 0) << why;
        ::close(probe);
    }
    const pid_t server = ::fork();
    if (server == 0) {
        ::execl(XKIT_LICENCE_SERVER, XKIT_LICENCE_SERVER, "--publisher", (f / "publisher").c_str(), "--shelf", (f / "shelf").c_str(), "--devices",
                (f / "devices").c_str(), "--port", std::to_string(port).c_str(), "--days", "30", nullptr);
        ::_exit(127);
    }
    struct Stop {
        pid_t pid;
        ~Stop() {
            ::kill(pid, SIGTERM);
            ::waitpid(pid, nullptr, 0);
        }
    } stop{server};

    licence::Nonce nonce{};
    std::vector<uint8_t> request = licence::request(device, wanted, nonce), body;
    int status = -1;
    for (int i = 0; i < 100 && status == -1; ++i) {   // (till it listens)
        status = call(port, post(request), body);
        if (status == -1) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_EQ(status, 200);
    const uint64_t now = static_cast<uint64_t>(::time(nullptr));
    const licence::Opened o = licence::open(device, nonce, publisher_pub, body, now);
    ASSERT_FALSE(o.refused);
    ASSERT_EQ(o.keys.size(), 1u);
    EXPECT_GE(o.not_after, now + 30 * 86400 - 60);
    EXPECT_LE(o.not_after, now + 30 * 86400 + 60);
    EXPECT_EQ(licence::open(device, nonce, publisher_pub, body, now + 31 * 86400).refused, licence::Refused::RunOut);
    {
        fbx::xkit::VideoDecoder d;
        d.setKeys({{o.keys[0].id, o.keys[0].key}});
        EXPECT_TRUE(d.open(film, "film.mp4"));
        EXPECT_EQ(d.width(), 64u);
        EXPECT_TRUE(d.hasAudio());
    }
    ::close(film);

    // Who gets none: a device that isn't listed; a film that isn't on the shelf; both films
    // asked for, one of them unknown.
    licence::Nonce n2{};
    EXPECT_EQ(call(port, post(licence::request(stranger, wanted, n2)), body), 403);
    EXPECT_TRUE(body.empty());
    const licence::KeyId unknown[] = {{1, 2, 3}};
    EXPECT_EQ(call(port, post(licence::request(device, unknown, n2)), body), 404);
    const licence::KeyId mixed[] = {shelf.keys[0].id, {1, 2, 3}};
    EXPECT_EQ(call(port, post(licence::request(device, mixed, n2)), body), 404);
    // Both of its films in one licence.
    const licence::KeyId both[] = {shelf.keys[0].id, shelf.keys[1].id};
    ASSERT_EQ(call(port, post(licence::request(device, both, n2)), body), 200);
    EXPECT_EQ(licence::open(device, n2, publisher_pub, body, now).keys.size(), 2u);

    // The device's side whole: its keys from its file, the keys fetched by a way to post.
    const licence::Post by_socket = [port](std::span<const uint8_t> asking, std::vector<uint8_t>& answer, int& http_status) {
        http_status = call(port, post(asking), answer);
        return http_status > 0;
    };
    licence::Device kept;
    ASSERT_TRUE(licence::loadOrMakeDevice(f / "device", kept, why)) << why;
    licence::Fetched got = licence::fetch(kept, both, publisher_pub, by_socket, now);
    EXPECT_EQ(got.none, licence::NoKeys::NotListed) << "a device the publisher hasn't listed yet";
    EXPECT_TRUE(got.keys.empty());
    got = licence::fetch(device, both, publisher_pub, by_socket, now);
    ASSERT_FALSE(got.none);
    ASSERT_EQ(got.keys.size(), 2u);
    EXPECT_EQ(got.keys[1].key, shelf.keys[1].key);
    EXPECT_GT(got.not_after, now);
    EXPECT_EQ(licence::fetch(device, mixed, publisher_pub, by_socket, now).none, licence::NoKeys::NotOnShelf);
    // Another publisher's server answering in this one's place; a clock past the licence.
    got = licence::fetch(device, both, licence::newPublisher()->pub, by_socket, now);
    EXPECT_EQ(got.none, licence::NoKeys::BadLicence);
    EXPECT_EQ(got.refused, licence::Refused::NotSigned);
    EXPECT_TRUE(got.keys.empty());
    EXPECT_EQ(licence::fetch(device, both, publisher_pub, by_socket, now + 40 * 86400).refused, licence::Refused::RunOut);
    // A server that answers an older request's licence again, or fewer keys than asked for.
    std::vector<uint8_t> old_answer;
    licence::Nonce old_nonce{};
    ASSERT_EQ(call(port, post(licence::request(device, both, old_nonce)), old_answer), 200);
    got = licence::fetch(device, both, publisher_pub, [&](std::span<const uint8_t>, std::vector<uint8_t>& answer, int& s) { return answer = old_answer, s = 200, true; }, now);
    EXPECT_EQ(got.refused, licence::Refused::NotForUs);
    got = licence::fetch(device, both, publisher_pub, [&](std::span<const uint8_t> asking, std::vector<uint8_t>& answer, int& s) {
        std::vector<uint8_t> fewer(asking.begin(), asking.end() - 16);   // (the server asked for one of the two)
        fewer[5 + 32 + 16] = 1;
        return (s = call(port, post(fewer), answer)) > 0;
    }, now);
    EXPECT_EQ(got.none, licence::NoKeys::BadLicence);
    EXPECT_TRUE(got.keys.empty());
    // No server there; no way to post at all.
    EXPECT_EQ(licence::fetch(device, both, publisher_pub, [](std::span<const uint8_t>, std::vector<uint8_t>&, int&) { return false; }, now).none, licence::NoKeys::NoAnswer);
    EXPECT_EQ(licence::fetch(device, both, publisher_pub, nullptr, now).none, licence::NoKeys::NoAnswer);
    EXPECT_EQ(licence::fetch(device, both, publisher_pub, [](std::span<const uint8_t>, std::vector<uint8_t>&, int& s) { return s = 500, true; }, now).none, licence::NoKeys::ServerSaidNo);

    // What isn't a request for a licence.
    EXPECT_EQ(call(port, "GET /licence HTTP/1.1\r\n\r\n", body), 405);
    EXPECT_EQ(call(port, "GET /shelf HTTP/1.1\r\n\r\n", body), 405);
    EXPECT_EQ(call(port, post(request, "/shelf"), body), 404);
    EXPECT_EQ(call(port, post(request, "/licence/../shelf"), body), 404);
    EXPECT_EQ(call(port, "POST /licence HTTP/1.1\r\n\r\n", body), 411);
    EXPECT_EQ(call(port, "POST /licence HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", body), 411);
    EXPECT_EQ(call(port, "POST /licence HTTP/1.1\r\nContent-Length: 100000\r\n\r\n", body), 413);
    EXPECT_EQ(call(port, "POST /licence HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n", body), 400);
    EXPECT_EQ(call(port, "POST /licence HTTP/1.1\r\nContent-Length: -5\r\n\r\n", body), 400);
    EXPECT_EQ(call(port, "POST /licence HTTP/1.1\r\nContent-Length: 4\r\n\r\nFBXR", body), 400);
    EXPECT_EQ(call(port, post(request) + "more", body), 400);
    EXPECT_EQ(call(port, "nonsense\r\n\r\n", body), 400);
    EXPECT_EQ(call(port, std::string(20000, 'a'), body), 400);
    EXPECT_EQ(call(port, "", body), 408) << "a caller that says nothing and goes";
    // A caller that stops halfway and stays: let go after 5 seconds, and the next is served.
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(call(port, "POST /licence HTTP/1.1\r\nContent-Length: 70\r\n\r\nFBXR", body, true), 408);
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - before).count();
    EXPECT_GE(waited, 4000);
    EXPECT_LE(waited, 8000);
    EXPECT_EQ(call(port, post(request), body), 200);
}

TEST(MediaPublish, FilesThatArentRightAreRefusedWithTheirLine) {
    Folder f;
    std::string why;
    licence::Shelf shelf;
    std::ofstream(f / "shelf") << "# films\n\n000102030405060708090a0b0c0d0e0f=101112131415161718191a1b1c1d1e1f\n  A0A1A2A3A4A5A6A7A8A9AAABACADAEAF=b0b1b2b3b4b5b6b7b8b9babbbcbdbebf\r\n";
    ASSERT_TRUE(licence::loadShelf(f / "shelf", shelf, why)) << why;
    ASSERT_EQ(shelf.keys.size(), 2u);
    EXPECT_EQ(shelf.keys[1].id[0], 0xa0);
    EXPECT_EQ(shelf.find(shelf.keys[0].id), shelf.keys[0].key);
    EXPECT_FALSE(shelf.find(licence::KeyId{}));
    for (const char* bad : {"000102030405060708090a0b0c0d0e0f=1011", "000102030405060708090a0b0c0d0e0f", "zz0102030405060708090a0b0c0d0e0f=101112131415161718191a1b1c1d1e1f",
                            "000102030405060708090a0b0c0d0e0f=101112131415161718191a1b1c1d1e1f\n000102030405060708090a0b0c0d0e0f=101112131415161718191a1b1c1d1e1f"}) {
        std::ofstream(f / "bad") << "# one\n" << bad << "\n";
        licence::Shelf s;
        why.clear();
        EXPECT_FALSE(licence::loadShelf(f / "bad", s, why)) << bad;
        EXPECT_NE(why.find("line "), std::string::npos) << why;
    }
    EXPECT_FALSE(licence::loadShelf(f / "none", shelf, why));
    licence::Publisher p;
    std::ofstream(f / "p1") << "secret=" << std::string(64, 'a') << "\n";
    EXPECT_FALSE(licence::loadPublisher(f / "p1", p, why));
    std::ofstream(f / "p2") << "secret=" << std::string(64, 'a') << "\npublic=" << std::string(63, 'b') << "\n";
    EXPECT_FALSE(licence::loadPublisher(f / "p2", p, why));
    std::vector<std::array<uint8_t, 32>> devices;
    std::ofstream(f / "d") << std::string(64, '1') << "\n" << std::string(64, '2') << "\tsecond\nshort\n";
    EXPECT_FALSE(licence::loadDevices(f / "d", devices, why));
    EXPECT_NE(why.find("line 3"), std::string::npos) << why;
    // Not an MP4, and nothing left behind.
    licence::Key k{};
    EXPECT_FALSE(licence::lockFile(f / "shelf", f / "out.mp4", k, why));
    EXPECT_NE(::access((f / "out.mp4").c_str(), F_OK), 0);
}

TEST(MediaPublish, ADevicesKeysAreMadeOnceAndKeptToItsUser) {
    Folder f;
    std::string why;
    licence::Device first, again;
    ASSERT_TRUE(licence::loadOrMakeDevice(f / "device", first, why)) << why;
    ASSERT_TRUE(licence::loadOrMakeDevice(f / "device", again, why)) << why;
    EXPECT_EQ(first.pub, again.pub);
    EXPECT_EQ(first.secret, again.secret);
    EXPECT_NE(first.pub, (std::array<uint8_t, 32>{}));
    struct stat st {};
    ASSERT_EQ(::stat((f / "device").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
    // They are a pair: a licence made for the public one opens with the secret one.
    const licence::Publisher p = *licence::newPublisher();
    licence::Nonce nonce{};
    const licence::KeyId ids[] = {{7}};
    const auto l = licence::issue(p, licence::request(again, ids, nonce), [](const licence::KeyId&) { return licence::ContentKey{9}; }, 0);
    EXPECT_FALSE(licence::open(again, nonce, p.pub, l, 0).refused);
    // Nothing left beside it.
    std::string listed;
    EXPECT_EQ(run({"/bin/ls", "-A", f.path}, listed), 0);
    EXPECT_EQ(listed, "device\n");

    // Many starting at once: one pair for all.
    std::vector<licence::Device> made(8);
    std::vector<std::thread> starting;
    for (licence::Device& d : made)
        starting.emplace_back([&d, &f] {
            std::string w;
            EXPECT_TRUE(licence::loadOrMakeDevice(f / "raced", d, w)) << w;
        });
    for (std::thread& t : starting) t.join();
    for (const licence::Device& d : made) EXPECT_EQ(d.secret, made[0].secret);

    // Readable by others; not such a file; a link to one elsewhere; a folder that isn't there.
    ::chmod((f / "device").c_str(), 0644);
    EXPECT_FALSE(licence::loadOrMakeDevice(f / "device", again, why));
    EXPECT_NE(why.find("600"), std::string::npos) << why;
    std::ofstream(f / "other") << "secret=1\n";
    ::chmod((f / "other").c_str(), 0600);
    EXPECT_FALSE(licence::loadOrMakeDevice(f / "other", again, why));
    ASSERT_EQ(::symlink((f / "raced").c_str(), (f / "link").c_str()), 0);
    EXPECT_FALSE(licence::loadOrMakeDevice(f / "link", again, why));
    EXPECT_FALSE(licence::loadOrMakeDevice(f / "none/device", again, why));
}
