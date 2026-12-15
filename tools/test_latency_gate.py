"""Tests for tools/latency_gate.py. Run: python3 -m unittest discover -s tools -p 'test_*.py'"""

import unittest

import latency_gate as gate


class MannWhitneyTests(unittest.TestCase):
    def test_identical_samples_are_not_different(self):
        self.assertEqual(gate.verdict([5.0] * 10, [5.0] * 10), "no significant difference")

    def test_separated_samples_are_significant(self):
        a = [100.0 + i for i in range(10)]
        b = [50.0 + i for i in range(10)]
        # scipy.stats.mannwhitneyu(a, b, method="asymptotic") gives 1.8267e-4.
        self.assertAlmostEqual(gate.mann_whitney_p(a, b), 1.8267e-4, places=7)
        self.assertEqual(gate.verdict(a, b), "improved")
        self.assertEqual(gate.verdict(b, a), "regressed")

    def test_known_value(self):
        # scipy.stats.mannwhitneyu([1,2,3,4,5],[3,4,5,6,7], use_continuity=True,
        # method="asymptotic") gives p = 0.113846.
        self.assertAlmostEqual(gate.mann_whitney_p([1, 2, 3, 4, 5], [3, 4, 5, 6, 7]), 0.113846, places=5)

    def test_overlapping_noise_is_not_a_win(self):
        a = [10, 30, 20, 50, 40, 15, 35, 25, 45, 5]
        b = [12, 28, 22, 48, 38, 18, 33, 27, 43, 8]
        self.assertEqual(gate.verdict(a, b), "no significant difference")


class ThroughputTests(unittest.TestCase):
    def test_a_latency_of_ten_milliseconds_is_not_a_rate(self):
        self.assertEqual(gate.fmt_ns(10.8e6), "10.80 ms")
        self.assertEqual(gate.fmt_rate(66.5e6), "66.5 M/s")

    def test_higher_throughput_is_an_improvement(self):
        a = [40e6 + i * 1e5 for i in range(10)]
        b = [60e6 + i * 1e5 for i in range(10)]
        self.assertEqual(gate.verdict(a, b, higher_is_better=True), "improved")
        self.assertEqual(gate.verdict(b, a, higher_is_better=True), "regressed")


class BootstrapTests(unittest.TestCase):
    def test_interval_contains_the_true_shift(self):
        a = [float(x) for x in range(100, 130)]
        b = [x - 10 for x in a]
        low, high = gate.bootstrap_median_diff(a, b)
        self.assertLessEqual(low, -10)
        self.assertGreaterEqual(high, -10)

    def test_interval_is_reproducible(self):
        a, b = [1.0, 5.0, 3.0, 8.0, 2.0], [2.0, 4.0, 6.0, 3.0, 9.0]
        self.assertEqual(gate.bootstrap_median_diff(a, b), gate.bootstrap_median_diff(a, b))


class BuildTests(unittest.TestCase):
    RELEASE = {"optimized": True, "ndebug": True, "sanitizers": "", "compiler": "13.3.0"}

    def test_release_build_is_fit(self):
        self.assertIsNone(gate.build_problem({"build": self.RELEASE}))

    def test_debug_and_sanitized_builds_are_refused(self):
        debug = dict(self.RELEASE, optimized=False, ndebug=False)
        self.assertEqual(gate.build_problem({"build": debug}),
                         "not optimised, built without NDEBUG")
        tsan = dict(self.RELEASE, sanitizers="thread")
        self.assertIn("sanitizer thread", gate.build_problem({"build": tsan}))

    def test_a_run_without_a_build_block_is_refused(self):
        self.assertIn("rebuild", gate.build_problem({}))
        self.assertIn("rebuild", gate.build_problem({"build": "Release"}))


class ParseTests(unittest.TestCase):
    def test_side(self):
        self.assertEqual(gate.parse_side("main=./x --cpus 2,3"), ("main", ["./x", "--cpus", "2,3"]))

    def test_side_needs_a_label(self):
        with self.assertRaises(Exception):
            gate.parse_side("./x")


if __name__ == "__main__":
    unittest.main()
