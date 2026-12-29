// fbx-licence-server: gives the keys on a publisher's shelf, by licence, to the devices the
// publisher has listed (xkit/media_publish.h).
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include "xkit/media_publish.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace licence = fbx::xkit::licence;

namespace {

std::atomic<bool> g_stop{false};
void stop(int) { g_stop.store(true); }

int usage() {
    std::fprintf(stderr,
                 "usage: fbx-licence-server --new-publisher <file>\n"
                 "       fbx-licence-server --publisher <file> --shelf <file> --devices <file>\n"
                 "                          [--listen <IPv4 address>] [--port <n>] [--days <n>]\n"
                 "The first makes a publisher's keys and prints the public one, for the apps that play\n"
                 "its media. The second answers POST /licence. It listens on 127.0.0.1, port 8470,\n"
                 "unless told otherwise; licences are good for --days days (0, as it is: for ever).\n"
                 "The files are read once, as it starts.\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    std::string publisher_path, shelf_path, devices_path, address = "127.0.0.1", fresh;
    long port = 8470, days = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (i + 1 >= argc) return usage();
        const char* v = argv[++i];
        char* end = nullptr;
        if (a == "--new-publisher") fresh = v;
        else if (a == "--publisher") publisher_path = v;
        else if (a == "--shelf") shelf_path = v;
        else if (a == "--devices") devices_path = v;
        else if (a == "--listen") address = v;
        else if (a == "--port") { port = std::strtol(v, &end, 10); if (*v == 0 || *end != 0 || port < 1 || port > 65535) return usage(); }
        else if (a == "--days") { days = std::strtol(v, &end, 10); if (*v == 0 || *end != 0 || days < 0 || days > 36500) return usage(); }
        else return usage();
    }
    std::string why;
    licence::Rules rules;
    if (!fresh.empty()) {
        if (argc != 3) return usage();
        if (!licence::writeNewPublisher(fresh, rules.publisher, why)) {
            std::fprintf(stderr, "fbx-licence-server: %s\n", why.c_str());
            return 1;
        }
        std::printf("%s\n", licence::hex(rules.publisher.pub).c_str());
        return 0;
    }
    if (publisher_path.empty() || shelf_path.empty() || devices_path.empty()) return usage();
    if (!licence::loadPublisher(publisher_path, rules.publisher, why) || !licence::loadShelf(shelf_path, rules.shelf, why) || !licence::loadDevices(devices_path, rules.devices, why)) {
        std::fprintf(stderr, "fbx-licence-server: %s\n", why.c_str());
        return 1;
    }
    rules.seconds = static_cast<uint64_t>(days) * 86400;
    uint16_t at = static_cast<uint16_t>(port);
    const int listener = licence::listenOn(address, at, why);
    if (listener < 0) {
        std::fprintf(stderr, "fbx-licence-server: %s\n", why.c_str());
        return 1;
    }
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    std::signal(SIGPIPE, SIG_IGN);
    std::printf("fbx-licence-server: %zu keys, %zu devices, on %s port %u\n", rules.shelf.keys.size(), rules.devices.size(), address.c_str(), unsigned{at});
    std::fflush(stdout);
    licence::serve(listener, rules, g_stop);
    ::close(listener);
    return 0;
}
