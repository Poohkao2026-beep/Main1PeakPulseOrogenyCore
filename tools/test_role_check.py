"""Tests for tools/role_check.py. Run: python3 -m unittest discover -s tools -p 'test_*.py'"""

import contextlib
import io
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import role_check

TRAILER = "\n\nCo-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"


def commit(subject, files, body=""):
    return role_check.Commit("0" * 40, subject, subject + body, files)


class ViolationTests(unittest.TestCase):
    def test_builder_may_not_touch_the_checks(self):
        found = role_check.violations(commit("Builder: faster push",
                                             ["include/peak_pulse/x.hpp", "tests/a.cpp"]))
        self.assertEqual(len(found), 1)
        self.assertIn("tests/a.cpp", found[0])

    def test_verifier_may_not_touch_the_queue(self):
        found = role_check.violations(commit("Verifier: tighter gate",
                                             ["tools/gate.py", "include/peak_pulse/x.hpp"]))
        self.assertEqual(len(found), 1)
        self.assertIn("queue code", found[0])

    def test_each_role_inside_its_own_paths_passes(self):
        self.assertEqual(role_check.violations(commit("Builder: x", ["include/a.hpp", "docs/a.md"])), [])
        self.assertEqual(role_check.violations(commit("Verifier: x", ["tests/a.cpp", "docs/a.md"])), [])

    def test_agent_commits_may_not_touch_reserved_paths(self):
        found = role_check.violations(commit("Fix typo", ["include/peak_pulse/a.hpp"], TRAILER))
        self.assertEqual(len(found), 1)
        self.assertIn("reserved", found[0])

    def test_the_owner_may_change_reserved_paths(self):
        self.assertEqual(role_check.violations(commit("Faster push", ["include/peak_pulse/a.hpp"])), [])

    def test_unlabelled_commits_have_no_role(self):
        self.assertIsNone(commit("Builders: x", []).role)
        self.assertEqual(role_check.violations(commit("Tidy", ["tests/a.cpp"])), [])


class GitTests(unittest.TestCase):
    def test_reads_a_real_range(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            def git(*args):
                subprocess.run(["git", *args], cwd=repo, check=True, capture_output=True)
            git("init", "-q")
            git("config", "user.email", "t@example.invalid")
            git("config", "user.name", "t")
            (repo / "README").write_text("x")
            git("add", "-A")
            git("commit", "-q", "-m", "base")
            (repo / "tests").mkdir()
            (repo / "tests" / "a.cpp").write_text("x")
            git("add", "-A")
            git("commit", "-q", "-m", "Builder: sneak a test edit" + TRAILER)
            found = role_check.commits("HEAD~1", "HEAD", cwd=repo)
            self.assertEqual([c.files for c in found], [["tests/a.cpp"]])
            self.assertTrue(found[0].by_agent)
            self.assertEqual(found[0].role, "Builder")
            with mock.patch.object(role_check, "ROOT", repo), \
                    contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(role_check.main(["--base", "HEAD~1", "--head", "HEAD"]), 1)
            self.assertIn("ROLES BROKEN", out.getvalue())
            self.assertIn("tests/a.cpp", out.getvalue())


if __name__ == "__main__":
    unittest.main()
