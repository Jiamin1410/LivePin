#ifndef LIVEPIN_GIF_FRAME_RING_H_
#define LIVEPIN_GIF_FRAME_RING_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace livepin {

// Lock-free single-producer / single-consumer ring of pre-allocated fixed-size frame slots.
// Producer: BeginWrite() -> fill -> CommitWrite(). Consumer: BeginRead() -> use -> EndRead().
// No heap allocation after Initialize(); a full ring makes BeginWrite() return nullptr.
class SpscFrameRing {
public:
    struct Slot {
        std::vector<uint8_t> pixels;
        uint32_t timestamp_ms = 0;
    };

    SpscFrameRing() = default;
    SpscFrameRing(const SpscFrameRing&) = delete;
    SpscFrameRing& operator=(const SpscFrameRing&) = delete;

    bool Initialize(size_t slot_count, size_t slot_bytes) {
        if (slot_count < 2 || slot_bytes == 0) {
            return false;
        }
        slots_.clear();
        slots_.resize(slot_count);
        for (Slot& s : slots_) {
            s.pixels.assign(slot_bytes, 0);
        }
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        return true;
    }

    size_t Capacity() const noexcept { return slots_.empty() ? 0 : slots_.size() - 1; }

    size_t Size() const noexcept {
        const size_t h = head_.load(std::memory_order_acquire);
        const size_t t = tail_.load(std::memory_order_acquire);
        return (h + slots_.size() - t) % (slots_.empty() ? 1 : slots_.size());
    }

    // Producer side
    Slot* BeginWrite() noexcept {
        if (slots_.empty()) {
            return nullptr;
        }
        const size_t h = head_.load(std::memory_order_relaxed);
        const size_t next = (h + 1) % slots_.size();
        if (next == tail_.load(std::memory_order_acquire)) {
            return nullptr;  // full
        }
        return &slots_[h];
    }

    void CommitWrite() noexcept {
        const size_t h = head_.load(std::memory_order_relaxed);
        head_.store((h + 1) % slots_.size(), std::memory_order_release);
    }

    // Consumer side
    const Slot* BeginRead() const noexcept {
        if (slots_.empty()) {
            return nullptr;
        }
        const size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) {
            return nullptr;  // empty
        }
        return &slots_[t];
    }

    void EndRead() noexcept {
        const size_t t = tail_.load(std::memory_order_relaxed);
        tail_.store((t + 1) % slots_.size(), std::memory_order_release);
    }

private:
    std::vector<Slot> slots_;
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};
};

}  // namespace livepin

#endif  // LIVEPIN_GIF_FRAME_RING_H_
