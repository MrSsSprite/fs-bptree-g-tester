"""Link test-only call substitutions against the ordinary, unchanged objects."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BIN = ROOT / "bin"
OBJ = ROOT / "obj"

# Per runner, redirect only these calls from test translation units.
CALLS = {
    "cache": ["bptr_node_flush", "bptr_node_fetch", "bptr_init"],
    "fflush": ["bptr_init", "bptr_unload"],
    "search": ["bptr_find_node", "bptr_unload"],
    "node_split": ["bptr_node_split"],
    "node_split_rollback": ["bptr_node_split"],
}
# Each fault must trip the intended assertion. A crash or an unrelated
# failure (including bad fixture setup) cannot stand in for detection.
FAULTS = {
    "cache": [
        ("bad-capacity", "test_cache_init", "leaf node_md bounds"),
        ("false-flush", "test_cache_data_persistence", "explicit flush"),
        ("wrong-index-error", "test_cache_capacity_boundaries", "zero index"),
        ("leaked-hit", "test_cache_capacity_boundaries", "released slot"),
    ],
    "fflush": [
        ("header-count", "test_bptr_flush_node_and_header", "disk record count"),
        ("leaf-value", "test_bptr_flush_node_and_header", "disk leaf values"),
        ("wide-pointer", "test_bptr_flush_node_and_header", "disk branch children"),
    ],
    "search": [
        ("wrong-value", "test_search_hits", "expected key/value"),
        ("miss-boundary", "test_search_misses", "expected leaf"),
        ("query-write", "test_search_misses", "search changed query"),
        ("miss-leak", "test_search_ownership", "pin leaf/node"),
        ("wrong-read-error", "test_search_io_failures", "expected error"),
        ("close-stale-error", "test_search_empty", "bptr_unload failed"),
    ],
    "node_split": [
        ("caller-value", "test_full_split", "split modified input value"),
        ("sibling", "test_full_split", "while the leaf links to"),
        ("occupancy", "test_full_split", "left split occupancy"),
        ("live-value", "test_full_split", "live split value"),
        ("broken-link", "test_full_split", "lost leaf successor"),
        ("wrong-height", "test_full_split", "wrong height"),
    ],
    "node_split_rollback": [
        ("accepted-duplicate", "test_invalid_split", "invalid split succeeded"),
        ("rejection-error", "test_invalid_split", "invalid split error"),
        ("rejection-damage", "test_invalid_split", "value byte"),
    ],
}


def library_objects():
    return sorted((OBJ / "core").rglob("*.o"))


def build(unit, work):
    rollback = unit == "node_split_rollback"
    suite = "node_split" if rollback else unit
    src = ROOT / "test" / suite / "src"
    includes = [src, ROOT / "core", ROOT / "core/src", ROOT / "deps/unity/src",
                ROOT / "test/helper", ROOT / "utils/temp/src", ROOT / "test/insert/src"]
    compiler = shlex.split(os.environ.get("CC", "cc"))
    flags = ["-Wall", "-Wextra", "-Werror", "-DBPTR_TESTING",
             *[f"-I{directory}" for directory in includes]]
    redirects = [f"-D{call}=checked_{call}" for call in CALLS[unit]]
    sources = [*sorted(src.glob("*.c")), *sorted((ROOT / "test/helper").glob("*.c"))]
    if rollback:
        sources = [src.parent / "checks/rollback.c", *sorted((ROOT / "test/helper").glob("*.c"))]
    subprocess.run([*compiler, *flags, *redirects, "-c", *sources],
                   cwd=work, check=True, timeout=60)
    objects = [*(work / source.with_suffix(".o").name for source in sources),
               *library_objects(), OBJ / "unity.o"]
    if unit in ("search", "node_split"):
        objects.append(OBJ / unit / "common/temp_shape.o")
    if rollback:
        # Preserve the rollback suite's existing read-fault instrumentation.
        objects.remove(OBJ / "core/bptr_node.o")
        objects.extend(OBJ / "node_split/rollback" / name for name in
                       ("harness.o", "oracle.o", "temp_image.o", "bptr_node.o"))
    binary = work / unit
    subprocess.run([*compiler, *flags, HERE / f"{suite}.c", *objects, "-o", binary],
                   cwd=work, check=True, timeout=60)
    if unit == "fflush":
        probe = work / "write_failure"
        subprocess.run([*compiler, *flags, src.parent / "checks/write_failure.c",
                        *library_objects(), "-o", probe], check=True, cwd=work, timeout=60)
        for layout in ("normal", "lite"):
            for phase in ("node", "tree", "header"):
                directory = work / f"{layout}-{phase}"
                directory.mkdir()
                result = subprocess.run([probe, phase, layout], cwd=directory,
                                        capture_output=True, text=True, timeout=10)
                if result.returncode:
                    raise AssertionError((layout, phase, result.returncode, result.stderr))
                print(f"fflush: {layout} {phase} write failure: PASS", flush=True)
    return binary


def expected_verdict(unit, result, mode="", case="", diagnostic=""):
    lines = result.stdout.splitlines()
    passed = re.findall(r"^.+:\d+:([^:\n]+):PASS$", result.stdout, re.M)
    failures = [line for line in lines if ":FAIL" in line]
    summaries = [line.strip() for line in lines if re.match(r"^\d+ Tests ", line)]
    total = len(passed) + len(failures)
    if summaries != [f"{total} Tests {len(failures)} Failures 0 Ignored"]:
        return False
    if not mode:
        targets = {name for _, name, _ in FAULTS[unit]}
        return (result.returncode == 0 and not failures and not result.stderr
                and lines.count("OK") == 1 and targets.issubset(passed))
    markers = [line for line in result.stderr.splitlines() if line.startswith("injected ")]
    return (result.returncode == 1 and markers == [f"injected {mode}"]
            and len(failures) == 1 and f":{case}:FAIL" in failures[0]
            and diagnostic in failures[0])


def exercise(binary, mode="", case="", diagnostic=""):
    work = binary.parent / (mode or "control")
    work.mkdir()
    env = dict(os.environ, BPTR_TEST_FAULT=mode)
    command = [binary]
    if binary.name in ("search", "node_split"):
        (work / "bin").symlink_to(BIN, target_is_directory=True)
        subprocess.run([BIN / "temp_gen", "--dir", "fixtures", "--node-size",
                        "128", "2", "0", "16"], cwd=work, check=True,
                       stdout=subprocess.DEVNULL, timeout=10)
        command.append("fixtures")
    result = subprocess.run(command, cwd=work, env=env, capture_output=True,
                            text=True, timeout=60)
    if not expected_verdict(binary.name, result, mode, case, diagnostic):
        raise AssertionError((binary.name, mode, result.returncode,
                              result.stdout, result.stderr))
    print(f"{binary.name}: {mode or 'control'}: PASS", flush=True)


def main(units):
    for unit in units or CALLS:
        with tempfile.TemporaryDirectory(prefix=f"{unit}-checks-") as temp:
            binary = build(unit, Path(temp))
            exercise(binary)
            for fault in FAULTS[unit]:
                exercise(binary, *fault)


if __name__ == "__main__":
    main(sys.argv[1:])
