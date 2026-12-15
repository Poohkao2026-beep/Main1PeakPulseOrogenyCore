"""Tests for tools/codegen_check.py that need no cross compiler.

Run: python3 -m unittest discover -s tools -p 'test_*.py'
"""

import unittest

import codegen_check

X86 = """\
\t.globl\tpp_spsc_push
pp_spsc_push:
\tmovq\t128(%rdi), %rax
\tmovq\t%rax, 128(%rdi)  # release is a plain store on x86
.LBB0_1:
\tretq
.Lfunc_end0:
\t.size\tpp_spsc_push, .Lfunc_end0-pp_spsc_push
pp_mpmc_push:
\tlock\t\tcmpxchgq\t%rcx, (%rdi)
\txchgq\t%rax, 8(%rdi)
\tretq
\t.size\tpp_mpmc_push, 10
helper:
\tmfence
"""

ARM = """\
pp_spsc_pop:
\tldar\tx9, [x8]
\tstlr\tx12, [x10]
\tret
\t.size\tpp_spsc_pop, 12
pp_mpmc_pop:
\tldar\tx8, [x1]
\tbl\t__aarch64_cas8_relax
\tcasal\tx1, x2, [x3]
\tstlr\tx9, [x2]
\tdmb\tish
\tret
"""


class ParseTests(unittest.TestCase):
    def test_splits_functions_and_skips_directives_and_comments(self):
        bodies = codegen_check.functions(X86)
        self.assertEqual(set(bodies), {"pp_spsc_push", "pp_mpmc_push"})
        self.assertEqual(bodies["pp_spsc_push"][1], "movq\t%rax, 128(%rdi)")
        self.assertNotIn("mfence", " ".join(bodies["pp_mpmc_push"]))

    def test_local_labels_stay_inside_a_function(self):
        self.assertIn("retq", codegen_check.functions(X86)["pp_spsc_push"])


class RuleTests(unittest.TestCase):
    def test_x86_counts(self):
        bodies = codegen_check.functions(X86)
        self.assertEqual(codegen_check.count(bodies["pp_spsc_push"], codegen_check.X86_FENCE), 0)
        self.assertEqual(codegen_check.count(bodies["pp_mpmc_push"], codegen_check.X86_LOCKED), 1)
        self.assertEqual(codegen_check.count(bodies["pp_mpmc_push"], codegen_check.X86_FENCE), 1)

    def test_arm_counts(self):
        bodies = codegen_check.functions(ARM)
        pop = bodies["pp_mpmc_pop"]
        self.assertEqual(codegen_check.count(pop, codegen_check.ARM_ACQ_LOAD), 1)
        self.assertEqual(codegen_check.count(pop, codegen_check.ARM_REL_STORE), 1)
        self.assertEqual(codegen_check.count(pop, codegen_check.ARM_BARRIER), 1)
        self.assertEqual(codegen_check.count(pop, codegen_check.ARM_RELAXED_CAS), 1)
        self.assertEqual(codegen_check.count(pop, codegen_check.ARM_ORDERED_RMW), 1)

    def test_spsc_on_x86_allows_no_locked_instruction(self):
        rules = dict((d, n) for d, _, n in codegen_check.expectations("x86_64", "pp_spsc_pop"))
        self.assertEqual(rules["locked instructions"], 0)

    def test_mpmc_on_arm_requires_a_relaxed_cas(self):
        rules = dict((d, n) for d, _, n in codegen_check.expectations("aarch64", "pp_mpmc_push"))
        self.assertEqual(rules["relaxed compare-and-swaps"], 1)
        self.assertEqual(rules["dmb barriers"], 0)

    def test_calls_out_of_a_hot_path_are_counted(self):
        x86 = ["callq\tmalloc@PLT", "call\tpthread_mutex_lock", "jmp\tfree@PLT",
               "jmp\t.LBB0_3", "jne\t.LBB0_1"]
        self.assertEqual(codegen_check.count(x86, codegen_check.X86_CALL), 3)
        arm = ["bl\tmalloc", "b\tfree", "bl\t__aarch64_cas8_relax", "b\t.L3",
               "b.ne\t.L2", "bl\t__aarch64_ldadd8_acq_rel"]
        self.assertEqual(codegen_check.count(arm, codegen_check.ARM_CALL), 3)

    def test_every_hot_path_forbids_calls(self):
        for arch in ("x86_64", "aarch64"):
            for function in codegen_check.FUNCTIONS:
                rules = {pattern: expected for _, pattern, expected
                         in codegen_check.expectations(arch, function)}
                call = codegen_check.X86_CALL if arch == "x86_64" else codegen_check.ARM_CALL
                self.assertEqual(rules.get(call), 0, (arch, function))

    def test_self_test_mutants_match_the_header(self):
        for name, _, header_name, old, _ in codegen_check.SELF_TEST_MUTANTS:
            header = (codegen_check.ROOT / "include" / "peak_pulse" /
                      header_name).read_text(encoding="utf-8")
            with self.subTest(mutant=name):
                self.assertEqual(header.count(old), 1)

    def test_the_spin_hint_is_pause_or_yield_and_no_fence(self):
        x86 = dict((d, n) for d, _, n in codegen_check.expectations("x86_64", "pp_spin_pause"))
        arm = dict((d, n) for d, _, n in codegen_check.expectations("aarch64", "pp_spin_pause"))
        self.assertEqual((x86["pause hints"], x86["mfence or xchg"]), (1, 0))
        self.assertEqual((arm["yield hints"], arm["dmb barriers"]), (1, 0))
        self.assertEqual(codegen_check.count(["rep nop"], codegen_check.X86_PAUSE), 1)


if __name__ == "__main__":
    unittest.main()
