# fs-bptree-g-tester

This repository tests the file-backed B+ tree in [core](core/) using the
[Unity](deps/unity/) C test framework. Run all commands from the repository
root so the test programs can find their tools and data files.

## Test a change in core

Once `core/` is at the revision you want to test, **run `make test`** for
the usual development check. On a [fresh checkout](#first-checkout),
initialize the submodules first.

| Command | When to use it | Local runtime |
| --- | --- | ---: |
| `make test-fast` | Smoke test while editing | ~5 s |
| `make test` | Routine regression check after a change | ~8 s |
| `make test-full` | All suites and integration checks before accepting a revision | ~3–4 min |

Times include a clean build on one macOS machine and will vary. All three
commands print the core revision, clean `obj/` and `bin/`, rebuild from the
current working tree and generate their own templates. Local edits in `core/`
are included. The commands leave both submodules at the revisions you chose.

**Look for the final `<target>: PASS` line.** A failed build, failed check or
missing test run stops the profile with a nonzero exit status. An earlier
Unity `OK` only covers that runner. Run one profile at a time per checkout
because they share build outputs.

### First checkout

Use Git, GNU Make, a C compiler and Python 3 on a POSIX system. Initialize
the submodules once to test the revisions recorded in this repository.

```sh
git submodule update --init --recursive
make test
```

### Try a newer revision

This example starts with a clean `core/` checkout and tests the latest
commit on the core repository's `main` branch.

```sh
git -C core fetch origin &&
git -C core switch --detach origin/main &&
make test-full
```

Replace `origin/main` with a fetched commit ID to test a specific change.
If you already selected or edited the code in `core/`, just run the profile.
Repeating `git submodule update` can switch the checkout back to the recorded
commit.

### Coverage by profile

All profiles run the C tests for cache behavior, disk flushing, insertion,
search and node splitting. Make and [the Python driver](test/run.py) handle
the build, case selection, fixture setup and result checks.

- **Fast** tests insertion growth in both layouts. Search and split share a
  small, full two-level tree that forces a split through the root.
- **Standard** runs every insertion group except `fixtures` and `cold`, plus
  split rollback. Six search and split templates cover heights 1–4, normal
  and lite layouts, a parent with spare capacity and one-key leaves.
- **Full** includes the standard coverage, both expensive insertion groups
  and the [regression and integration checks](#run-regression-and-integration-checks).
  These exercise the insertion harness, larger search and split matrices,
  fault injection and the template tools.

## Build individual runners

Plain `make` builds the test runners and template tools in `bin/` without
running tests. The compiler defaults to `gcc`. Use `make CC=clang` to select
Clang, or build individual targets with `make search temp`.

After changing branches, core revisions, headers or compiler flags, run
`make clean` followed by `make`. The shared object rules can reuse stale builds.
Cleaning removes `obj/` and `bin/` and leaves generated test data in place.

## Manual smoke test

To run the same cases as `make test-fast` by hand, start with a fresh build
and an empty template directory. Search and node split share one template.

```sh
./bin/cache
./bin/fflush
./bin/insert --case growth
./bin/temp_gen --dir .cache/smoke-fast --node-size 112 2 0 16
./bin/search .cache/smoke-fast
./bin/node_split .cache/smoke-fast
```

Check each Unity summary for a positive test count, zero failures and `OK`.
With only the template above, search runs six tests and node split runs two.
**Search and node split can exit successfully without running tests** if the
input directory is missing, unreadable or empty. Profiles check the Unity
case names and counts, per-template query and completed split totals, and
insertion workloads. The insertion runner checks each group and layout for
live observations and persistence checkpoints, or for expected errors in
the resource probes. The driver also checks that reported outcomes add up
to the operation count. Failed template runs retain their private working
directory under `.cache/`.

## Run individual suites

| Runner | Coverage |
| --- | --- |
| [`./bin/cache`](test/cache/README.md) | Cache allocation, lookup, eviction and dirty nodes |
| [`./bin/fflush`](test/fflush/README.md) | Writing cached changes to disk |
| [`./bin/insert`](test/insert/README.md) | All insertion groups, including duplicates, persistence and error handling |
| [`./bin/search`](test/search/README.md) | Leaf lookup, missing keys, reference ownership and read failures |
| [`./bin/node_split`](test/node_split/README.md) | Leaf splits, propagation through parents and persisted tree structure |

### Select an insertion scenario

```sh
./bin/insert --list
./bin/insert --case permutations --layout normal
./bin/insert --case growth --layout lite --seed 12345
```

Omit `--layout` to test both layouts. Reuse the same seed and options to
replay a generated workload.

### Test multiple tree heights

Without a directory argument, search and node split read `bptr_files/temp/full/`.
These commands populate it with one-, two- and three-level trees and run
both suites.

```sh
./bin/temp_gen --dir bptr_files/temp/full 1 0 16
./bin/temp_gen --dir bptr_files/temp/full 2 0 16
./bin/temp_gen --dir bptr_files/temp/full 3 0 16
./bin/search
./bin/node_split
```

The three numbers specify the tree height, first key and spacing between keys.
Keep the generated filenames intact. Both runners use them to interpret each
`.bptr` file. See the [template tools guide](utils/temp/README.md) for custom
node sizes, layouts and partially filled trees.

## Run regression and integration checks

`make test-full` includes all of these checks. You can also rerun each one
in isolation after the root build.

```sh
make -C test/insert check
make -C test/search check
make -C test/node_split check
python3 test/node_split/checks/integration.py
make check-adversaries
python3 -B test/test_run.py
make -C utils/temp check
```

The insertion target checks the test harness and runs the full insertion suite.
The node split target includes rollback checks. Its separate Python integration
script generates its own templates. To run only the rollback tests, use
`make -C test/node_split check-rollback`.

### Check that the tests catch faults

`make check-adversaries` builds temporary copies of the cache, flush, search
and split runners. It redirects calls in test code and leaves `core/` alone.
Each runner must pass a clean control. Each injected fault must fire once,
fail the specified Unity case and report the expected diagnostic. A crash,
timeout or unrelated failure fails the check. The flush checks also limit
file writes in separate processes to exercise real write failures.

After a root build, run `python3 test/adversaries/check.py search` to check
just search. Other selections are `cache`, `fflush`, `node_split` and
`node_split_rollback`. The insertion harness has its own fault checks in
`make -C test/insert check-harness`. To check the profile driver itself, run
`python3 -B test/test_run.py`.
