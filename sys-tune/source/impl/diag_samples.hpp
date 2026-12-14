#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tune::diag {

enum class Metric : uint8_t { Decode, Dsp, Transition, Open, Seek, Flush, Append, Wait, GetReleased, Count, Empty };

struct PscTraceEntry {
    uint32_t dt_ms, state, flags, drain_us, op, op_age_us, timeout_op, timeout_op_age_us;
};

class PscTrace {
public:
    static constexpr size_t Capacity = 8;
    using Entries = std::array<PscTraceEntry, Capacity>;

    // PSC is the single writer. Publish the entire record before advancing
    // the sequence; the logger discards any snapshot that overlapped a write.
    void Push(const PscTraceEntry& entry) {
        const auto written = sequence_.load() / 2;
        sequence_.store(written * 2 + 1);
        const auto words = std::bit_cast<Words>(entry);
        auto& slot = slots_[written % Capacity];
        for (size_t i = 0; i < words.size(); ++i)
            slot[i].store(words[i]);
        sequence_.store(written * 2 + 2);
    }

    size_t Read(Entries& out) const {
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            const auto sequence = sequence_.load();
            if (sequence & 1)
                continue;
            const auto written = sequence / 2;
            const auto count = std::min<uint64_t>(written, Capacity);
            for (size_t i = 0; i < count; ++i) {
                const auto& slot = slots_[(written - count + i) % Capacity];
                Words words;
                for (size_t j = 0; j < words.size(); ++j)
                    words[j] = slot[j].load();
                out[i] = std::bit_cast<PscTraceEntry>(words);
            }
            if (sequence == sequence_.load())
                return count;
        }
        return 0;
    }

private:
    using Words = std::array<uint64_t, 4>;
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    std::array<std::array<std::atomic<uint64_t>, Words{}.size()>, Capacity> slots_{};
    std::atomic<uint64_t> sequence_{};
};
static_assert(sizeof(PscTrace) == 264);

struct Sample {
    uint32_t ticks;
    Metric metric;
    bool flag;
};

class SampleQueue {
public:
    static constexpr size_t Capacity = 256;
    static_assert(std::atomic<uint32_t>::is_always_lock_free);

    // The audio thread is the sole producer and the logger is the consumer.
    void Push(Sample sample) {
        const uint32_t write = m_write.load(std::memory_order_relaxed);
        if (write - m_read.load(std::memory_order_acquire) == Capacity) {
            m_lost[sample.flag].fetch_add(1, std::memory_order_relaxed);
            return;
        }
        m_samples[write % Capacity] = sample;
        m_write.store(write + 1, std::memory_order_release);
    }

    bool Pop(Sample& sample) {
        const uint32_t read = m_read.load(std::memory_order_relaxed);
        if (read == m_write.load(std::memory_order_acquire)) {
            return false;
        }
        sample = m_samples[read % Capacity];
        m_read.store(read + 1, std::memory_order_release);
        return true;
    }

    uint32_t Lost(bool flag) const { return m_lost[flag].load(std::memory_order_relaxed); }

private:
    std::array<Sample, Capacity> m_samples{};
    std::atomic<uint32_t> m_write{}, m_read{}, m_lost[2]{};
};

// Four sub-buckets per power of two. Percentiles report the upper bucket
// edge, capped at the observed maximum. Count and maximum are exact.
struct Histogram {
    uint64_t count{};
    uint32_t max{};

    void Add(uint32_t ticks) {
        unsigned bucket = 0;
        if (ticks) {
            const unsigned exponent = std::bit_width(ticks) - 1;
            const uint64_t base = uint64_t{1} << exponent;
            bucket = 1 + exponent * 4 + ((ticks - base) * 4 >> exponent);
        }
        ++buckets[bucket];
        ++count;
        max = std::max(max, ticks);
    }

    uint32_t Percentile(unsigned percent) const {
        const uint64_t rank = (count * percent + 99) / 100;
        uint64_t cumulative = buckets[0];
        if (rank <= cumulative) {
            return 0;
        }
        for (size_t i = 1; i < buckets.size(); ++i) {
            cumulative += buckets[i];
            if (cumulative >= rank) {
                const uint64_t base = uint64_t{1} << ((i - 1) / 4);
                const uint64_t upper = base + (base * ((i - 1) % 4 + 1) + 3) / 4 - 1;
                return std::min(max, static_cast<uint32_t>(upper));
            }
        }
        return max;
    }

private:
    std::array<uint32_t, 1 + 32 * 4> buckets{};
};

inline constexpr size_t AudioStackBytes = 24 * 1024;
inline constexpr unsigned char StackMark = 0xA5;

inline void InitializeStackWatermark(void* base) {
    std::memset(base, StackMark, AudioStackBytes);
}

inline size_t ReadStackWatermark(const void* base) {
    const auto* bytes = static_cast<const unsigned char*>(base);
    size_t untouched = 0;
    while (untouched < AudioStackBytes && bytes[untouched] == StackMark) {
        ++untouched;
    }
    return AudioStackBytes - untouched;
}

}
