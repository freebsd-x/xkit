#include "xkit/audio_stream.h"

#include "clocked_ring.h"
#include "shared/protocol/audio.h"

#include <system_error>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <span>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fbx::xkit {

// The ring's memory and the thread that writes it.
struct AudioStream::Shared {
    static constexpr size_t kBytes = sizeof(shared::AudioRingHeader) + 32768 * sizeof(int16_t);   // 0.37 s

    void* mem = MAP_FAILED;
    std::atomic<uint32_t> stream{0};       // the desktop's number for it, once it has answered
    std::atomic<bool> closed{false};
    std::mutex mutex;
    std::condition_variable changed;
    bool ending = false, paused = false;   // guarded by mutex
    std::thread thread;

    ~Shared() { if (mem != MAP_FAILED) munmap(mem, kBytes); }

    void run(const Fill& fill, uint64_t ahead) {
        ClockedRing ring(mem, kBytes);
        std::vector<int16_t> pcm;
        std::unique_lock lock(mutex);
        while (!ending) {
            if (paused) {
                ring.silenceAhead();
                changed.wait(lock, [this] { return ending || !paused; });
                continue;
            }
            lock.unlock();
            // As much as it takes to be `ahead` of what plays again.
            const uint64_t queued = ring.ahead();
            if (queued < ahead) {
                pcm.assign(static_cast<size_t>(ahead - queued) & ~size_t{1}, 0);
                // (Nothing to play: nothing's written, and what's next starts afresh.)
                if (!pcm.empty() && fill(pcm.data(), pcm.size() / 2)) (void)ring.write(pcm.data(), pcm.size(), 1, kLead);
            }
            lock.lock();
            changed.wait_for(lock, std::chrono::milliseconds(8), [this] { return ending || paused; });
        }
    }
    // Where a start goes, ahead of what plays: the desktop reads 1024 frames at a time.
    static constexpr uint64_t kLead = 2048 + 512;
};

AudioStream::AudioStream(XBusClient& xbus, Fill fill, int ahead_ms) : xbus_(xbus), shared_(std::make_shared<Shared>()) {
    xserver::UniqueFd fd{shm_open(SHM_ANON, O_RDWR | O_CREAT, 0600)};
    if (!fd.isValid() || ftruncate(fd.get(), static_cast<off_t>(Shared::kBytes)) < 0) return;   // silent
    shared_->mem = mmap(nullptr, Shared::kBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (shared_->mem == MAP_FAILED) return;

    shared::AudioStreamRequest req{};
    req.sample_rate_ = kRate;
    req.channels_    = 2;
    req.bit_depth_   = 16;
    req.buffer_size_ = static_cast<uint32_t>(Shared::kBytes);
    req.flags_       = shared::kAudioStreamClocked;
    XBusClient* bus = &xbus_;
    xbus_.Call("com.freebsdx.Audio", static_cast<uint32_t>(shared::AudioOpcode::OpenStream),
               std::span(reinterpret_cast<const uint8_t*>(&req), sizeof(req)),
               [s = shared_, bus](const shared::XBusMessage& r) {
                   uint32_t id = 0;
                   std::memcpy(&id, r.payload_, sizeof(id));
                   s->stream = id;
                   if (s->closed && (id = s->stream.exchange(0)) != 0)      // ended before the answer came
                       bus->Call("com.freebsdx.Audio", static_cast<uint32_t>(shared::AudioOpcode::CloseStream),
                                 std::span(reinterpret_cast<const uint8_t*>(&id), sizeof(id)), nullptr);
               },
               std::move(fd));
    const uint64_t ahead = static_cast<uint64_t>(std::clamp(ahead_ms, 60, 300)) * kRate / 1000 * 2;
    try {
        shared_->thread = std::thread([s = shared_.get(), fill = std::move(fill), ahead] { s->run(fill, ahead); });
    } catch (const std::system_error&) {}   // (no thread to be had: silent, rather than the app ended)
}

AudioStream::~AudioStream() {
    {
        const std::lock_guard lock(shared_->mutex);
        shared_->ending = true;
    }
    shared_->changed.notify_all();
    if (shared_->thread.joinable()) shared_->thread.join();
    shared_->closed = true;
    if (const uint32_t id = shared_->stream.exchange(0); id != 0)
        xbus_.Call("com.freebsdx.Audio", static_cast<uint32_t>(shared::AudioOpcode::CloseStream),
                   std::span(reinterpret_cast<const uint8_t*>(&id), sizeof(id)), nullptr);
}

void AudioStream::pause(bool on) noexcept {
    {
        const std::lock_guard lock(shared_->mutex);
        shared_->paused = on;
    }
    shared_->changed.notify_all();
}

}  // namespace fbx::xkit
