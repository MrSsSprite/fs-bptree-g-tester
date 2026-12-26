"""Run the C suites from the repository root after a fresh profile build."""

import argparse
from collections import Counter
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


# Keep the required registrations independent of the runners' own lists.
CASES = {
    "cache": ["test_cache_init", "test_cache_node_lifecycle",
              "test_cache_data_persistence", "test_cache_capacity_boundaries"],
    "fflush": ["test_bptr_create", "test_bptr_flush_node_and_header"],
    "node_split": ["test_temp", "test_full_split"],
    "node_split_rollback": [
        "test_leaf_parent_split_error", "test_child_update_cache_full",
        "test_full_root_cascade", "test_four_level_cascade",
        "test_reclaim_and_reuse", "test_evicted_child_io_error",
        "test_full_parent_io_error", "test_root_child_io_error",
        "test_parent_load_error", "test_invalid_split",
    ],
}
GROUPS = {
    "empty", "permutations", "growth", "layouts", "batches", "instances",
    "comparators", "binary", "equivalence", "ownership", "guarded",
    "fixtures", "cold", "cache", "cache-errors", "io-errors",
}

# Canonical name, records, completed split samples, generator arguments.
# All intervals are 16, giving two misses per gap and four exterior misses.
TEMPLATES = [
    ("2-0-16.bptr", 12, 13, "112 2 0 16"),
    ("1-0-16.bptr", 28, 29, "512 1 0 16"),
    ("2-0-16--keys-root=1.bptr", 8, 9, "128 --node-keys root=1 2 0 16"),
    ("3-0-16.bptr", 21952, 77, "512 --norm 3 0 16"),
    ("4--11-16.bptr", 864, 77, "128 4 -11 16"),
    ("4-0-16.bptr", 27, 24, "92 4 0 16"),
]


def check_groups(groups):
    missing = GROUPS.difference(groups)
    if missing or len(set(groups)) != len(groups):
        raise ValueError(f"missing or repeated insertion groups (missing {sorted(missing)})")


def check_insert_totals(program, output, groups, registrations):
    lines = [line for line in output.splitlines() if line.startswith("insert: ")]
    pattern = (r"insert: (\d+) cases, (\d+) operations \((\d+) inserted, "
               r"(\d+) duplicates, (\d+) expected errors\), "
               r"(\d+) live checks, (\d+) checkpoints")
    match = re.fullmatch(pattern, lines[0]) if len(lines) == 1 else None
    if not match:
        raise ValueError("missing, incomplete or repeated insertion totals")

    cases, ops, inserted, duplicates, errors, live, saved = map(int, match.groups())
    if cases < registrations or ops < registrations or ops != inserted + duplicates + errors:
        raise ValueError("inconsistent insertion totals")
    probes = {"cache-errors", "io-errors"}
    if program == "node_split_rollback" or set(groups) & probes:
        if not errors:
            raise ValueError("no expected errors exercised")
    if program == "node_split_rollback" or set(groups) - probes:
        if not (inserted and live and saved):
            raise ValueError("missing successful insertion, live check or checkpoint")


def validate(program, output, fixtures=(), groups=()):
    """Require the expected work even if the process exited successfully."""
    if program == "search":
        phases = ["hits", "misses", "ownership", "cache_failures", "io_failures"]
        names = ["test_search_empty"] + [
            f"test_search_{phase}" for phase in phases
        ] * len(fixtures)
    elif program == "insert":
        names = [f"{g}-{layout}" for g in groups for layout in ("normal", "lite")]
    else:
        names = CASES[program]

    summary = f"{len(names)} Tests 0 Failures 0 Ignored"
    summaries = re.findall(r"^\d+ Tests .*", output, re.M)
    passed = re.findall(r"^.+:\d+:([^:\n]+):PASS$", output, re.M)
    if (not names or [s.strip() for s in summaries] != [summary]
            or output.splitlines().count("OK") != 1
            or "skip " in output or ":FAIL" in output
            or Counter(passed) != Counter(names)):
        raise ValueError(f"expected {summary} with all registered cases")

    if program in ("search", "node_split"):
        expected = []
        for path, records, splits in fixtures:
            if program == "search":
                expected.extend([f"hits {path}: PASS ({records} queries)",
                                 f"misses {path}: PASS ({2 * records + 2} queries)"])
            else:
                expected.append(f"verified {splits} splits for {path}")
        actual = [line.strip() for line in output.splitlines()
                  if line.strip().startswith(("hits ", "misses ", "verified "))]
        if not expected or Counter(actual) != Counter(expected):
            raise ValueError(f"incorrect template workloads, expected {expected}")
    if program in ("insert", "node_split_rollback"):
        check_insert_totals(program, output, groups, len(names))
    return summary


def unity(program, *args, cwd=None, fixtures=(), groups=()):
    binary = Path("bin") / program
    print("+", binary, *args, flush=True)
    result = subprocess.run([binary.resolve(), *args], cwd=cwd,
                            stdout=subprocess.PIPE, text=True)
    try:
        if result.returncode:
            raise ValueError(f"exit {result.returncode}")
        summary = validate(program, result.stdout, fixtures, groups)
    except ValueError as error:
        print(result.stdout, end="")
        raise SystemExit(f"{program}: failed or incomplete run ({error})") from error
    print("  " + summary, flush=True)


def templates(work, fast):
    cases = TEMPLATES[:1] if fast else TEMPLATES
    directory = work / "templates"
    for _, _, _, args in cases:
        subprocess.run(["./bin/temp_gen", "--dir", directory, "--node-size",
                        *args.split()], check=True)
    fixtures = [(Path("templates") / name, records, splits)
                for name, records, splits, _ in cases]
    if set(directory.glob("*.bptr")) != {work / path for path, _, _ in fixtures}:
        raise SystemExit("Missing or conflicting tree templates")
    for program in ("search", "node_split"):
        unity(program, "templates", cwd=work, fixtures=fixtures)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=["test-fast", "test", "test-full"])
    profile = parser.parse_args().profile
    Path(".cache").mkdir(exist_ok=True)
    work = Path(tempfile.mkdtemp(dir=".cache", prefix="profile-"))
    try:
        # Isolate fixed instance names, including stale files from manual runs.
        (work / "bin").symlink_to(Path("bin").resolve(), target_is_directory=True)
        unity("cache", cwd=work)
        unity("fflush", cwd=work)
        templates(work, profile == "test-fast")
    except BaseException:
        print(f"Retained profile work directory {work}", flush=True)
        raise
    shutil.rmtree(work)

    if profile == "test-fast":
        unity("insert", "--case", "growth", groups=["growth"])
        return
    groups = subprocess.check_output(["./bin/insert", "--list"], text=True).splitlines()
    try:
        check_groups(groups)
    except ValueError as error:
        raise SystemExit(str(error)) from error
    if profile == "test-full":
        unity("insert", groups=groups)
    else:
        for group in groups:
            if group not in {"fixtures", "cold"}:
                unity("insert", "--case", group, groups=[group])
    unity("node_split_rollback")


if __name__ == "__main__":
    main()
