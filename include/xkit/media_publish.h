#pragma once
// The publisher's side of our own protected media (ROADMAP, Protected media, step 2): a film
// is locked, its key is kept on a shelf, and a licence server gives that key, by licence
// (xkit/media_licence.h), to the devices the publisher has listed.
//
//   fbx-media-lock      locks an MP4 under a new key and puts the key on the shelf
//   fbx-licence-server  answers POST /licence: a request in, a licence out
//
// The files, all text, one entry a line, '#' a comment; those with secrets are made 0600:
//   the shelf       <key ID, 32 hex>=<key, 32 hex>
//   the publisher   secret=<64 hex>  and  public=<64 hex>
//   the devices     <a device's public key, 64 hex>  [anything after a space: a note]
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include "xkit/media_licence.h"

#include <atomic>
#include <string>
#include <string_view>
#include <vector>

namespace fbx::xkit::licence {

[[nodiscard]] std::string hex(std::span<const uint8_t> bytes);
// Exactly out.size() bytes of hex, or false.
[[nodiscard]] bool unhex(std::string_view text, std::span<uint8_t> out) noexcept;

// The shelf: every film's key, by its ID.
struct Shelf {
    std::vector<Key> keys;
    [[nodiscard]] std::optional<ContentKey> find(const KeyId& id) const noexcept;
};
// False: it can't be read, or a line of it isn't a key (`why` says which).
[[nodiscard]] bool loadShelf(const std::string& path, Shelf& shelf, std::string& why);
// One more key at its end (the file made, 0600, if there's none).
[[nodiscard]] bool addToShelf(const std::string& path, const Key& key, std::string& why);

[[nodiscard]] bool loadPublisher(const std::string& path, Publisher& publisher, std::string& why);
// A new publisher's file. Never over one that's there: licences signed by it would be lost.
[[nodiscard]] bool writeNewPublisher(const std::string& path, Publisher& publisher, std::string& why);
[[nodiscard]] bool loadDevices(const std::string& path, std::vector<std::array<uint8_t, 32>>& devices, std::string& why);

// Locks the MP4 `in` into `out` (which mustn't exist) under `key`: its pictures and sound
// encrypted (cenc, AES-CTR), nothing decoded or encoded again.
[[nodiscard]] bool lockFile(const std::string& in, const std::string& out, const Key& key, std::string& why);

// What the server answers by.
struct Rules {
    Publisher publisher;
    Shelf shelf;
    std::vector<std::array<uint8_t, 32>> devices;   // who may have a licence: these, no others
    uint64_t seconds = 0;                           // how long a licence is good; 0: for ever
};
// The answer to one licence request. Empty: none, and `status` says why as HTTP does
// (400 not a request, 403 not a listed device, 404 a key that isn't on the shelf).
[[nodiscard]] std::vector<uint8_t> answer(const Rules& rules, std::span<const uint8_t> request, uint64_t now, int& status) noexcept;

// A socket listening on `address` (an IPv4 one) and `port` (0: any free one; `port` is set
// to the one it got). -1: it couldn't.
[[nodiscard]] int listenOn(const std::string& address, uint16_t& port, std::string& why) noexcept;
// Answers on `listener`, one caller at a time, each given 5 seconds, until `stop` is set.
void serve(int listener, const Rules& rules, const std::atomic<bool>& stop) noexcept;

}  // namespace fbx::xkit::licence
