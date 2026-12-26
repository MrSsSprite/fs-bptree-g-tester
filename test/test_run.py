"""Exercise the profile verdict with plausible but incomplete Unity logs."""

from subprocess import CompletedProcess
import unittest

from adversaries.check import FAULTS, expected_verdict
from run import CASES, GROUPS, check_groups, validate


def report(names, workload=""):
    passes = "".join(f"runner.c:1:{name}:PASS\n" for name in names)
    return f"{passes}{workload}\n{len(names)} Tests 0 Failures 0 Ignored \nOK\n"


class ProfileChecks(unittest.TestCase):
    def test_control_must_run_the_target_cases(self):
        def clean(names):
            return CompletedProcess([], 0, report(names), "")

        self.assertTrue(expected_verdict("cache", clean(CASES["cache"])))
        self.assertFalse(expected_verdict("cache", clean([])))
        self.assertFalse(expected_verdict("cache", clean(["test_cache_init"])))

    def test_fault_must_trigger_the_intended_failure(self):
        mode, case, reason = FAULTS["cache"][0]
        line = f"test.c:1:{case}:FAIL: {reason}\n"
        summary = "1 Tests 1 Failures 0 Ignored\nFAIL\n"
        marker = f"injected {mode}\n"

        def detected(status, out, err):
            result = CompletedProcess([], status, out, err)
            return expected_verdict("cache", result, mode, case, reason)

        self.assertTrue(detected(1, line + summary, marker))
        for status, out, err in [
            (-11, line + summary, marker), (0, line + summary, marker),
            (1, line + summary, ""), (1, line + summary, marker * 2),
            (1, line.replace(reason, "unrelated failure") + summary, marker),
            (1, line.replace(case, "another_case") + summary, marker),
            (1, line * 2 + summary, marker), (1, line, marker),
        ]:
            with self.subTest(status=status, out=out, err=err):
                self.assertFalse(detected(status, out, err))

    def test_missing_duplicate_and_extra_results(self):
        cases = CASES["cache"]
        valid = report(cases)
        validate("cache", valid)
        for output in ("", report(cases[:1]), report(cases[:-1] + cases[:1]),
                       valid * 2, valid + "skip template", valid + "x:FAIL",
                       valid.replace("0 Ignored", "1 Ignored"), valid.replace("OK\n", "")):
            with self.subTest(output=output), self.assertRaises(ValueError):
                validate("cache", output)

    def test_missing_group_layout_or_workload(self):
        check_groups(list(GROUPS))
        for groups in (list(GROUPS - {"guarded"}), [*GROUPS, "growth"]):
            with self.assertRaises(ValueError):
                check_groups(groups)
        names = ["growth-normal", "growth-lite"]
        counts = ("insert: 10 cases, 2744 operations (1360 inserted, 1384 duplicates, "
                  "0 expected errors), 2764 live checks, 28 checkpoints")
        validate("insert", report(names, counts), groups=["growth"])
        for output in (report(names[:1], counts), report(names),
                       report(names, counts + "\n" + counts),
                       report(names, counts.replace("10 cases", "1 cases")),
                       report(names, counts.replace("2744", "0")),
                       report(names, counts.replace("1384", "1383")),
                       report(names, counts.replace("2764", "0")),
                       report(names, counts.replace("28 checkpoints", "0 checkpoints"))):
            with self.assertRaises(ValueError):
                validate("insert", output, groups=["growth"])

    def test_error_only_groups_do_not_need_successful_inserts(self):
        names = ["io-errors-normal", "io-errors-lite"]
        counts = ("insert: 4 cases, 4 operations (0 inserted, 0 duplicates, "
                  "4 expected errors), 0 live checks, 0 checkpoints")
        validate("insert", report(names, counts), groups=["io-errors"])
        wrong = counts.replace("4 expected", "0 expected").replace("0 inserted", "4 inserted")
        with self.assertRaises(ValueError):
            validate("insert", report(names, wrong), groups=["io-errors"])

    def test_skipped_or_repeated_fixture(self):
        fixtures = [("a.bptr", 12, 13), ("b.bptr", 8, 9)]
        search = ["test_search_empty"] + [
            "test_search_hits", "test_search_misses", "test_search_ownership",
            "test_search_cache_failures", "test_search_io_failures",
        ] * 2
        for program, names, workload in (
            ("search", search, "hits a.bptr: PASS (12 queries)\n"
             "misses a.bptr: PASS (26 queries)\nhits b.bptr: PASS (8 queries)\n"
             "misses b.bptr: PASS (18 queries)"),
            ("node_split", CASES["node_split"],
             "verified 13 splits for a.bptr\nverified 9 splits for b.bptr"),
        ):
            validate(program, report(names, workload), fixtures)
            for damaged in ("", workload.splitlines()[0],
                            workload.replace("b.bptr", "a.bptr"),
                            workload.replace("8 queries", "7 queries")
                            .replace("9 splits", "0 splits")):
                with self.subTest(program=program, damaged=damaged), self.assertRaises(ValueError):
                    validate(program, report(names, damaged), fixtures)


if __name__ == "__main__":
    unittest.main()
