# fs-bptree-g-tester

This repository tests the file-backed B+ tree in [core](core/) using the
[Unity](deps/unity/) C test framework. Run all commands from the repository
root so the test programs can find their tools and data files.

## Build

Use Git, GNU Make and a C compiler on a POSIX system. The integration checks
also use Python 3. Initialize both Git submodules on a fresh checkout, then build:

```sh
git submodule update --init --recursive
make
```

`make` builds the test runners and template tools in `bin/`. Run the tests
separately. The compiler defaults to `gcc`. Use `make CC=clang` to select Clang,
or build individual targets with a command such as `make search temp`.

After changing branches, core revisions, headers or compiler flags, run
`make clean` followed by `make`. The shared object rules can reuse stale builds.
Cleaning removes `obj/` and `bin/` and leaves generated test data in place.

## Smoke test

The first three runners create their own test data. Search and node split
need a tree template, so generate one and pass its directory to both runners.

```sh
./bin/cache
./bin/fflush
./bin/insert --case fixtures
./bin/temp_gen --dir .cache/smoke 1 0 16
./bin/search .cache/smoke
./bin/node_split .cache/smoke
```

Check each Unity summary for a positive test count, zero failures and `OK`.
With only the template above, search runs six tests and node split runs two.
**Search can exit successfully without running tests** if its input directory
is missing, unreadable or empty.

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
Populate it with one-, two- and three-level trees:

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

After the root build, run these checks in addition to the smoke test:

```sh
make -C test/insert check
make -C test/search check
make -C test/node_split check
python3 test/node_split/checks/integration.py
make -C utils/temp check
```

The insertion target checks the test harness and runs the full insertion suite.
The node split target includes rollback checks. Its separate Python integration
script generates its own templates. To run only the rollback tests, use
`make -C test/node_split check-rollback`.
