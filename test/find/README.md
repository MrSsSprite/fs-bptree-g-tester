# Find unit

`bin/find [TEMPLATE_DIR]` tests the public `bptr_find` API with Unity. Run it
from the repository root and prepare the lattice templates with the existing
tools:

```sh
make clean
make find temp
./bin/temp_gen --dir .cache/find-inputs 1 -11 16
./bin/temp_gen --dir .cache/find-inputs 2 -11 16
./bin/temp_gen --dir .cache/find-inputs 3 -11 16
./bin/find .cache/find-inputs
make -C test/find check
```

Always clean after a branch, submodule or core-header change. Shared core
objects do not track header dependencies.

The unit checks initialized and reloaded empty trees in both pointer layouts,
every stored key in forward and reverse order, and both integer boundaries of
each open gap plus exterior misses. Consecutive keys have no internal gap.
Expected values are derived from the checked template lattice, without calling
`bptr_find_node` or reproducing its branch routing.

Each template also exercises reference release after hits and misses, root and
descendant cache exhaustion with recovery, and root/descendant read failures
from truncated private copies. With a two-slot cache, pinning two distinct
nodes after a query forces eviction and detects leaked references. A single
root leaf has no distinct nodes to evict, so its release/cache summaries report
zero such scenarios; its root-read failure still runs. Successful instances
are verified after unload; intentionally truncated copies are discarded.

Every query checks the return code, unchanged input key and output guards.
Hits must copy the exact doubled value; failures must leave the output intact.
Calls start with stale `bptr_errno`. Success need not clear it. Single-leaf
misses must preserve it, while successful cache eviction in a taller tree may
clear it; the return code determines whether the key exists.

An additional case covers ten independently generated value profiles: key/value
widths `1/1`, `3/7`, `7/3`, `8/513`, and `257/17`, each in both pointer layouts.
These check every byte with unaligned inputs/outputs, NUL/`ff` value bytes,
prefix-based equality for byte-distinct queries, descending ordering, non-unit
comparator results, repeated calls and reloads. The core-free `temp_image`
utility prepares these fixtures before Unity starts and independently verifies
their contents after each pass. Failed profiles are retained under
`bptr_files/temp/find-values/run-XXXXXX/`.

A successful run over `N` templates reports `2 + 5*N` Unity tests, zero
failures and zero ignored. The ten value profiles execute 2,220 queries in
addition to the lattice and empty-tree queries.

The template loader and quiet tool runner are compiled from `test/search/src/`;
the shared progress helper supplies terminal updates and concise log verdicts.
Each case uses its own `bptr_files/temp/find/run-XXXXXX/instance.bptr`. The unit
copies caller inputs before verifying or loading them, so input bytes remain
unchanged. Successful copies are unloaded, verified and removed before the next
case. Teardown closes tracked resources on assertion failure and retains the
failed image with its path on stderr.

Without an argument the unit scans `bptr_files/temp/full/`. As with `node_split`,
an empty or missing directory warns and exits zero without running any tests;
check the Unity summary. Malformed `.bptr` names fail before cases start.

`make -C test/find check` runs the isolated integration driver with real tools.
Its 22-template matrix includes both pointer widths, default-size heights 1–3,
compact trees through height 8, asymmetric occupancy, one-key roots/leaves,
intervals 1/2/16 and the inclusive doubled-value limits. It independently
decodes persisted leaves to check query totals, hashes caller inputs, and
checks copy/verify/remove ordering. Default/missing/empty directories, malformed
names, absent tools, and injected initial/final verifier failures are covered.

A test-owned replacement of `bptr_find` checks that the unit rejects wrong
values/statuses, a one-byte output overrun, output writes on failure, miss errno
changes, and retained hit/miss references. The unchanged core is compiled with
its public symbol renamed for these checks; no tracked source is modified.

The unit does not pass NULL pointers or undersized buffers: those inputs have
no defined recoverable-error contract. It exercises real cache and read errors;
allocation and write failures are outside this lookup unit.
