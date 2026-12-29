// fbx-media-lock: locks an MP4 under a new key and puts the key on the publisher's shelf
// (xkit/media_publish.h).
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include "xkit/media_publish.h"

#include <cstdio>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <sys/stat.h>
#include <unistd.h>

namespace licence = fbx::xkit::licence;

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: fbx-media-lock <film.mp4> <locked.mp4> <shelf>\n"
                             "Locks the film under a new key, kept in the shelf file (made if there's none).\n"
                             "The locked file plays only by a licence from fbx-licence-server with that shelf.\n");
        return 2;
    }
    const std::string in = argv[1], out = argv[2], shelf_path = argv[3];
    std::string why;
    // The shelf read first: a film locked under a key that then can't be kept is lost.
    licence::Shelf shelf;
    struct stat st {};
    if (::stat(shelf_path.c_str(), &st) == 0 && !licence::loadShelf(shelf_path, shelf, why)) {
        std::fprintf(stderr, "fbx-media-lock: %s\n", why.c_str());
        return 1;
    }
    licence::Key key;
    if (RAND_bytes(key.id.data(), 16) != 1 || RAND_bytes(key.key.data(), 16) != 1 || shelf.find(key.id)) {
        std::fprintf(stderr, "fbx-media-lock: a new key couldn't be made\n");
        return 1;
    }
    // The key on the shelf before the film is locked with it, for the same reason.
    if (!licence::addToShelf(shelf_path, key, why) || !licence::lockFile(in, out, key, why)) {
        std::fprintf(stderr, "fbx-media-lock: %s\n", why.c_str());
        return 1;
    }
    OPENSSL_cleanse(key.key.data(), key.key.size());
    std::printf("%s locked, key ID %s\n", out.c_str(), licence::hex(key.id).c_str());
    return 0;
}
