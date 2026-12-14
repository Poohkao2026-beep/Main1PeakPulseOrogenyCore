#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>

namespace peak_pulse {

// Distance that keeps the producer's and the consumer's hot data off one
// cache line. Apple M-series cores report 128-byte lines
// (`sysctl hw.cachelinesize`), so 64 would let the two indices share a line
// there. Other targets keep the 64 bytes the published x86-64 results used.
// PEAK_PULSE_SPSC_CACHE_LINE_SIZE overrides it, so a benchmark can compare
// layouts on one machine.
#if defined(PEAK_PULSE_SPSC_CACHE_LINE_SIZE)
inline constexpr std::size_t spsc_cache_line_size = PEAK_PULSE_SPSC_CACHE_LINE_SIZE;
#elif defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
inline constexpr std::size_t spsc_cache_line_size = 128;
#else
inline constexpr std::size_t spsc_cache_line_size = 64;
#endif
static_assert(spsc_cache_line_size >= alignof(std::atomic<std::size_t>) &&
                  (spsc_cache_line_size & (spsc_cache_line_size - 1)) == 0,
              "spsc_cache_line_size must be a power of two that fits an index");

template <class T>
concept SpscPayload = std::is_object_v<T> && !std::is_array_v<T> &&
                      !std::is_const_v<T> && !std::is_volatile_v<T> &&
                      std::is_trivially_copyable_v<T> &&
                      std::is_trivially_copy_constructible_v<T> &&
                      std::is_trivially_copy_assignable_v<T>;

template <SpscPayload T, std::size_t Capacity>
  requires (Capacity > 0 && Capacity < std::numeric_limits<std::size_t>::max())
class SpscRingBuffer {
  static_assert(std::atomic<std::size_t>::is_always_lock_free,
                "SpscRingBuffer requires always-lock-free size_t atomics");
  static constexpr auto slot_count = Capacity + 1;

 public:
  static constexpr auto capacity = Capacity;
  static constexpr std::size_t cache_line_size = spsc_cache_line_size;
  static constexpr bool is_always_lock_free = true;

  SpscRingBuffer() noexcept = default;
  SpscRingBuffer(const SpscRingBuffer&) = delete;
  SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

  // Exactly one producer may call try_push.
  [[nodiscard]] bool try_push(const T& value) noexcept {
    const auto write = write_.load(std::memory_order_relaxed);
    const auto next = advance(write);
    if (next == read_.load(std::memory_order_acquire)) return false;
    slots_[write].emplace(value);
    write_.store(next, publish_order);
    return true;
  }

  // Exactly one consumer may call try_pop. Failure leaves value unchanged.
  [[nodiscard]] bool try_pop(T& value) noexcept {
    const auto read = read_.load(std::memory_order_relaxed);
    if (read == write_.load(std::memory_order_acquire)) return false;
    value = static_cast<const T&>(*slots_[read]);
    read_.store(advance(read), std::memory_order_release);
    return true;
  }

 private:
  static constexpr std::size_t advance(std::size_t pos) noexcept {
    return ++pos == slot_count ? 0 : pos;
  }

#if defined(PEAK_PULSE_SPSC_MUTATE_WEAKEN_ORDER)
  // Mutant for the SPSC ThreadSanitizer check: publishes the write index
  // without release, so the consumer may read a slot before its payload.
  static constexpr auto publish_order = std::memory_order_relaxed;
#else
  static constexpr auto publish_order = std::memory_order_release;
#endif

  // Written only by the producer.
  alignas(cache_line_size) std::atomic<std::size_t> write_{0};
  // Written only by the consumer.
  alignas(cache_line_size) std::atomic<std::size_t> read_{0};
  // Not padded onto its own line: on the x86-64 test host that layout ran
  // about a fifth slower in spsc_pair, so it waits for a measured reason.
  std::array<std::optional<T>, slot_count> slots_{};
};

}  // namespace peak_pulse
