// Fixed-size log-linear latency histogram in the style of HdrHistogram.
// Values below 2^kSubBits are exact; above, each power of two is split into
// 2^kSubBits buckets, so a reported percentile is an upper bound at most
// 1/128 (0.8%) above the true value. record() never allocates, so the
// histogram can sit on a hot path that the allocation guard watches.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace peak_pulse::bench {

class LatencyHistogram {
 public:
  static constexpr unsigned kSubBits = 7;
  static constexpr std::uint64_t kSub = std::uint64_t{1} << kSubBits;
  static constexpr unsigned kMaxBits = 44;  // about 4.9 hours in nanoseconds
  static constexpr std::size_t kBuckets = (kMaxBits - kSubBits + 1) * kSub;

  void record(std::uint64_t value) noexcept {
    ++counts_[index(value)];
    ++total_;
    if (value > max_) max_ = value;
  }

  void merge(const LatencyHistogram& other) noexcept {
    for (std::size_t i = 0; i < kBuckets; ++i) counts_[i] += other.counts_[i];
    total_ += other.total_;
    if (other.max_ > max_) max_ = other.max_;
  }

  [[nodiscard]] std::uint64_t count() const noexcept { return total_; }
  [[nodiscard]] std::uint64_t max() const noexcept { return max_; }

  // Smallest bucket upper bound at or above the requested quantile, capped
  // at the observed maximum.
  [[nodiscard]] std::uint64_t percentile(double quantile) const noexcept {
    if (total_ == 0) return 0;
    auto rank = static_cast<std::uint64_t>(quantile * static_cast<double>(total_));
    if (rank >= total_) rank = total_ - 1;
    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < kBuckets; ++i) {
      seen += counts_[i];
      if (seen > rank) {
        const std::uint64_t upper = upper_bound(i);
        return upper < max_ ? upper : max_;
      }
    }
    return max_;
  }

  [[nodiscard]] static std::size_t index(std::uint64_t value) noexcept {
    if (value < kSub) return static_cast<std::size_t>(value);
    const unsigned width = static_cast<unsigned>(std::bit_width(value));
    if (width > kMaxBits) return kBuckets - 1;
    const unsigned shift = width - kSubBits - 1;
    const std::uint64_t sub = (value >> shift) - kSub;  // 0 .. kSub-1
    return static_cast<std::size_t>((shift + 1) * kSub + sub);
  }

  [[nodiscard]] static std::uint64_t upper_bound(std::size_t index) noexcept {
    if (index < kSub) return index;
    const std::size_t shift = index / kSub - 1;
    const std::uint64_t sub = index % kSub;
    return ((kSub + sub + 1) << shift) - 1;
  }

 private:
  std::array<std::uint64_t, kBuckets> counts_{};
  std::uint64_t total_ = 0;
  std::uint64_t max_ = 0;
};

}  // namespace peak_pulse::bench
