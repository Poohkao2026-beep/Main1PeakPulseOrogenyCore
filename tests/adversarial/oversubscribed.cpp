// Oversubscribed stress test: more runnable threads than CPUs, so the
// scheduler preempts producers and consumers at arbitrary points, including
// between an MPMC producer's slot claim and its publish.
//
//   oversubscribed --mode mpmc --threads-per-cpu 2 --ops 100000000
//
// mpmc: P producers and P consumers, 2P = threads-per-cpu x CPUs. Every item
//       must arrive exactly once (a shared bitmap), and each consumer must see
//       each producer's items in increasing order (per-producer FIFO).
// spsc: one producer and one consumer, plus enough busy threads to fill the
//       same oversubscription. Every item must arrive in order.
//
// A watchdog fails the run if no item is consumed for --stall-sec seconds,
// which is how a deadlock or a lost wake-up would show. Exit 0 means every
// check passed; the last line is a JSON summary.
#include <peak_pulse/ring_buffer.hpp>
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Item {
  std::uint32_t producer;
  std::uint32_t pad;
  std::uint64_t seq;
};

struct Options {
  std::string mode = "both";
  unsigned threads_per_cpu = 2;
  std::uint64_t ops = 2'000'000;
  double stall_seconds = 30.0;
};

std::atomic<std::uint64_t> progress{0};
std::atomic<bool> finished{false};
std::atomic<bool> failed{false};

void fail(const char* what) {
  if (!failed.exchange(true)) std::fprintf(stderr, "oversubscribed: FAIL: %s\n", what);
}

// Returns false if no item was consumed for stall_seconds before `finished`.
bool watch(double stall_seconds) {
  using clock = std::chrono::steady_clock;
  auto last_change = clock::now();
  std::uint64_t last = progress.load();
  while (!finished.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto now_value = progress.load();
    if (now_value != last) {
      last = now_value;
      last_change = clock::now();
    } else if (std::chrono::duration<double>(clock::now() - last_change).count() >
               stall_seconds) {
      return false;
    }
  }
  return true;
}

struct Outcome {
  const char* mode;
  unsigned threads;
  unsigned cpus;
  std::uint64_t ops;
  double seconds;
  bool ok;
};

Outcome run_mpmc(const Options& o, unsigned cpus) {
  const unsigned total = std::max(2u, cpus * o.threads_per_cpu);
  const unsigned producers = total / 2, consumers = total - producers;
  const std::uint64_t per_producer = o.ops / producers;
  const std::uint64_t ops = per_producer * producers;
  static peak_pulse::MpmcRingBuffer<Item, 1024> queue;
  const std::size_t words = (ops + 63) / 64;
  auto seen = std::make_unique<std::atomic<std::uint64_t>[]>(words);
  for (std::size_t i = 0; i < words; ++i) seen[i].store(0, std::memory_order_relaxed);
  std::atomic<std::uint64_t> consumed{0};
  progress.store(0);
  finished.store(false);

  const auto start = std::chrono::steady_clock::now();
  std::vector<std::thread> threads;
  for (unsigned p = 0; p < producers; ++p) {
    threads.emplace_back([&, p] {
      for (std::uint64_t s = 0; s < per_producer; ++s) {
        while (!queue.try_push(Item{p, 0, s})) {
          if (failed.load(std::memory_order_relaxed)) return;
          std::this_thread::yield();
        }
      }
    });
  }
  for (unsigned c = 0; c < consumers; ++c) {
    threads.emplace_back([&] {
      std::vector<std::int64_t> last(producers, -1);
      std::uint64_t batch = 0;
      while (consumed.load(std::memory_order_relaxed) < ops) {
        auto item = queue.try_pop();
        if (!item) {
          if (failed.load(std::memory_order_relaxed)) return;
          std::this_thread::yield();
          continue;
        }
        consumed.fetch_add(1, std::memory_order_relaxed);
        if (item->producer >= producers || item->seq >= per_producer) {
          fail("item out of range");
          return;
        }
        if (static_cast<std::int64_t>(item->seq) <= last[item->producer]) {
          fail("a consumer saw one producer's items out of order");
          return;
        }
        last[item->producer] = static_cast<std::int64_t>(item->seq);
        const std::uint64_t index = item->producer * per_producer + item->seq;
        const std::uint64_t bit = std::uint64_t{1} << (index % 64);
        if (seen[index / 64].fetch_or(bit, std::memory_order_relaxed) & bit) {
          fail("an item was delivered twice");
          return;
        }
        if (++batch == 1024) {
          progress.fetch_add(batch, std::memory_order_relaxed);
          batch = 0;
        }
      }
      progress.fetch_add(batch, std::memory_order_relaxed);
    });
  }
  std::thread watchdog([&] {
    if (!watch(o.stall_seconds)) fail("no progress: deadlock or livelock");
  });
  for (auto& t : threads) t.join();
  finished.store(true);
  watchdog.join();
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  if (!failed.load()) {
    for (std::uint64_t i = 0; i < ops; ++i) {
      if (!(seen[i / 64].load(std::memory_order_relaxed) & (std::uint64_t{1} << (i % 64)))) {
        fail("an item was never delivered");
        break;
      }
    }
  }
  return {"mpmc", total, cpus, ops, seconds, !failed.load()};
}

Outcome run_spsc(const Options& o, unsigned cpus) {
  const unsigned total = std::max(2u, cpus * o.threads_per_cpu);
  static peak_pulse::SpscRingBuffer<Item, 1024> queue;
  progress.store(0);
  finished.store(false);
  std::atomic<bool> stop_neighbours{false};
  const auto start = std::chrono::steady_clock::now();
  std::vector<std::thread> neighbours;
  for (unsigned i = 2; i < total; ++i) {
    neighbours.emplace_back([&] {
      peak_pulse::SpinBackoff spin;
      while (!stop_neighbours.load(std::memory_order_relaxed)) spin.pause();
    });
  }
  std::thread producer([&] {
    for (std::uint64_t s = 0; s < o.ops; ++s) {
      while (!queue.try_push(Item{0, 0, s})) {
        if (failed.load(std::memory_order_relaxed)) return;
        std::this_thread::yield();
      }
    }
  });
  std::thread consumer([&] {
    Item out{};
    std::uint64_t batch = 0;
    for (std::uint64_t s = 0; s < o.ops; ++s) {
      while (!queue.try_pop(out)) {
        if (failed.load(std::memory_order_relaxed)) return;
        std::this_thread::yield();
      }
      if (out.seq != s) {
        fail("SPSC delivered an item out of order or lost one");
        return;
      }
      if (++batch == 1024) {
        progress.fetch_add(batch, std::memory_order_relaxed);
        batch = 0;
      }
    }
  });
  std::thread watchdog([&] {
    if (!watch(o.stall_seconds)) fail("no progress: deadlock or livelock");
  });
  producer.join();
  consumer.join();
  finished.store(true);
  watchdog.join();
  stop_neighbours.store(true);
  for (auto& t : neighbours) t.join();
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  Item extra{};
  if (!failed.load() && queue.try_pop(extra)) fail("SPSC delivered more items than were pushed");
  return {"spsc", total, cpus, o.ops, seconds, !failed.load()};
}

bool parse(int argc, char** argv, Options& o) {
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string key = argv[i];
    const char* value = argv[i + 1];
    if (key == "--mode") o.mode = value;
    else if (key == "--threads-per-cpu") o.threads_per_cpu = static_cast<unsigned>(std::strtoul(value, nullptr, 10));
    else if (key == "--ops") o.ops = std::strtoull(value, nullptr, 10);
    else if (key == "--stall-sec") o.stall_seconds = std::strtod(value, nullptr);
    else return false;
  }
  if (argc % 2 == 0) return false;
  return (o.mode == "mpmc" || o.mode == "spsc" || o.mode == "both") && o.threads_per_cpu > 0 &&
         o.ops > 0 && o.stall_seconds > 0;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (!parse(argc, argv, o)) {
    std::fputs("usage: oversubscribed [--mode mpmc|spsc|both] [--threads-per-cpu K] "
               "[--ops N] [--stall-sec S]\n", stderr);
    return 2;
  }
  const unsigned cpus = std::max(1u, std::thread::hardware_concurrency());
  std::vector<Outcome> outcomes;
  if (o.mode != "spsc") outcomes.push_back(run_mpmc(o, cpus));
  if (o.mode != "mpmc" && !failed.load()) outcomes.push_back(run_spsc(o, cpus));
  bool ok = !failed.load();
  std::printf("{\"ok\":%s,\"runs\":[", ok ? "true" : "false");
  for (std::size_t i = 0; i < outcomes.size(); ++i) {
    const auto& r = outcomes[i];
    std::printf("%s{\"mode\":\"%s\",\"threads\":%u,\"cpus\":%u,\"ops\":%llu,\"seconds\":%.3f,"
                "\"ok\":%s}", i ? "," : "", r.mode, r.threads, r.cpus,
                static_cast<unsigned long long>(r.ops), r.seconds, r.ok ? "true" : "false");
  }
  std::printf("]}\n");
  return ok ? 0 : 1;
}
