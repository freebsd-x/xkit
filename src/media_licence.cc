// Licences for our own protected media (xkit/media_licence.h).
//
// The request:  "FBXR" 1 | device's public key (32) | nonce (16) | how many (1) | key IDs (16 each)
// The licence:  "FBXL" 1 | nonce (16) | device's public key (32) | not after (8, big-endian)
//               | the publisher's one-time public key (32) | how many (1)
//               | for each: key ID (16), the key wrapped (16), its tag (16)
//               | the signature (64) of all before it
// A key is wrapped by AES-256-GCM under HKDF-SHA256(X25519(one-time key, device's key),
// salt: the nonce, info: "fbx-licence-v1" and both public keys); its place in the licence
// is its IV, and what goes before the keys, with its ID, is authenticated with it.
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include "xkit/media_licence.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fbx::xkit::licence {

namespace {

constexpr uint8_t kRequestMagic[5] = {'F', 'B', 'X', 'R', 1};
constexpr uint8_t kLicenceMagic[5] = {'F', 'B', 'X', 'L', 1};
constexpr size_t kMostIds = 32;
constexpr size_t kHead = 5 + 16 + 32 + 8 + 32 + 1;   // the licence, up to its keys
constexpr size_t kEach = 16 + 16 + 16;
constexpr size_t kSignature = 64;

struct Pkey {
    EVP_PKEY* p = nullptr;
    ~Pkey() { EVP_PKEY_free(p); }
};

// A new pair of `type`: its raw private and public halves.
bool newPair(int type, std::array<uint8_t, 32>& secret, std::array<uint8_t, 32>& pub) {
    Pkey key;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(type, nullptr);
    const bool made = ctx && EVP_PKEY_keygen_init(ctx) == 1 && EVP_PKEY_keygen(ctx, &key.p) == 1;
    EVP_PKEY_CTX_free(ctx);
    size_t n = 32, m = 32;
    return made && EVP_PKEY_get_raw_private_key(key.p, secret.data(), &n) == 1 && n == 32 && EVP_PKEY_get_raw_public_key(key.p, pub.data(), &m) == 1 && m == 32;
}

// X25519 of our private half and their public half.
bool agree(const std::array<uint8_t, 32>& secret, const uint8_t* their_pub, std::array<uint8_t, 32>& shared) {
    Pkey ours{EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, secret.data(), 32)};
    Pkey theirs{EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, their_pub, 32)};
    if (!ours.p || !theirs.p) return false;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new(ours.p, nullptr);
    size_t n = 32;
    const bool done = ctx && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_derive_set_peer(ctx, theirs.p) == 1 && EVP_PKEY_derive(ctx, shared.data(), &n) == 1 && n == 32;
    EVP_PKEY_CTX_free(ctx);
    // (All zeroes: a public key chosen to make it so. Not a secret.)
    static const std::array<uint8_t, 32> kZero{};
    return done && CRYPTO_memcmp(shared.data(), kZero.data(), 32) != 0;
}

// The key that wraps: of the shared secret, for this request and these two alone.
bool wrappingKey(const std::array<uint8_t, 32>& shared, const uint8_t* nonce, const uint8_t* once_pub, const uint8_t* device_pub, std::array<uint8_t, 32>& out) {
    uint8_t info[14 + 32 + 32];
    std::memcpy(info, "fbx-licence-v1", 14);
    std::memcpy(info + 14, once_pub, 32);
    std::memcpy(info + 46, device_pub, 32);
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
    size_t n = out.size();
    const bool done = ctx && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) == 1 && EVP_PKEY_CTX_set1_hkdf_salt(ctx, nonce, 16) == 1 &&
                      EVP_PKEY_CTX_set1_hkdf_key(ctx, shared.data(), 32) == 1 && EVP_PKEY_CTX_add1_hkdf_info(ctx, info, sizeof(info)) == 1 &&
                      EVP_PKEY_derive(ctx, out.data(), &n) == 1 && n == out.size();
    EVP_PKEY_CTX_free(ctx);
    return done;
}

// AES-256-GCM over a key of 16 bytes, at place `index` of the licence. `aad`: the licence's
// head, then the key's ID.
bool gcm(bool wrap, const std::array<uint8_t, 32>& key, size_t index, const uint8_t* head, const uint8_t* id, const uint8_t* in, uint8_t* out, uint8_t* tag) {
    uint8_t iv[12]{};
    iv[11] = static_cast<uint8_t>(index);
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    int n = 0;
    bool done = ctx && EVP_CipherInit_ex(ctx, EVP_aes_256_gcm(), nullptr, key.data(), iv, wrap ? 1 : 0) == 1;
    if (done && !wrap) done = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag) == 1;
    done = done && EVP_CipherUpdate(ctx, nullptr, &n, head, static_cast<int>(kHead)) == 1 && EVP_CipherUpdate(ctx, nullptr, &n, id, 16) == 1 &&
           EVP_CipherUpdate(ctx, out, &n, in, 16) == 1 && n == 16 && EVP_CipherFinal_ex(ctx, out + 16, &n) == 1;
    if (done && wrap) done = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) == 1;
    EVP_CIPHER_CTX_free(ctx);
    return done;
}

}  // namespace

std::optional<Device> newDevice() noexcept {
    Device d;
    if (!newPair(EVP_PKEY_X25519, d.secret, d.pub)) return std::nullopt;
    return d;
}

std::optional<Publisher> newPublisher() noexcept {
    Publisher p;
    if (!newPair(EVP_PKEY_ED25519, p.secret, p.pub)) return std::nullopt;
    return p;
}

std::vector<uint8_t> request(const Device& device, std::span<const KeyId> ids, Nonce& nonce) noexcept {
    try {
        if (ids.empty() || ids.size() > kMostIds || RAND_bytes(nonce.data(), static_cast<int>(nonce.size())) != 1) return {};
        std::vector<uint8_t> out(kRequestMagic, kRequestMagic + 5);
        out.insert(out.end(), device.pub.begin(), device.pub.end());
        out.insert(out.end(), nonce.begin(), nonce.end());
        out.push_back(static_cast<uint8_t>(ids.size()));
        for (const KeyId& id : ids) out.insert(out.end(), id.begin(), id.end());
        return out;
    } catch (...) {
        return {};
    }
}

std::optional<Asked> asked(std::span<const uint8_t> request) noexcept {
    try {
        constexpr size_t kFixed = 5 + 32 + 16 + 1;
        if (request.size() < kFixed || std::memcmp(request.data(), kRequestMagic, 5) != 0) return std::nullopt;
        const size_t count = request[kFixed - 1];
        if (count == 0 || count > kMostIds || request.size() != kFixed + count * 16) return std::nullopt;
        Asked a;
        std::memcpy(a.device.data(), request.data() + 5, 32);
        for (size_t i = 0; i < count; ++i) {
            KeyId id;
            std::memcpy(id.data(), request.data() + kFixed + i * 16, 16);
            a.ids.push_back(id);
        }
        return a;
    } catch (...) {
        return std::nullopt;
    }
}

std::vector<uint8_t> issue(const Publisher& publisher, std::span<const uint8_t> request,
                           const std::function<std::optional<ContentKey>(const KeyId&)>& key_of, uint64_t not_after) noexcept {
    try {
        const auto a = asked(request);
        if (!a || !key_of) return {};
        // A pair for this licence alone: what wraps its keys can't be worked out again
        // from the publisher's own key, should that ever be had.
        std::array<uint8_t, 32> once_secret{}, once_pub{}, shared{}, wrapping{};
        if (!newPair(EVP_PKEY_X25519, once_secret, once_pub) || !agree(once_secret, a->device.data(), shared)) return {};
        const uint8_t* nonce = request.data() + 5 + 32;
        if (!wrappingKey(shared, nonce, once_pub.data(), a->device.data(), wrapping)) return {};

        std::vector<uint8_t> out(kLicenceMagic, kLicenceMagic + 5);
        out.insert(out.end(), nonce, nonce + 16);
        out.insert(out.end(), a->device.begin(), a->device.end());
        for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(not_after >> shift));
        out.insert(out.end(), once_pub.begin(), once_pub.end());
        out.push_back(static_cast<uint8_t>(a->ids.size()));
        const std::vector<uint8_t> head = out;   // (authenticated with each key)
        bool all = true;
        for (size_t i = 0; i < a->ids.size() && all; ++i) {
            auto key = key_of(a->ids[i]);
            uint8_t wrapped[32]{}, tag[16]{};
            all = key && gcm(true, wrapping, i, head.data(), a->ids[i].data(), key->data(), wrapped, tag);
            if (key) OPENSSL_cleanse(key->data(), key->size());
            out.insert(out.end(), a->ids[i].begin(), a->ids[i].end());
            out.insert(out.end(), wrapped, wrapped + 16);
            out.insert(out.end(), tag, tag + 16);
        }
        OPENSSL_cleanse(once_secret.data(), 32);
        OPENSSL_cleanse(shared.data(), 32);
        OPENSSL_cleanse(wrapping.data(), 32);
        if (!all) return {};

        Pkey signer{EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, publisher.secret.data(), 32)};
        EVP_MD_CTX* md = EVP_MD_CTX_new();
        uint8_t signature[kSignature];
        size_t n = sizeof(signature);
        const bool is_signed = signer.p && md && EVP_DigestSignInit(md, nullptr, nullptr, nullptr, signer.p) == 1 &&
                               EVP_DigestSign(md, signature, &n, out.data(), out.size()) == 1 && n == kSignature;
        EVP_MD_CTX_free(md);
        if (!is_signed) return {};
        out.insert(out.end(), signature, signature + kSignature);
        return out;
    } catch (...) {
        return {};
    }
}

Opened open(const Device& device, const Nonce& nonce, const std::array<uint8_t, 32>& publisher_pub, std::span<const uint8_t> licence, uint64_t now) noexcept {
    Opened o;
    try {
        if (licence.size() < kHead + kEach + kSignature || std::memcmp(licence.data(), kLicenceMagic, 5) != 0) return o.refused = Refused::Malformed, o;
        const size_t count = licence[kHead - 1];
        if (count == 0 || count > kMostIds || licence.size() != kHead + count * kEach + kSignature) return o.refused = Refused::Malformed, o;

        // Whose it is, before anything in it is believed.
        const size_t body = licence.size() - kSignature;
        Pkey signer{EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, publisher_pub.data(), 32)};
        EVP_MD_CTX* md = EVP_MD_CTX_new();
        const bool ours = signer.p && md && EVP_DigestVerifyInit(md, nullptr, nullptr, nullptr, signer.p) == 1 &&
                          EVP_DigestVerify(md, licence.data() + body, kSignature, licence.data(), body) == 1;
        EVP_MD_CTX_free(md);
        if (!ours) return o.refused = Refused::NotSigned, o;

        const uint8_t* at = licence.data() + 5;
        if (CRYPTO_memcmp(at, nonce.data(), 16) != 0 || CRYPTO_memcmp(at + 16, device.pub.data(), 32) != 0) return o.refused = Refused::NotForUs, o;
        uint64_t not_after = 0;
        for (int i = 0; i < 8; ++i) not_after = not_after << 8 | at[48 + i];
        if (not_after != 0 && now > not_after) return o.refused = Refused::RunOut, o;

        const uint8_t* once_pub = at + 56;
        std::array<uint8_t, 32> shared{}, wrapping{};
        if (!agree(device.secret, once_pub, shared) || !wrappingKey(shared, nonce.data(), once_pub, device.pub.data(), wrapping)) return o.refused = Refused::Damaged, o;
        bool all = true;
        for (size_t i = 0; i < count && all; ++i) {
            const uint8_t* each = licence.data() + kHead + i * kEach;
            Key k;
            std::memcpy(k.id.data(), each, 16);
            uint8_t plain[32]{}, tag[16];
            std::memcpy(tag, each + 32, 16);
            all = gcm(false, wrapping, i, licence.data(), each, each + 16, plain, tag);
            std::memcpy(k.key.data(), plain, 16);
            OPENSSL_cleanse(plain, sizeof(plain));
            o.keys.push_back(k);
        }
        OPENSSL_cleanse(shared.data(), 32);
        OPENSSL_cleanse(wrapping.data(), 32);
        if (!all) {
            for (Key& k : o.keys) OPENSSL_cleanse(k.key.data(), k.key.size());
            o.keys.clear();
            return o.refused = Refused::Damaged, o;
        }
        o.not_after = not_after;
        return o;
    } catch (...) {
        o.keys.clear();
        o.refused = Refused::Malformed;
        return o;
    }
}

std::string hex(std::span<const uint8_t> bytes) {
    static const char* const kHex = "0123456789abcdef";
    std::string out;
    for (const uint8_t b : bytes) {
        out += kHex[b >> 4];
        out += kHex[b & 15];
    }
    return out;
}

bool unhex(std::string_view text, std::span<uint8_t> out) noexcept {
    if (text.size() != out.size() * 2) return false;
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (size_t i = 0; i < out.size(); ++i) {
        const int high = digit(text[i * 2]), low = digit(text[i * 2 + 1]);
        if (high < 0 || low < 0) return false;
        out[i] = static_cast<uint8_t>(high << 4 | low);
    }
    return true;
}

namespace {

// The device's file as it's written: "secret=<64 hex>\npublic=<64 hex>\n".
bool readDevice(int fd, Device& device) {
    char text[256];
    const ssize_t n = ::read(fd, text, sizeof(text));
    bool is_one = false;
    if (n == 7 + 64 + 1 + 7 + 64 + 1) {
        const std::string_view t(text, static_cast<size_t>(n));
        is_one = t.substr(0, 7) == "secret=" && t[71] == '\n' && t.substr(72, 7) == "public=" && t[143] == '\n' && unhex(t.substr(7, 64), device.secret) &&
                 unhex(t.substr(79, 64), device.pub);
    }
    OPENSSL_cleanse(text, sizeof(text));
    return is_one;
}

}  // namespace

bool loadOrMakeDevice(const std::string& path, Device& device, std::string& why) noexcept {
    try {
        for (int attempt = 0; attempt < 2; ++attempt) {
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
            if (fd >= 0) {
                struct stat st {};
                const bool ours = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == ::geteuid() && (st.st_mode & 077) == 0;
                const bool read = ours && readDevice(fd, device);
                ::close(fd);
                if (!ours) return why = path + ": not a file of this user's alone (it wants mode 600)", false;
                if (!read) return why = path + ": not a device's keys", false;
                return true;
            }
            if (errno != ENOENT) return why = path + ": " + std::strerror(errno), false;
            // None yet: written whole under another name, then given this one only if there's
            // still none (link fails if there is: the other program's are then read).
            const auto made = newDevice();
            if (!made) return why = "a new pair of keys couldn't be made", false;
            // (a name no other program, nor thread of this one, has: mkstemp's, made 0600)
            std::string spare = path + ".new.XXXXXX";
            const int out = ::mkstemp(spare.data());
            if (out < 0) return why = spare + ": " + std::strerror(errno), false;
            std::string text = "secret=" + hex(made->secret) + "\npublic=" + hex(made->pub) + "\n";
            const bool written = ::write(out, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && ::fsync(out) == 0;
            const int write_error = errno;
            ::close(out);
            OPENSSL_cleanse(text.data(), text.size());
            const bool placed = written && ::link(spare.c_str(), path.c_str()) == 0;
            const int link_error = errno;
            ::unlink(spare.c_str());
            if (!written) return why = spare + ": " + std::strerror(write_error), false;
            if (!placed && link_error != EEXIST) return why = path + ": " + std::strerror(link_error), false;
        }
        return why = path + ": it keeps going away", false;
    } catch (...) {
        return why = "out of memory", false;
    }
}

Fetched fetch(const Device& device, std::span<const KeyId> ids, const std::array<uint8_t, 32>& publisher_pub, const Post& post, uint64_t now) noexcept {
    Fetched f;
    try {
        Nonce nonce{};
        const std::vector<uint8_t> asking = request(device, ids, nonce);
        std::vector<uint8_t> answer;
        if (asking.empty() || !post || !post(asking, answer, f.http_status)) return f.none = NoKeys::NoAnswer, f;
        if (f.http_status != 200) return f.none = f.http_status == 403 ? NoKeys::NotListed : f.http_status == 404 ? NoKeys::NotOnShelf : NoKeys::ServerSaidNo, f;
        Opened o = open(device, nonce, publisher_pub, answer, now);
        if (o.refused) return f.none = NoKeys::BadLicence, f.refused = o.refused, f;
        // All that were asked for, and nothing else.
        bool all = o.keys.size() == ids.size();
        for (size_t i = 0; all && i < ids.size(); ++i) all = o.keys[i].id == ids[i];
        if (!all) {
            for (Key& k : o.keys) OPENSSL_cleanse(k.key.data(), k.key.size());
            return f.none = NoKeys::BadLicence, f.refused = Refused::Malformed, f;
        }
        f.keys = std::move(o.keys);
        f.not_after = o.not_after;
        return f;
    } catch (...) {
        f.keys.clear();
        f.none = NoKeys::NoAnswer;
        return f;
    }
}

}  // namespace fbx::xkit::licence
