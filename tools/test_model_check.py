"""Tests for tools/model_check.py that need no GenMC.

Run: python3 -m unittest discover -s tools -p 'test_*.py'
"""

import unittest
from pathlib import Path

import model_check

HEADER = (model_check.ROOT / "include" / model_check.HEADER).read_text(encoding="utf-8")


class HeaderDriftTests(unittest.TestCase):
    """If the header changes, the mutants must be updated, not silently skipped."""

    def test_compat_edit_matches_the_header_once(self):
        model_check.apply_edits(HEADER, model_check.COMPAT_EDITS)

    def test_every_mutant_matches_the_header_once(self):
        for mutant in model_check.MUTANTS:
            with self.subTest(mutant=mutant.name):
                edited = model_check.apply_edits(HEADER, ((mutant.old, mutant.new),))
                self.assertNotEqual(edited, HEADER)
                self.assertIn("memory_order_relaxed", mutant.new)

    def test_mutants_cover_every_acquire_and_release(self):
        orders = HEADER.count("memory_order_acquire") + HEADER.count("memory_order_release")
        # publish_order holds the producer's release, spelled once in the #else branch.
        self.assertEqual(len(model_check.MUTANTS), orders)

    def test_a_missing_pattern_fails_loudly(self):
        with self.assertRaises(ValueError):
            model_check.apply_edits(HEADER, (("no such text", ""),))


class OutputTests(unittest.TestCase):
    def test_clean_run_is_verified(self):
        out = "No errors were detected.\nNumber of complete executions explored: 27\n"
        self.assertEqual(model_check.outcome(out), "verified")
        self.assertEqual(model_check.executions(out), 27)

    def test_race_is_a_violation(self):
        out = "Error detected: Non-atomic race!\nError: Non-atomic race!\n"
        self.assertEqual(model_check.outcome(out), "violation")
        self.assertEqual(model_check.first_error(out), "Error: Non-atomic race!")

    def test_a_run_with_every_execution_blocked_proves_nothing(self):
        out = ("No errors were detected.\nNumber of complete executions explored: 0\n"
               "Number of blocked executions seen: 1\n")
        self.assertEqual(model_check.outcome(out), "vacuous")

    def test_compile_failure_is_neither(self):
        self.assertEqual(model_check.outcome("fatal error: 'x.hpp' file not found"), "error")
        self.assertIsNone(model_check.executions(""))


if __name__ == "__main__":
    unittest.main()
