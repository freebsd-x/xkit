// Licences for our own protected media (xkit/media_licence.h): asked for, issued, opened,
// and what a device must refuse. The last test plays a protected clip with a key that came
// by licence.
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include "xkit/media_licence.h"

#include "xkit/video_decoder.h"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <unistd.h>

namespace licence = fbx::xkit::licence;
using licence::Refused;

namespace {

const licence::KeyId kFilm = {0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf, 0x10};
const licence::ContentKey kFilmKey = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
const licence::KeyId kOther = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
const licence::ContentKey kOtherKey = {16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};

// The publisher's shelf: the two films above.
std::optional<licence::ContentKey> shelf(const licence::KeyId& id) {
    if (id == kFilm) return kFilmKey;
    if (id == kOther) return kOtherKey;
    return std::nullopt;
}

struct Both {
    licence::Device device = *licence::newDevice();
    licence::Publisher publisher = *licence::newPublisher();
};

}  // namespace

TEST(MediaLicence, AskedForIssuedAndOpened) {
    Both b;
    licence::Nonce nonce{};
    const licence::KeyId ids[] = {kFilm, kOther};
    const std::vector<uint8_t> request = licence::request(b.device, ids, nonce);
    ASSERT_FALSE(request.empty());
    const auto a = licence::asked(request);
    ASSERT_TRUE(a);
    EXPECT_EQ(a->device, b.device.pub);
    EXPECT_EQ(a->ids, (std::vector<licence::KeyId>{kFilm, kOther}));

    const std::vector<uint8_t> l = licence::issue(b.publisher, request, shelf, 2'000'000'000);
    ASSERT_FALSE(l.empty());
    const licence::Opened o = licence::open(b.device, nonce, b.publisher.pub, l, 1'900'000'000);
    ASSERT_FALSE(o.refused);
    ASSERT_EQ(o.keys.size(), 2u);
    EXPECT_EQ(o.keys[0].id, kFilm);
    EXPECT_EQ(o.keys[0].key, kFilmKey);
    EXPECT_EQ(o.keys[1].id, kOther);
    EXPECT_EQ(o.keys[1].key, kOtherKey);
    EXPECT_EQ(o.not_after, 2'000'000'000u);

    // The keys aren't in it as they are, nor the same way twice.
    const auto has = [](const std::vector<uint8_t>& in, const licence::ContentKey& k) { return std::search(in.begin(), in.end(), k.begin(), k.end()) != in.end(); };
    EXPECT_FALSE(has(l, kFilmKey));
    EXPECT_FALSE(has(l, kOtherKey));
    const std::vector<uint8_t> again = licence::issue(b.publisher, request, shelf, 2'000'000'000);
    EXPECT_NE(again, l);
    EXPECT_FALSE(licence::open(b.device, nonce, b.publisher.pub, again, 0).refused);
}

TEST(MediaLicence, ADeviceRefusesWhatIsntItsOwn) {
    Both b;
    licence::Nonce nonce{};
    const licence::KeyId ids[] = {kFilm};
    const std::vector<uint8_t> request = licence::request(b.device, ids, nonce);
    const std::vector<uint8_t> l = licence::issue(b.publisher, request, shelf, 1000);
    ASSERT_FALSE(l.empty());
    const auto why = [&](const licence::Device& d, const licence::Nonce& n, const std::array<uint8_t, 32>& pub, const std::vector<uint8_t>& lic, uint64_t now) {
        const licence::Opened o = licence::open(d, n, pub, lic, now);
        EXPECT_TRUE(o.refused.has_value() == o.keys.empty());
        return o.refused;
    };
    EXPECT_FALSE(why(b.device, nonce, b.publisher.pub, l, 1000)) << "its last second";
    EXPECT_EQ(why(b.device, nonce, b.publisher.pub, l, 1001), Refused::RunOut);

    // Another publisher's signature; another device; the answer to another request.
    EXPECT_EQ(why(b.device, nonce, licence::newPublisher()->pub, l, 0), Refused::NotSigned);
    EXPECT_EQ(why(*licence::newDevice(), nonce, b.publisher.pub, l, 0), Refused::NotForUs);
    licence::Nonce later{};
    (void)licence::request(b.device, ids, later);
    EXPECT_EQ(why(b.device, later, b.publisher.pub, l, 0), Refused::NotForUs);
    // A device that only says it's the other (its public key, without the private one).
    licence::Device thief = *licence::newDevice();
    thief.pub = b.device.pub;
    EXPECT_EQ(why(thief, nonce, b.publisher.pub, l, 0), Refused::Damaged);

    // Any byte changed on the way: every one of them is under the signature.
    for (size_t i = 0; i < l.size(); ++i) {
        std::vector<uint8_t> changed = l;
        changed[i] ^= 0x01;
        const auto refused = why(b.device, nonce, b.publisher.pub, changed, 0);
        ASSERT_TRUE(refused) << "byte " << i << " changed, and it opens";
        EXPECT_TRUE(*refused == Refused::NotSigned || *refused == Refused::Malformed) << "byte " << i;
    }
    // (The time run on by whoever holds it: the signature is over that too.)
    std::vector<uint8_t> longer = l;
    longer[5 + 16 + 32 + 7] ^= 0x80;
    EXPECT_EQ(why(b.device, nonce, b.publisher.pub, longer, 5000), Refused::NotSigned);

    // Cut short, lengthened, empty, and not one at all.
    EXPECT_EQ(why(b.device, nonce, b.publisher.pub, std::vector<uint8_t>(l.begin(), l.end() - 1), 0), Refused::Malformed);
    std::vector<uint8_t> more = l;
    more.push_back(0);
    EXPECT_EQ(why(b.device, nonce, b.publisher.pub, more, 0), Refused::Malformed);
    EXPECT_EQ(why(b.device, nonce, b.publisher.pub, {}, 0), Refused::Malformed);
    EXPECT_EQ(why(b.device, nonce, b.publisher.pub, request, 0), Refused::Malformed);
}

TEST(MediaLicence, APublisherIssuesOnlyWhatItHas) {
    Both b;
    licence::Nonce nonce{};
    const licence::KeyId unknown = {9, 9, 9};
    const licence::KeyId mixed[] = {kFilm, unknown};
    EXPECT_TRUE(licence::issue(b.publisher, licence::request(b.device, mixed, nonce), shelf, 0).empty()) << "a licence without one of the keys asked for";
    // What isn't a request: cut, lengthened, none asked for, too many, not one at all.
    const licence::KeyId one[] = {kFilm};
    std::vector<uint8_t> request = licence::request(b.device, one, nonce);
    EXPECT_FALSE(licence::issue(b.publisher, request, shelf, 0).empty());
    EXPECT_TRUE(licence::issue(b.publisher, std::vector<uint8_t>(request.begin(), request.end() - 1), shelf, 0).empty());
    request.push_back(7);
    EXPECT_TRUE(licence::issue(b.publisher, request, shelf, 0).empty());
    EXPECT_TRUE(licence::issue(b.publisher, {}, shelf, 0).empty());
    EXPECT_TRUE(licence::request(b.device, {}, nonce).empty());
    EXPECT_TRUE(licence::request(b.device, std::vector<licence::KeyId>(33, kFilm), nonce).empty());
    // A device's "public key" chosen so that the shared secret is nothing: no licence.
    std::vector<uint8_t> zero = licence::request(b.device, one, nonce);
    std::fill(zero.begin() + 5, zero.begin() + 5 + 32, uint8_t{0});
    EXPECT_TRUE(licence::issue(b.publisher, zero, shelf, 0).empty());
    // For ever: 0.
    const std::vector<uint8_t> r = licence::request(b.device, one, nonce);
    const licence::Opened o = licence::open(b.device, nonce, b.publisher.pub, licence::issue(b.publisher, r, shelf, 0), ~uint64_t{0});
    EXPECT_FALSE(o.refused);
}

// The whole way: a protected clip says what it's locked with, a licence for that is asked
// for and issued, and with what's in it the clip plays.
TEST(MediaLicence, AProtectedClipPlaysByItsLicence) {
    Both b;
    const int fd = ::open(XKIT_TEST_DATA "/locked.mp4", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    std::vector<licence::KeyId> wanted;
    {
        fbx::xkit::VideoDecoder locked;
        EXPECT_FALSE(locked.open(fd, "locked.mp4"));
        wanted = locked.keysWanted();
    }
    ASSERT_EQ(wanted, (std::vector<licence::KeyId>{kFilm}));
    licence::Nonce nonce{};
    const licence::Opened o = licence::open(b.device, nonce, b.publisher.pub, licence::issue(b.publisher, licence::request(b.device, wanted, nonce), shelf, 0), 0);
    ASSERT_FALSE(o.refused);
    fbx::xkit::VideoDecoder d;
    std::vector<fbx::xkit::VideoDecoder::MediaKey> keys;
    for (const licence::Key& k : o.keys) keys.push_back({k.id, k.key});
    d.setKeys(std::move(keys));
    EXPECT_TRUE(d.open(fd, "locked.mp4"));
    ::close(fd);
    EXPECT_EQ(d.width(), 64u);
}
