import unittest
from pathlib import Path

import mutate_atomics as m

ROOT = Path(__file__).resolve().parent.parent

SAMPLE = """\
// std::memory_order_acquire in a comment is not a site
#if defined(PEAK_PULSE_MUTATE_WEAKEN_ORDER)
inline constexpr auto order = std::memory_order_relaxed;
#else
inline constexpr auto order = std::memory_order_release;
#endif
x.load(std::memory_order_acquire);  // std::memory_order_seq_cst here is a comment
y.compare_exchange_weak(a, b, std::memory_order_acq_rel, std::memory_order_relaxed);
z.store(1, std::memory_order_relaxed);
"""


class FindSites(unittest.TestCase):
    def test_finds_strong_orders_outside_comments(self):
        sites = m.find_sites("h.hpp", SAMPLE)
        self.assertEqual([(s.line, s.order) for s in sites],
                         [(5, "release"), (7, "acquire"), (8, "acq_rel")])

    def test_skips_the_built_in_mutant_branch(self):
        text = "#if defined(PEAK_PULSE_SPSC_MUTATE_X)\na(std::memory_order_release);\n#endif\n"
        self.assertEqual(m.find_sites("h.hpp", text), [])

    def test_every_queue_header_has_sites(self):
        for header in m.HEADERS:
            self.assertTrue(m.find_sites(header, (ROOT / header).read_text()), header)


class Mutate(unittest.TestCase):
    def test_replaces_exactly_one_order(self):
        site = m.find_sites("h.hpp", SAMPLE)[1]
        out = m.mutate(SAMPLE, site)
        self.assertIn("x.load(std::memory_order_relaxed);", out)
        self.assertEqual(out.count("memory_order_release"), 1)
        self.assertEqual(len(out.splitlines()), len(SAMPLE.splitlines()))

    def test_refuses_a_stale_site(self):
        site = m.find_sites("h.hpp", SAMPLE)[1]
        with self.assertRaises(ValueError):
            m.mutate(SAMPLE.replace("x.load(", "xx.load("), site)


if __name__ == "__main__":
    unittest.main()
