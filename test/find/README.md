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
