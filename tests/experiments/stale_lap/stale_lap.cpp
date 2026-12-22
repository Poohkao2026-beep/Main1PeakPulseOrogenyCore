// Independent harness for the "one lap old" finding. It does not modify the
// queue: it includes PeakPulse's SPSC header unchanged and, for the mutant,
// builds with -DPEAK_PULSE_SPSC_MUTATE_WEAKEN_ORDER (the header's own switch
// that turns the producer's release store into a relaxed one).
//
// SpscRingBuffer<Msg, 16> has 17 slots (capacity + 1). Each message carries
// its sequence number in four words, so a reader can tell:
//   correct      seq == expected
//   lap_old      all four words agree and seq == expected - 17*k (k >= 1)
//   unwritten    all four words are zero (slot never written)
//   mixed        the four words disagree (parts of two different messages);
//                mixed_new_old counts those whose every word belongs either to
//                the expected message or to the one 17 positions earlier, and
//                mask<bits> says which words were new (bit i = word i)
//   other        anything else
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <thread>

namespace {
struct Msg {
  std::uint64_t w[4];
};
constexpr std::uint64_t kMix = 0x9E3779B97F4A7C15ull;
Msg make(std::uint64_t s) { return Msg{{s, s * kMix, ~s, s ^ 0x5555555555555555ull}}; }
bool consistent(const Msg& m, std::uint64_t& s) {
  s = m.w[0];
  return m.w[1] == s * kMix && m.w[2] == ~s && m.w[3] == (s ^ 0x5555555555555555ull);
}
using Queue = peak_pulse::SpscRingBuffer<Msg, 16>;
constexpr std::uint64_t kSlots = 17;
}  // namespace

int main(int argc, char** argv) {
  const std::uint64_t n = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 20'000'000ull;
  static Queue q;  // static: zero-initialised storage, as in a fresh program
  std::thread producer([&] {
    for (std::uint64_t s = 1; s <= n; ++s) {
      const Msg m = make(s);
      while (!q.try_push(m)) {}
    }
  });
  std::uint64_t correct = 0, lap_old = 0, unwritten = 0, mixed = 0, other = 0;
  std::map<std::uint64_t, std::uint64_t> laps;  // k -> count, for lap_old
  std::uint64_t mixed_new_old = 0;
  std::map<unsigned, std::uint64_t> masks;  // which words were new, for mixed_new_old
  std::array<std::uint64_t, 4> first_examples{};  // expected seq of first few wrong
  std::array<std::uint64_t, 4> first_got{};
  int nex = 0;
  for (std::uint64_t e = 1; e <= n; ++e) {
    Msg m;
    while (!q.try_pop(m)) {}
    std::uint64_t s;
    const bool ok = consistent(m, s);
    if (ok && s == e) { ++correct; continue; }
    if (m.w[0] == 0 && m.w[1] == 0 && m.w[2] == 0 && m.w[3] == 0) ++unwritten;
    else if (ok && s < e && (e - s) % kSlots == 0) { ++lap_old; ++laps[(e - s) / kSlots]; }
    else if (!ok) {
      ++mixed;
      const Msg cur = make(e);
      const Msg old = e > kSlots ? make(e - kSlots) : Msg{{0, 0, 0, 0}};
      unsigned mask = 0;
      bool split = true;
      for (int i = 0; i < 4; ++i) {
        if (m.w[i] == cur.w[i]) mask |= 1u << i;
        else if (m.w[i] != old.w[i]) split = false;
      }
      if (split) { ++mixed_new_old; ++masks[mask]; }
    }
    else ++other;
    if (nex < 4) { first_examples[nex] = e; first_got[nex] = m.w[0]; ++nex; }
  }
  producer.join();
  std::printf("messages=%llu correct=%llu wrong=%llu lap_old=%llu unwritten=%llu mixed=%llu other=%llu",
              (unsigned long long)n, (unsigned long long)correct,
              (unsigned long long)(n - correct), (unsigned long long)lap_old,
              (unsigned long long)unwritten, (unsigned long long)mixed, (unsigned long long)other);
  for (auto [k, c] : laps) std::printf(" laps%llu=%llu", (unsigned long long)k, (unsigned long long)c);
  std::printf(" mixed_new_old=%llu", (unsigned long long)mixed_new_old);
  for (auto [k, c] : masks) std::printf(" mask%u%u%u%u=%llu", k & 1, (k >> 1) & 1, (k >> 2) & 1, (k >> 3) & 1, (unsigned long long)c);
  for (int i = 0; i < nex; ++i)
    std::printf(" ex%d=expected:%llu,got:%llu", i, (unsigned long long)first_examples[i],
                (unsigned long long)first_got[i]);
  std::printf("\n");
  return 0;
}
