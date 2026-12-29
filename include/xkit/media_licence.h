#pragma once
// Licences for our own protected media (ROADMAP, Protected media, step 2): how a film's key
// gets from whoever publishes it to one device, and to no other.
//
//   the device      request(): "these key IDs, for this device (its public key), this once"
//   the publisher   issue():   the keys, each wrapped so that device alone can unwrap it,
//                              with the rules (until when), signed
//   the device      open():    the signature is the publisher's, it's for this device and
//                              this request, it hasn't run out: the keys, for the player
//                              (VideoDecoder::setKeys)
//
// What carries the two messages (a web request, a file) isn't this file's business, nor
// who may have a licence: the publisher's server decides that before it calls issue().
//
// By standard pieces alone (OpenSSL's): X25519 to agree on a secret, HKDF-SHA256 to make a
// key of it, AES-256-GCM to wrap, Ed25519 to sign. Nothing of anyone else's content
// protection is in it, and it opens nothing but what was published with it.
//
// The device's side of it whole is fetch(): a request made, sent by whatever the app sends
// by, the answer opened. The device's own keys are kept in a file only its user reads
// (loadOrMakeDevice).
//
// What it doesn't do: keep the device's private key, or the keys once unwrapped, from the
// person who owns the computer. That's steps 3 and 4.
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fbx::xkit::licence {

using KeyId = std::array<uint8_t, 16>;
using ContentKey = std::array<uint8_t, 16>;
using Nonce = std::array<uint8_t, 16>;

// A device's own pair of keys: made once, the private one kept by the device.
struct Device {
    std::array<uint8_t, 32> secret{}, pub{};
};
[[nodiscard]] std::optional<Device> newDevice() noexcept;

// A publisher's pair, to sign licences with; apps that play its media carry the public one.
struct Publisher {
    std::array<uint8_t, 32> secret{}, pub{};
};
[[nodiscard]] std::optional<Publisher> newPublisher() noexcept;

// The device asks for the keys of `ids` (1 to 32 of them). `nonce`: this request's own
// number, to be given to open() with the answer. Empty: it couldn't be made.
[[nodiscard]] std::vector<uint8_t> request(const Device& device, std::span<const KeyId> ids, Nonce& nonce) noexcept;

// What a request asks, for the publisher's server to decide by. Nothing: it isn't a request.
struct Asked {
    std::array<uint8_t, 32> device{};
    std::vector<KeyId> ids;
};
[[nodiscard]] std::optional<Asked> asked(std::span<const uint8_t> request) noexcept;

// The publisher answers `request`: `key_of` gives a key ID's key (nothing: not one of ours,
// and no licence is issued at all); `not_after`: the last second (Unix time) the licence
// is good, 0 for ever. Empty: no licence.
[[nodiscard]] std::vector<uint8_t> issue(const Publisher& publisher, std::span<const uint8_t> request,
                                         const std::function<std::optional<ContentKey>(const KeyId&)>& key_of, uint64_t not_after) noexcept;

struct Key {
    KeyId id{};
    ContentKey key{};
};
enum class Refused {
    Malformed,     // not a licence, or of a version this doesn't know
    NotSigned,     // the signature isn't this publisher's (or it was changed on the way)
    NotForUs,      // made for another device, or for another request (an old answer sent again)
    RunOut,        // its time is over
    Damaged,       // a key in it doesn't unwrap
};
struct Opened {
    std::vector<Key> keys;
    uint64_t not_after = 0;   // 0: for ever
    std::optional<Refused> refused;   // set: there are no keys
};
// The device opens the answer to the request it made with `nonce`. `now`: Unix time.
[[nodiscard]] Opened open(const Device& device, const Nonce& nonce, const std::array<uint8_t, 32>& publisher_pub,
                          std::span<const uint8_t> licence, uint64_t now) noexcept;

[[nodiscard]] std::string hex(std::span<const uint8_t> bytes);
// Exactly out.size() bytes of hex, or false.
[[nodiscard]] bool unhex(std::string_view text, std::span<uint8_t> out) noexcept;

// The device's keys, from the file at `path`; made and kept there, 0600, the first time.
// (Two programs starting at once get the same ones.) False, and `why`: it can't be read or
// made, it isn't such a file, or others than its owner can read it.
[[nodiscard]] bool loadOrMakeDevice(const std::string& path, Device& device, std::string& why) noexcept;

// How a request gets to the publisher's server and its answer back: the app's own way (a
// POST of `request` to the server's /licence; the body it answers with, and its HTTP
// status). False: no answer at all.
using Post = std::function<bool(std::span<const uint8_t> request, std::vector<uint8_t>& answer, int& http_status)>;

enum class NoKeys {
    NoAnswer,     // the server wasn't reached
    NotListed,    // the server doesn't know this device (403)
    NotOnShelf,   // the server hasn't one of the keys asked for (404)
    ServerSaidNo, // anything else but 200
    BadLicence,   // what came isn't a licence this device may use: `refused` says why
};
struct Fetched {
    std::vector<Key> keys;
    uint64_t not_after = 0;
    std::optional<NoKeys> none;       // set: there are no keys
    std::optional<Refused> refused;   // with BadLicence
    int http_status = 0;
};
// The keys of `ids`, fetched: asked for, sent by `post`, and opened as open() does (the
// publisher's signature, this device, this request, its time by `now`).
[[nodiscard]] Fetched fetch(const Device& device, std::span<const KeyId> ids, const std::array<uint8_t, 32>& publisher_pub, const Post& post, uint64_t now) noexcept;

}  // namespace fbx::xkit::licence
