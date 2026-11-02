"""Real-tool, isolated conformance and checker regressions for bin/find.

Run after `make find temp`: python3 test/find/checks/integration.py
The replacement API used by checker regressions is test owned; core sources
are compiled unchanged with only the public symbol renamed.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[3]
BIN = ROOT / "bin"
INT64_MIN, INT64_MAX = -(1 << 63), (1 << 63) - 1


def run(argv, cwd=ROOT, env=None, expected=0, timeout=60):
    result = subprocess.run([str(arg) for arg in argv], cwd=cwd, env=env,
                            capture_output=True, timeout=timeout)
    if expected is not None:
        assert result.returncode == expected, (
            argv, result.returncode, result.stdout.decode(), result.stderr.decode())
    return result


def fixture(directory, height=2, size=112, normal=False, start=-11,
            interval=16, node_keys=()):
    args = [BIN / "temp_gen", "--dir", directory, "--node-size", size]
    if normal:
        args.append("--norm")
    for override in node_keys:
        args.extend(("--node-keys", override))
    run([*args, height, start, interval])


def snapshots(directory):
    return {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted(directory.glob("*.bptr"))}


def read_keys(path):
    """Decode persisted leaves independently of find, the tools and core."""
    data = path.read_bytes()
    assert data[:4] == b"BPTR", path
    pointer = "I" if struct.unpack_from("=I", data, 4)[0] & 0x80 else "Q"
    size = struct.unpack_from("=I", data, 8)[0]
    records = struct.unpack_from("=Q", data, 16)[0]
    index = struct.unpack_from("=" + pointer, data, 28)[0]
    seen = set()
    while True:
        assert index not in seen, (path, index)
        seen.add(index)
        _, level, count = struct.unpack_from("=HHI", data, index * size)
        if not level:
            break
        index = struct.unpack_from("=" + pointer, data,
                                   index * size + 64 + 8 * count)[0]
    keys, seen = [], set()
    while index:
        assert index not in seen, (path, index)
        seen.add(index)
        offset = index * size
        _, level, count = struct.unpack_from("=HHI", data, offset)
        assert level == 0 and count > 0
        leaf = list(struct.unpack_from("=" + "q" * count, data, offset + 64))
        values = struct.unpack_from("=" + "q" * count, data,
                                    offset + 64 + 8 * count)
        assert list(values) == [key * 2 for key in leaf]
        keys.extend(leaf)
        index = struct.unpack_from("=" + pointer, data,
                                   offset + 12 + struct.calcsize(pointer))[0]
    assert len(keys) == records and keys == sorted(set(keys))
    return keys


def miss_count(keys):
    queries = {INT64_MIN, INT64_MAX}
    if keys[0] > INT64_MIN:
        queries.add(keys[0] - 1)
    if keys[-1] < INT64_MAX:
        queries.add(keys[-1] + 1)
    for left, right in zip(keys, keys[1:]):
        if right - left > 1:
            queries.update((left + 1, right - 1))
    return len(queries.difference(keys))


WRAPPER = r'''
import json
import os
from pathlib import Path
import subprocess
import sys

tool, args = Path(sys.argv[0]).name, sys.argv[1:]
trace = Path(os.environ["FIND_CHECK_TRACE"])
events = ([json.loads(line) for line in trace.read_text().splitlines()]
          if trace.exists() else [])
retained = {event["path"] for event in events
            if event["tool"] == "temp_verify" and event["status"] != 0}
directory = Path("bptr_files/temp/find")
if tool == "temp_inst":
    assert {str(path) for path in directory.rglob("*.bptr")} <= retained
else:
    assert args[-1].startswith("bptr_files/temp/find/run-"), args
    assert Path(args[-1]).name == "instance.bptr", args
    assert Path(args[-1]).is_file(), args
status = subprocess.run([str(Path(os.environ["FIND_CHECK_BIN"]) / tool),
                         *args], timeout=30).returncode
if tool == "temp_verify":
    ordinal = sum(event["tool"] == tool for event in events) + 1
    if ordinal == int(os.environ.get("FIND_CHECK_FAIL_VERIFY", "0")):
        print("injected find verifier failure", file=sys.stderr)
        status = 1
with trace.open("a") as output:
    output.write(json.dumps({"tool": tool, "args": args, "path": args[-1],
                             "status": status}) + "\n")
sys.exit(status)
'''


def wrapped_tools(work, fail_verify=0, missing=None):
    tools = work / "bin"
    tools.mkdir(parents=True)
    for name in ("temp_inst", "temp_verify"):
        if name == missing:
            continue
        path = tools / name
        path.write_text(f"#!{sys.executable}\n" + WRAPPER)
        path.chmod(0o755)
    trace = work / "events.jsonl"
    env = dict(os.environ, FIND_CHECK_BIN=str(BIN), FIND_CHECK_TRACE=str(trace),
               FIND_CHECK_FAIL_VERIFY=str(fail_verify))
    return trace, env


def events_from(trace):
    return ([json.loads(line) for line in trace.read_text().splitlines()]
            if trace.exists() else [])


def assert_clean(work):
    for name in ("find", "find-values"):
        directory = work / "bptr_files/temp" / name
        assert not list(directory.glob("run-*")), list(directory.glob("run-*"))


def assert_success(result, directory):
    templates = sorted(directory.glob("*.bptr"))
    output = result.stdout.decode()
    assert not result.stderr, result.stderr.decode()
    assert "\r" not in output
    cases = 2 + 5 * len(templates)
    assert f"{cases} Tests 0 Failures 0 Ignored" in output, output
    assert output.count(":PASS") == cases, output
    assert len(re.findall(r"\d+ Tests \d+ Failures \d+ Ignored", output)) == 1
    assert re.search(r"^    value profiles: PASS \(10 profiles, 2220 queries\)$",
                     output, re.MULTILINE), output
    counts = {}
    for phase in ("hits", "misses"):
        matches = re.findall(rf"^    {phase} (.+): PASS \((\d+) queries\)$",
                             output, re.MULTILINE)
        assert len(matches) == len(templates), (phase, output)
        counts[phase] = {Path(name).name: int(count) for name, count in matches}
    for path in templates:
        keys = read_keys(path)
        assert counts["hits"][path.name] == 2 * len(keys), (path, counts)
        assert counts["misses"][path.name] == miss_count(keys), (path, counts)
        with path.open("rb") as image:
            image.seek(24)
            height = struct.unpack("=I", image.read(4))[0]
        assert height >= 1, path
        expected = (0, 0, 1) if height == 1 else (2, 3, 2)
        for phase, scenarios in zip(("release", "cache failures", "io failures"), expected):
            match = re.search(rf"^    {phase} .*{re.escape(path.name)}: PASS "
                              r"\((\d+) scenarios\)$", output, re.MULTILINE)
            assert match and int(match[1]) == scenarios, (path, phase, scenarios, output)
    return sum(counts["hits"].values()) + sum(counts["misses"].values())


def successful_matrix(parent):
    queries = templates = 0
    # Layout and node size are deliberately separated because neither is named.
    matrix = (
        ("lite-full", False, 512, (1, 2, 3), -11, 16, ()),
        ("normal-full", True, 512, (1, 2, 3), 1004, 2, ()),
        ("lite-tall", False, 128, (4,), -107, 2, ()),
        ("normal-tall", True, 112, (5, 8), -101, 16, ()),
        ("lite-interval-one", False, 112, (1, 3), -3, 1, ()),
        ("normal-interval-one", True, 112, (3,), 9, 1, ()),
        ("lite-uneven", False, 128, (3,), -301, 16,
         ("root=3", "0=2", "0.1=2", "1.0=3")),
        ("normal-uneven", True, 128, (3,), 17, 2,
         ("root=1", "0=1", "0.0=2", "1.0=3")),
        ("lite-one-key", False, 92, (1, 4, 8), -9, 16, ("root=1",)),
        ("normal-one-key", True, 104, (1, 4), 3, 2, ("root=1",)),
        ("normal-one-key-leaves", True, 104, (2,), -9, 16,
         ("root=1", "0=1", "1=1")),
        ("value-min", False, 92, (1,), INT64_MIN // 2, 1, ()),
        ("value-max", True, 104, (1,), INT64_MAX // 2 - 1, 1, ()),
    )
    for name, normal, size, heights, start, interval, overrides in matrix:
        work = parent / name
        trace, env = wrapped_tools(work)
        directory = work / "templates"
        for height in heights:
            fixture(directory, height, size, normal, start, interval, overrides)
        before = snapshots(directory)
        result = run([BIN / "find", directory], cwd=work, env=env)
        queries += assert_success(result, directory)
        assert snapshots(directory) == before, name
        assert_clean(work)
        events = events_from(trace)
        assert events and all(event["status"] == 0 for event in events), events
        assert all(event["path"].startswith("bptr_files/temp/find/run-")
                   for event in events)
        assert all(Path(event["args"][0]).parent == directory
                   for event in events if event["tool"] == "temp_inst")
        templates += len(before)
        print(f"{name}: {len(before)} templates, exact query counts, "
              "copy lifecycle and immutable inputs: PASS", flush=True)
    print(f"matrix: {templates} templates, {queries} public find queries: PASS",
          flush=True)


def directory_interface(parent):
    for name in ("missing", "empty"):
        work = parent / name
        work.mkdir()
        directory = work / "templates"
        if name == "empty":
            directory.mkdir()
            (directory / "ignored.txt").write_text("not a fixture\n")
        result = run([BIN / "find", directory], cwd=work)
        assert b"warning: nothing to test:" in result.stderr
        assert b"Tests" not in result.stdout and b":PASS" not in result.stdout
        assert not (work / "bptr_files").exists()
    work = parent / "default"
    trace, env = wrapped_tools(work)
    directory = work / "bptr_files/temp/full"
    fixture(directory, height=1)
    before = snapshots(directory)
    result = run([BIN / "find"], cwd=work, env=env)
    assert b"default bptr_files/temp/full/" in result.stdout
    assert_success(result, directory)
    assert snapshots(directory) == before
    assert events_from(trace)
    assert_clean(work)
    result = run([BIN / "find", directory, "extra"], cwd=work, expected=1)
    assert b"usage:" in result.stderr and b"Tests" not in result.stdout
    print("default, empty, missing and extra-argument interfaces: PASS", flush=True)


def malformed_names(parent):
    source_dir = parent / "name-source"
    fixture(source_dir, height=3, size=128, node_keys=("root=3", "0=4"))
    source = next(source_dir.glob("*.bptr"))
    for index, name in enumerate((
        "bad.bptr", "03--11-16.bptr", "0--11-16.bptr",
        "3--11-16--keys-0=4,root=3.bptr",
        "3--11-16--keys-root=03,0=4.bptr",
        "3--11-16--keys-root=3,0..1=2.bptr",
        "3--11-16--keys-root=3,00=4.bptr",
    )):
        work = parent / f"bad-name-{index}"
        directory = work / "templates"
        directory.mkdir(parents=True)
        shutil.copyfile(source, directory / name)
        before = snapshots(directory)
        result = run([BIN / "find", directory], cwd=work, expected=1)
        assert name.encode() in result.stderr
        assert b"Tests" not in result.stdout
        assert snapshots(directory) == before
        assert not (work / "bptr_files").exists()
    print("malformed full and custom names rejected before cases: PASS", flush=True)


def tool_failures(parent):
    for missing in ("temp_inst", "temp_verify"):
        work = parent / f"missing-{missing}"
        _, env = wrapped_tools(work, missing=missing)
        directory = work / "templates"
        fixture(directory, height=1)
        before = snapshots(directory)
        result = run([BIN / "find", directory], cwd=work, env=env, expected=None)
        assert result.returncode > 0, result.stdout.decode()
        assert missing.encode() in result.stdout + result.stderr
        assert snapshots(directory) == before
    for ordinal, phase in ((1, "guard"), (2, "final")):
        work = parent / f"failed-{phase}-verify"
        trace, env = wrapped_tools(work, fail_verify=ordinal)
        directory = work / "templates"
        fixture(directory, height=1)
        before = snapshots(directory)
        result = run([BIN / "find", directory], cwd=work, env=env, expected=1)
        assert b"injected find verifier failure" in result.stderr
        retained = re.findall(rb"find: retained failed instance ([^\n]+)",
                              result.stderr + result.stdout)
        assert len(retained) == 1, (result.stdout, result.stderr)
        failed = work / retained[0].decode()
        assert failed.is_file() and failed.name == "instance.bptr"
        files = list((work / "bptr_files/temp/find").rglob("*.bptr"))
        assert files == [failed], files
        events = events_from(trace)
        failures = [event for event in events if event["status"]]
        assert len(failures) == 1 and failures[0]["path"] == retained[0].decode()
        failed_events = [event for event in events if event["path"] == retained[0].decode()]
        assert len(failed_events) == ordinal + 1, failed_events
        assert failed_events[-1]["tool"] == "temp_verify"
        assert snapshots(directory) == before
    print("missing tools, guard/final verifier failures and retained images: PASS",
          flush=True)


PROXY = r'''
#include "bptree.h"
#include "bptr_internal.h"
#include "bptr_node.h"
#include <stdlib.h>
#include <string.h>

int real_bptr_find(struct bptr *, const void *, void *);

int bptr_find(struct bptr *tree, const void *key, void *out)
{
   const char *mode = getenv("FIND_CHECK_MUTANT");
   int status = real_bptr_find(tree, key, out);
   if (mode == NULL) return status;
   if (!strcmp(mode, "wrong-value") && status == BPTR_E_SUCCESS)
      ((unsigned char *)out)[0] ^= 1;
   if (!strcmp(mode, "wrong-status") && status == BPTR_E_SUCCESS)
      return BPTR_E_NOT_FOUND;
   if (!strcmp(mode, "overrun") && status == BPTR_E_SUCCESS)
      ((unsigned char *)out)[tree->value_size] ^= 1;
   if (!strcmp(mode, "failure-write") && status != BPTR_E_SUCCESS)
      ((unsigned char *)out)[0] ^= 1;
   if (!strcmp(mode, "miss-errno") && status == BPTR_E_NOT_FOUND)
      bptr_errno = BPTR_E_NOT_FOUND;
   if ((!strcmp(mode, "leak-hit") && status == BPTR_E_SUCCESS) ||
       (!strcmp(mode, "leak-miss") && status == BPTR_E_NOT_FOUND))
    {
      /* Intentionally withhold the reference. No core/cache fields are edited. */
      (void)bptr_find_node(tree, key);
    }
   return status;
}
'''


def proxy_binary(parent):
    """Build unchanged sources with a test-owned wrapper for one public call."""
    build = parent / "proxy-build"
    build.mkdir()
    proxy = build / "proxy.c"
    proxy.write_text(PROXY)
    includes = [ROOT / "core", ROOT / "core/src", ROOT / "test/helper",
                ROOT / "test/find/src", ROOT / "test/search/src",
                ROOT / "deps/unity/src", ROOT / "utils/temp/src"]
    flags = ["-Wall", "-Wextra", "-g", "-DBPTR_TESTING",
             "-D_POSIX_C_SOURCE=200809L", "-D_DARWIN_C_SOURCE=1",
             *[f"-I{path}" for path in includes]]
    compiler = os.environ.get("CC", "cc")
    renamed = build / "core-renamed.o"
    run([compiler, *flags, "-Dbptr_find=real_bptr_find", "-c",
         ROOT / "core/src/bptr_core.c", "-o", renamed])
    sources = [*sorted((ROOT / "test/find/src").glob("*.c")),
               ROOT / "test/search/src/templates.c", ROOT / "test/search/src/tools.c",
               *sorted((ROOT / "test/helper").glob("*.c")),
               *sorted((ROOT / "core/src").glob("*.c")),
               ROOT / "deps/unity/src/unity.c", ROOT / "utils/temp/src/temp_shape.c",
               ROOT / "utils/temp/src/temp_image.c"]
    sources.remove(ROOT / "core/src/bptr_core.c")
    binary = build / "find-proxy"
    run([compiler, *flags, *sources, proxy, renamed, "-o", binary])
    return binary


def checker_regressions(parent):
    binary = proxy_binary(parent)
    for mode in ("wrong-value", "wrong-status", "overrun", "failure-write",
                 "miss-errno", "leak-hit", "leak-miss"):
        work = parent / mode
        # Wrappers that require clean prior instances are inappropriate here:
        # each deliberately failed case is expected to preserve its own image.
        tools = work / "bin"
        tools.mkdir(parents=True)
        for name in ("temp_inst", "temp_verify"):
            (tools / name).symlink_to(BIN / name)
        directory = work / "templates"
        fixture(directory, height=1, size=112)
        fixture(directory, height=3, size=112)
        before = snapshots(directory)
        env = dict(os.environ, FIND_CHECK_MUTANT=mode)
        result = run([binary, directory], cwd=work, env=env, expected=None)
        output = (result.stdout + result.stderr).decode()
        assert result.returncode > 0, (mode, output)
        assert "Tests" in output and ":FAIL" in output, (mode, output)
        if mode.startswith("leak-"):
            assert re.search(r"test_find_release:FAIL", output), (mode, output)
            assert "possible leaked search reference" in output, (mode, output)
        else:
            diagnostics = {
                "wrong-value": r"wrong value or output guard overwritten",
                "wrong-status": r"expected status 0; actual -3 errno",
                "overrun": r"wrong value or output guard overwritten",
                "failure-write": r"failure changed output or guards",
                "miss-errno": r"missing key changed errno -1 to -3",
            }
            # A query diagnostic must identify the actual caller template,
            # not merely print an unrelated failure elsewhere in the run.
            assert any(re.search(rf"{re.escape(name)}: [^\n]*query -?\d+: "
                                 + diagnostics[mode], output)
                       for name in before), (mode, output)
            if mode == "wrong-value":
                assert re.search(r"value byte 0 expected [0-9a-f]{2} actual", output), output
            if mode == "overrun":
                assert re.search(r"output guard byte \d+ changed", output), output
        retained = re.findall(r"find: retained failed instance ([^\n]+)", output)
        assert retained and all((work / path).is_file() for path in retained), (mode, output)
        assert snapshots(directory) == before, mode
        print(f"test-owned {mode} adversary: detected, retained and source unchanged: PASS",
              flush=True)


def main():
    for name in ("find", "temp_gen", "temp_inst", "temp_verify"):
        assert (BIN / name).is_file(), f"build first: make find temp ({name} missing)"
    with tempfile.TemporaryDirectory(prefix="find-integration-") as temp:
        work = Path(temp)
        successful_matrix(work)
        directory_interface(work)
        malformed_names(work)
        tool_failures(work)
        checker_regressions(work)
    print("find integration: PASS", flush=True)


if __name__ == "__main__":
    main()
