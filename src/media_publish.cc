// The publisher's side of our own protected media (xkit/media_publish.h).
//
// The server speaks as little HTTP as will do: POST /licence with a Content-Length, the
// request as the body; the licence back as application/octet-stream. One caller at a time,
// none kept waiting longer than 5 seconds, nothing read past what a request can be.
//
// It needs no TLS to keep the keys: a licence opens on one device alone and is signed. TLS
// in front of it (a web server passing /licence on) keeps who asks for which film from
// those on the way.
//
// MIT License, (c) 2026 The FreeBSD-X Project.
#include "xkit/media_publish.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <ctime>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}

namespace fbx::xkit::licence {

namespace {

constexpr size_t kMostRequest = 5 + 32 + 16 + 1 + 32 * 16;
constexpr size_t kMostHead = 8192;

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// The file's lines that say something, with their numbers.
bool lines(const std::string& path, std::vector<std::pair<int, std::string>>& out, std::string& why) {
    std::ifstream in(path);
    if (!in) return why = path + ": can't be read", false;
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        const std::string_view t = trimmed(line);
        if (!t.empty() && t.front() != '#') out.emplace_back(n, std::string(t));
    }
    return true;
}

std::string at(const std::string& path, int line, const char* what) { return path + ", line " + std::to_string(line) + ": " + what; }

bool writeAll(int fd, const void* data, size_t size) {
    const auto* p = static_cast<const uint8_t*>(data);
    while (size > 0) {
        const ssize_t n = ::send(fd, p, size, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

void reply(int fd, int status, std::span<const uint8_t> body) {
    const char* word = status == 200 ? "OK" : status == 400 ? "Bad Request" : status == 403 ? "Forbidden" : status == 404 ? "Not Found" :
                       status == 405 ? "Method Not Allowed" : status == 408 ? "Request Timeout" : status == 411 ? "Length Required" : "Content Too Large";
    const std::string head = "HTTP/1.1 " + std::to_string(status) + " " + word + "\r\nContent-Type: application/octet-stream\r\nContent-Length: " +
                             std::to_string(body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    if (writeAll(fd, head.data(), head.size()) && !body.empty()) (void)writeAll(fd, body.data(), body.size());
}

// One caller: its request read (5 seconds for all of it), answered.
void one(int fd, const Rules& rules) {
    std::string got;
    size_t head_end = std::string::npos;
    size_t length = 0;
    int left = 5000;
    const auto more = [&]() -> bool {   // some more bytes, or false: gone, or too slow
        pollfd p{fd, POLLIN, 0};
        timespec a{}, b{};
        clock_gettime(CLOCK_MONOTONIC, &a);
        const int r = ::poll(&p, 1, left);
        clock_gettime(CLOCK_MONOTONIC, &b);
        left -= static_cast<int>((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000) + 1;
        if (r <= 0 || left <= 0) return false;
        char buffer[1024];
        const ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
        if (n <= 0) return false;
        got.append(buffer, static_cast<size_t>(n));
        return true;
    };
    while (head_end == std::string::npos) {
        if (!more()) return reply(fd, 408, {});
        head_end = got.find("\r\n\r\n");
        if (head_end == std::string::npos && got.size() > kMostHead) return reply(fd, 400, {});
    }
    const std::string_view head(got.data(), head_end);
    const size_t line_end = head.find("\r\n");
    const std::string_view first = head.substr(0, line_end);
    if (!first.ends_with(" HTTP/1.1") && !first.ends_with(" HTTP/1.0")) return reply(fd, 400, {});
    if (!first.starts_with("POST ")) return reply(fd, 405, {});
    if (first.substr(5, first.size() - 5 - 9) != "/licence") return reply(fd, 404, {});
    bool has_length = false;
    for (size_t i = line_end; i != std::string_view::npos && i < head.size();) {
        i += 2;
        const size_t end = head.find("\r\n", i);
        const std::string_view line = head.substr(i, end == std::string_view::npos ? end : end - i);
        i = end;
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        std::string name(line.substr(0, colon));
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const std::string_view value = trimmed(line.substr(colon + 1));
        if (name == "transfer-encoding") return reply(fd, 411, {});
        if (name != "content-length") continue;
        if (has_length || value.empty() || value.size() > 6 || !std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; })) return reply(fd, 400, {});
        has_length = true;
        length = static_cast<size_t>(std::stoul(std::string(value)));
    }
    if (!has_length) return reply(fd, 411, {});
    if (length > kMostRequest) return reply(fd, 413, {});
    const size_t body_at = head_end + 4;
    while (got.size() < body_at + length)
        if (!more()) return reply(fd, 408, {});
    if (got.size() != body_at + length) return reply(fd, 400, {});
    int status = 400;
    const std::vector<uint8_t> licence =
        answer(rules, {reinterpret_cast<const uint8_t*>(got.data()) + body_at, length}, static_cast<uint64_t>(::time(nullptr)), status);
    reply(fd, status, licence);
}

struct Av {
    AVFormatContext* in = nullptr;
    AVFormatContext* out = nullptr;
    AVPacket* packet = nullptr;
    AVDictionary* options = nullptr;
    ~Av() {
        av_packet_free(&packet);
        av_dict_free(&options);
        if (out && out->pb) avio_closep(&out->pb);
        avformat_free_context(out);
        avformat_close_input(&in);
    }
};

std::string avWhy(const char* what, int code) {
    char text[128] = "";
    av_strerror(code, text, sizeof(text));
    return std::string(what) + ": " + text;
}

}  // namespace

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

std::optional<ContentKey> Shelf::find(const KeyId& id) const noexcept {
    for (const Key& k : keys)
        if (k.id == id) return k.key;
    return std::nullopt;
}

bool loadShelf(const std::string& path, Shelf& shelf, std::string& why) {
    std::vector<std::pair<int, std::string>> all;
    if (!lines(path, all, why)) return false;
    for (const auto& [n, line] : all) {
        Key k;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || !unhex(std::string_view(line).substr(0, eq), k.id) || !unhex(std::string_view(line).substr(eq + 1), k.key))
            return why = at(path, n, "not <key ID>=<key>, 32 hex digits each"), false;
        if (shelf.find(k.id)) return why = at(path, n, "a key ID that's there already"), false;
        shelf.keys.push_back(k);
    }
    return true;
}

bool addToShelf(const std::string& path, const Key& key, std::string& why) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return why = path + ": " + std::strerror(errno), false;
    std::string line = hex(key.id) + "=" + hex(key.key) + "\n";
    const ssize_t n = ::write(fd, line.data(), line.size());
    const bool kept = n == static_cast<ssize_t>(line.size()) && ::fsync(fd) == 0;
    if (!kept) why = path + ": " + std::strerror(errno);
    ::close(fd);
    OPENSSL_cleanse(line.data(), line.size());
    return kept;
}

bool loadPublisher(const std::string& path, Publisher& publisher, std::string& why) {
    std::vector<std::pair<int, std::string>> all;
    if (!lines(path, all, why)) return false;
    bool secret = false, pub = false;
    for (const auto& [n, line] : all) {
        const std::string_view l = line;
        if (l.starts_with("secret=") && !secret) secret = unhex(l.substr(7), publisher.secret);
        else if (l.starts_with("public=") && !pub) pub = unhex(l.substr(7), publisher.pub);
        else return why = at(path, n, "not secret=<64 hex digits> or public=<64 hex digits>, once each"), false;
    }
    if (!secret || !pub) return why = path + ": it wants a secret= and a public= line, 64 hex digits each", false;
    return true;
}

bool writeNewPublisher(const std::string& path, Publisher& publisher, std::string& why) {
    const auto made = newPublisher();
    if (!made) return why = "a new pair of keys couldn't be made", false;
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return why = path + ": " + std::strerror(errno), false;
    std::string text = "# A publisher of protected media. The secret signs its licences: keep it.\nsecret=" + hex(made->secret) + "\npublic=" + hex(made->pub) + "\n";
    const bool kept = ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && ::fsync(fd) == 0;
    if (!kept) why = path + ": " + std::strerror(errno);
    ::close(fd);
    OPENSSL_cleanse(text.data(), text.size());
    if (kept) publisher = *made;
    return kept;
}

bool loadDevices(const std::string& path, std::vector<std::array<uint8_t, 32>>& devices, std::string& why) {
    std::vector<std::pair<int, std::string>> all;
    if (!lines(path, all, why)) return false;
    for (const auto& [n, line] : all) {
        std::array<uint8_t, 32> d{};
        if (!unhex(std::string_view(line).substr(0, line.find_first_of(" \t")), d)) return why = at(path, n, "not a device's public key, 64 hex digits"), false;
        devices.push_back(d);
    }
    return true;
}

bool lockFile(const std::string& in, const std::string& out, const Key& key, std::string& why) {
    try {
        Av av;
        int r = avformat_open_input(&av.in, in.c_str(), nullptr, nullptr);
        if (r < 0) return why = avWhy(in.c_str(), r), false;
        if ((r = avformat_find_stream_info(av.in, nullptr)) < 0) return why = avWhy(in.c_str(), r), false;
        if (std::string_view(av.in->iformat->name).find("mp4") == std::string_view::npos) return why = in + ": not an MP4", false;
        // Never over a file that's there, and never a half-made one left.
        const int made = ::open(out.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (made < 0) return why = out + ": " + std::strerror(errno), false;
        ::close(made);
        const auto failed = [&](std::string text) {
            ::unlink(out.c_str());
            why = std::move(text);
            return false;
        };
        if ((r = avformat_alloc_output_context2(&av.out, nullptr, "mp4", out.c_str())) < 0) return failed(avWhy(out.c_str(), r));
        std::vector<int> to(av.in->nb_streams, -1);
        int kept = 0;
        for (unsigned i = 0; i < av.in->nb_streams; ++i) {
            const AVCodecParameters* par = av.in->streams[i]->codecpar;
            if (par->codec_type != AVMEDIA_TYPE_VIDEO && par->codec_type != AVMEDIA_TYPE_AUDIO) continue;   // (a subtitle track would go out unlocked)
            AVStream* s = avformat_new_stream(av.out, nullptr);
            if (!s || avcodec_parameters_copy(s->codecpar, par) < 0) return failed("out of memory");
            s->time_base = av.in->streams[i]->time_base;
            to[i] = kept++;
        }
        if (kept == 0) return failed(in + ": no pictures or sound in it");
        std::string k = hex(key.key);
        av_dict_set(&av.options, "encryption_scheme", "cenc-aes-ctr", 0);
        av_dict_set(&av.options, "encryption_key", k.c_str(), 0);
        av_dict_set(&av.options, "encryption_kid", hex(key.id).c_str(), 0);
        OPENSSL_cleanse(k.data(), k.size());
        if ((r = avio_open(&av.out->pb, out.c_str(), AVIO_FLAG_WRITE)) < 0) return failed(avWhy(out.c_str(), r));
        r = avformat_write_header(av.out, &av.options);
        if (r < 0) return failed(avWhy("it can't be locked", r));
        // An option the writer didn't take: it would have written the film unlocked.
        if (av_dict_count(av.options) != 0) return failed("this FFmpeg's MP4 writer doesn't lock (cenc-aes-ctr)");
        av.packet = av_packet_alloc();
        if (!av.packet) return failed("out of memory");
        while ((r = av_read_frame(av.in, av.packet)) >= 0) {
            const int from = av.packet->stream_index;
            if (to[static_cast<size_t>(from)] < 0) {
                av_packet_unref(av.packet);
                continue;
            }
            av.packet->stream_index = to[static_cast<size_t>(from)];
            av_packet_rescale_ts(av.packet, av.in->streams[from]->time_base, av.out->streams[av.packet->stream_index]->time_base);
            av.packet->pos = -1;
            r = av_interleaved_write_frame(av.out, av.packet);
            if (r < 0) return failed(avWhy(out.c_str(), r));
        }
        if (r != AVERROR_EOF) return failed(avWhy(in.c_str(), r));
        if ((r = av_write_trailer(av.out)) < 0) return failed(avWhy(out.c_str(), r));
        if ((r = avio_closep(&av.out->pb)) < 0) return failed(avWhy(out.c_str(), r));
        return true;
    } catch (...) {
        return why = "out of memory", false;
    }
}

std::vector<uint8_t> answer(const Rules& rules, std::span<const uint8_t> request, uint64_t now, int& status) noexcept {
    try {
        const auto a = asked(request);
        if (!a) return status = 400, std::vector<uint8_t>{};
        if (std::find(rules.devices.begin(), rules.devices.end(), a->device) == rules.devices.end()) return status = 403, std::vector<uint8_t>{};
        for (const KeyId& id : a->ids)
            if (!rules.shelf.find(id)) return status = 404, std::vector<uint8_t>{};
        std::vector<uint8_t> l = issue(rules.publisher, request, [&rules](const KeyId& id) { return rules.shelf.find(id); }, rules.seconds == 0 ? 0 : now + rules.seconds);
        status = l.empty() ? 400 : 200;   // (400: a device's key no licence can be made for)
        return l;
    } catch (...) {
        status = 400;
        return {};
    }
}

int listenOn(const std::string& address, uint16_t& port, std::string& why) noexcept {
    try {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        if (::inet_pton(AF_INET, address.c_str(), &a.sin_addr) != 1) return why = address + ": not an IPv4 address", -1;
        const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) return why = std::strerror(errno), -1;
        const int on = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        socklen_t size = sizeof(a);
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || ::listen(fd, 16) != 0 || ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &size) != 0) {
            why = address + ", port " + std::to_string(port) + ": " + std::strerror(errno);
            ::close(fd);
            return -1;
        }
        port = ntohs(a.sin_port);
        return fd;
    } catch (...) {
        return -1;
    }
}

void serve(int listener, const Rules& rules, const std::atomic<bool>& stop) noexcept {
    while (!stop.load()) {
        pollfd p{listener, POLLIN, 0};
        if (::poll(&p, 1, 200) <= 0) continue;
        const int fd = ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) continue;
        try {
            one(fd, rules);
        } catch (...) {}
        ::shutdown(fd, SHUT_WR);
        ::close(fd);
    }
}

}  // namespace fbx::xkit::licence
