"""Run the C suites from the repository root after a fresh profile build."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def unity(program, *args, cwd=None):
    binary = Path("bin") / program
    print("+", binary, *args, flush=True)
    result = subprocess.run([binary.resolve(), *args], cwd=cwd,
                            stdout=subprocess.PIPE, text=True)
    # Both template runners can return success without starting Unity.
    summary = re.search(r"^[1-9]\d* Tests 0 Failures 0 Ignored", result.stdout, re.M)
    if result.returncode or not summary or "skip " in result.stdout:
        print(result.stdout, end="")
        raise SystemExit(f"{program}: failed or incomplete run (exit {result.returncode})")
    print("  " + summary.group(), flush=True)


def templates(directory, fast):
    # Node size, optional layout/occupancy flags, height, first key, spacing.
    cases = [["112", "2", "0", "16"]]
    if not fast:
        cases.extend([
            ["512", "1", "0", "16"],
            ["128", "--node-keys", "root=1", "2", "0", "16"],
            ["512", "--norm", "3", "0", "16"],
            ["128", "4", "-11", "16"],
            ["92", "4", "0", "16"],  # One key per leaf.
        ])
    for case in cases:
        subprocess.run(["./bin/temp_gen", "--dir", directory, "--node-size", *case],
                       check=True)
    if len(list(directory.glob("*.bptr"))) != len(cases):
        raise SystemExit("Missing or conflicting tree templates")
    unity("search", directory)
    unity("node_split", directory)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=["test-fast", "test", "test-full"])
    profile = parser.parse_args().profile
    Path(".cache").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=".cache", prefix="profile-") as work:
        # These two runners write fixed filenames under bptr_files/.
        unity("cache", cwd=work)
        unity("fflush", cwd=work)
        templates(Path(work) / "templates", profile == "test-fast")

    # test-full runs all insert and rollback cases via the unit check targets.
    if profile == "test-fast":
        unity("insert", "--case", "growth")
    elif profile == "test":
        groups = subprocess.check_output(["./bin/insert", "--list"], text=True).splitlines()
        if "growth" not in groups:
            raise SystemExit("Missing insertion growth cases")
        for group in groups:
            if group not in {"fixtures", "cold"}:
                unity("insert", "--case", group)
        unity("node_split_rollback")


if __name__ == "__main__":
    main()
