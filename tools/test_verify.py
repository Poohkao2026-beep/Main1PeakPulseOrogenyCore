"""Tests for tools/verify.py. Run: python3 -m unittest discover -s tools -p 'test_*.py'"""

import contextlib
import io
import json
import unittest
from unittest import mock
from pathlib import Path

import verify

RACE_LOG = (
    "WARNING: ThreadSanitizer: data race (pid=1)\n"
    "The following tests FAILED:\n"
    f"\t  2 - {verify.MUTATION_SENTINEL_TEST} (Failed)\n"
)


class JudgeTests(unittest.TestCase):
    def test_passing_suite_passes(self):
        self.assertEqual(verify.judge("pass", True, True, 0, "")[0], "passed")

    def test_failing_suite_fails(self):
        status, reason = verify.judge("pass", True, True, 8, "")
        self.assertEqual(status, "failed")
        self.assertIn("8", reason)

    def test_build_failure_is_never_a_kill(self):
        self.assertEqual(verify.judge("killed", True, False, None, RACE_LOG)[0], "failed")
        self.assertEqual(verify.judge("killed", False, False, None, RACE_LOG)[0], "failed")

    def test_surviving_mutant_fails(self):
        status, reason = verify.judge("killed", True, True, 0, "")
        self.assertEqual(status, "failed")
        self.assertIn("survived", reason)

    def test_kill_without_a_race_is_rejected(self):
        log = ("The following tests FAILED:\n"
               f"\t  2 - {verify.MUTATION_SENTINEL_TEST} (SEGFAULT)\n")
        self.assertEqual(verify.judge("killed", True, True, 8, log)[0], "failed")

    def test_kill_must_include_the_sentinel_test(self):
        log = ("WARNING: ThreadSanitizer: data race\nThe following tests FAILED:\n"
               "\t 10 - Stress (Failed)\n")
        self.assertEqual(verify.judge("killed", True, True, 8, log)[0], "failed")

    def test_real_kill_passes(self):
        self.assertEqual(verify.judge("killed", True, True, 8, RACE_LOG)[0], "passed")

    def test_sentinel_listed_as_passed_is_not_a_kill(self):
        # ctest names every test; a passing sentinel must not count.
        log = ("WARNING: ThreadSanitizer: data race\n"
               f"1/9 Test #2: {verify.MUTATION_SENTINEL_TEST} ...   Passed    0.01 sec\n"
               "The following tests FAILED:\n"
               "\t 10 - Stress (Failed)\n")
        status, reason = verify.judge("killed", True, True, 8, log)
        self.assertEqual(status, "failed")
        self.assertIn("did not fail", reason)

    def test_each_check_names_its_own_sentinel(self):
        log = ("WARNING: ThreadSanitizer: data race\nThe following tests FAILED:\n"
               f"\t  2 - {verify.SPSC_SENTINEL_TEST} (Failed)\n")
        self.assertEqual(verify.judge("killed", True, True, 8, log)[0], "failed")
        self.assertEqual(verify.judge("killed", True, True, 8, log,
                                      sentinel=verify.SPSC_SENTINEL_TEST)[0], "passed")

    def test_aborted_sentinel_counts_as_failed(self):
        # Apple's TSan runtime aborts the process instead of exiting non-zero.
        log = ("WARNING: ThreadSanitizer: data race\n"
               "2/2 Test #2: peak_pulse_spsc_contract ...Subprocess aborted***Exception:\n"
               "The following tests FAILED:\n"
               "\t  2 - peak_pulse_spsc_contract (Subprocess aborted)\n"
               "Errors while running CTest\n")
        self.assertEqual(verify.judge("killed", True, True, 8, log,
                                      sentinel=verify.SPSC_SENTINEL_TEST)[0], "passed")

    def test_spsc_checks_build_the_contract_project(self):
        by_name = {c.name: c for c in verify.CHECKS}
        for name in ("spsc-tsan", "spsc-mutation"):
            argv = verify.plan(by_name[name], Path("/tmp/out"), None, 2)[0]
            self.assertEqual(argv[argv.index("-S") + 1],
                             str(verify.ROOT / "tests" / "progress_contract"))
        self.assertEqual(by_name["spsc-mutation"].sentinel, verify.SPSC_SENTINEL_TEST)

    def test_every_check_configures_from_a_fresh_cache(self):
        # A stale cache from another compiler drops the sanitizer flags.
        for check in verify.CHECKS:
            argv = verify.plan(check, Path("/tmp/out"), "clang++", 2)[0]
            self.assertEqual(argv[:2], ["cmake", "--fresh"], check.name)
            self.assertIn("-DCMAKE_CXX_COMPILER=clang++", argv)

    def test_unknown_expectation_raises(self):
        with self.assertRaises(ValueError):
            verify.judge("maybe", True, True, 0, "")


class SanitizerEnvTests(unittest.TestCase):
    def test_linux_uses_the_shared_options(self):
        self.assertEqual(verify.sanitizer_env("Linux"), verify.SANITIZER_ENV)

    def test_macos_checks_accesses_inside_interceptors(self):
        tsan = verify.sanitizer_env("Darwin")["TSAN_OPTIONS"]
        self.assertTrue(tsan.startswith(verify.SANITIZER_ENV["TSAN_OPTIONS"]))
        self.assertIn("ignore_interceptors_accesses=0", tsan)

    def test_shared_options_are_not_modified(self):
        verify.sanitizer_env("Darwin")
        self.assertNotIn("ignore_interceptors", verify.SANITIZER_ENV["TSAN_OPTIONS"])


class DoctorTests(unittest.TestCase):
    def test_unreadable_proc_file_is_not_a_crash(self):
        with mock.patch.object(verify.Path, "read_text", side_effect=PermissionError("root only")):
            result = verify.doctor(None)
        self.assertIn("tools", result)


class CliTests(unittest.TestCase):
    def run_cli(self, *argv):
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            code = verify.main(list(argv))
        return code, buf.getvalue()

    def test_list_names_every_check_with_its_limits(self):
        code, out = self.run_cli("list", "--json")
        self.assertEqual(code, 0)
        rows = json.loads(out)
        self.assertEqual([r["name"] for r in rows], list(verify.CHECK_NAMES))
        for row in rows:
            self.assertTrue(row["proves"] and row["does_not_prove"])

    def test_dry_run_runs_nothing_and_shows_mutation_flag(self):
        out_dir = Path("/nonexistent/verify-dry-run")
        code, out = self.run_cli("run", "mutation", "--dry-run", "--json", "--out", str(out_dir))
        self.assertEqual(code, 0)
        steps = json.loads(out)["mutation"]
        self.assertIn("-DPEAK_PULSE_MUTATE_WEAKEN_ORDER=ON", steps[0])
        self.assertIn("-DPEAK_PULSE_ENABLE_TSAN=ON", steps[0])
        self.assertTrue(steps[-1].startswith("ctest"))
        self.assertFalse(out_dir.exists())

    def test_unknown_check_explains_the_choices(self):
        with self.assertRaises(SystemExit) as caught:
            self.run_cli("run", "tsna")
        message = str(caught.exception)
        for name in verify.CHECK_NAMES:
            self.assertIn(name, message)

    def test_run_without_checks_asks_for_one(self):
        with self.assertRaises(SystemExit) as caught:
            self.run_cli("run")
        self.assertIn("--all", str(caught.exception))



class InjectionTests(unittest.TestCase):
    def test_preload_variables_are_found(self):
        self.assertEqual(verify.injected({"LD_PRELOAD": "/tmp/fake.so", "PATH": "/bin"}),
                         ["LD_PRELOAD"])
        self.assertEqual(verify.injected({"DYLD_INSERT_LIBRARIES": "x", "LD_AUDIT": "y"}),
                         ["LD_AUDIT", "DYLD_INSERT_LIBRARIES"])
        self.assertEqual(verify.injected({"LD_PRELOAD": ""}), [])

    def test_run_refuses_with_a_preload_set(self):
        with mock.patch.dict(verify.os.environ, {"LD_PRELOAD": "/tmp/fake.so"}), \
                mock.patch.object(verify, "run_check") as run_check, \
                contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(verify.main(["run", "release"]), 2)
        run_check.assert_not_called()
        self.assertIn("LD_PRELOAD", err.getvalue())

if __name__ == "__main__":
    unittest.main()
