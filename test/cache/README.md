# Node Cache Test
This unit tests the node cache mechanism — pool allocation, hash table lookup,
reference counting, FIFO eviction, dirty-node flush, and cache-full handling.

`test_cache_leaf_layouts` exercises 128-, 512- and 2048-byte nodes, both
pointer layouts, and key/value byte sizes 4/4, 8/4, 4/8 and 8/16. All 48
scenarios fill every leaf record, check dirty cache hits, force allocation or
fetch eviction, poison the reused buffer, and verify every key/value byte and
metadata field after disk reload and a cold reopen. The other pinned node
must also remain intact, so these layouts exercise pool storage rather than
only initialization. Fixtures are independent node blocks, without traversal.
The requested geometry must also be preserved at creation and each reopen.

`test_cache_branch_layouts` runs the same 48 configurations with a full branch
node and leaf neighbors. Every separator key and all `key_count + 1` child
pointers must survive dirty eviction and cold reopen, including the last
pointer. Independent blocks use high-bit pointer patterns without traversing
them: normal pointers exceed `UINT32_MAX`, and lite pointers set bit 31.
Reusing the branch slot for a leaf before reload checks the node type, flags,
level and value-buffer position as well as the stored contents.

`test_cache_fifo_eviction` releases two cached nodes in both orders, with an
optional cache hit and final release that moves the oldest entry to the tail.
Both allocation and fetch pressure must reuse the oldest released node's slot.
The survivor must retain its pointer and dirty payload, while the victim must
miss in a pinned cache and reload cleanly from disk. Both pointer layouts run
all 16 scenarios; choosing the newest node cannot satisfy these checks.

`test_cache_reference_counting` holds two or three aliases to the same node.
Every intermediate release must leave it pinned while a valid disk-only fetch
fails for lack of space; cached hits must still succeed. Churn of the other
slot preserves the retained alias and its dirty payload. Only the final release
may let that slot be reused, after which both nodes must reload correctly.
Both layouts and both pressure paths run all eight scenarios.

`test_cache_full_recovery` runs 12 scenarios across both layouts, three node
sizes and both failure paths. Three failed attempts with a fully pinned cache
must preserve the cached payloads, hits and tree metadata. A failed fetch uses
a valid disk-only node and leaves the file unchanged. A failed allocation may
reserve one block, but must put it on the free list and reuse it on subsequent
attempts. After one release the same operation must succeed without reopening,
reuse the expected pool/file slot, preserve the other pin and permit both slots
to keep working. File size and free-list checks catch reservation leaks.

Each expected-error probe clears `bptr_errno` before calling the library.
In particular, capacity 1 cannot inherit capacity 0's `BPTR_E_FN_INPUT`;
each invalid-input or cache-full call must supply its own error code.

`test_cache_data_persistence` changes two keys and two values after flushing
different baseline records, then leaves those changes dirty. A two-slot cache
keeps the other node pinned, making the modified leaf the only eviction
candidate when a new node is allocated. The test proves that the new node
reuses the victim's slot, then reloads the victim from disk and checks both
records and its clean flag before tree shutdown can flush cached contents.
Both lite and normal layouts run this scenario.

`test_cache_fetch_persistence` repeats the same dirty-record checks with a
third leaf already on disk. Fetching that uncached leaf forces eviction
through the fetch path, independently of the allocation path above. It also
checks both layouts, confirms slot reuse and clears the reused payload buffer
before reloading, so leftover memory cannot satisfy persistence assertions.

`test_cache_hash_collisions` uses node IDs 1, 6, 9 and 17 in a four-slot
cache. With the current Fibonacci hash and eight hash buckets, IDs 1, 9 and
17 share bucket 4, while ID 6 starts in bucket 5 and is displaced twice by
Robin Hood insertion. Both lite and normal layouts check every resident's
pointer, node ID, key and value in both lookup orders. All slots stay pinned
and payload changes stay unflushed, so a failed lookup cannot pass by loading
a duplicate from disk. Update these deliberately chosen IDs if the hash or
table-sizing policy changes.

`test_cache_hash_collision_deletion` uses IDs 3, 8 and 11 in a three-slot
cache: all hash to bucket 3 of four, so probing wraps through buckets 0 and
1. A valid disk-only collider (ID 16) must miss while every slot is pinned.
Separate scenarios evict the cluster's head, middle and tail, check that the
surviving nodes still hit, replace the reused slot again to expose incorrect
probe distances, then reload the victim to catch stale mappings. Each scenario
runs in both layouts and makes only the chosen victim evictable.

Build with `make clean && make cache`, then run `./bin/cache` from the worktree
root. Each run creates a private directory under `bptr_files/` and keeps every
fixture inside it, so concurrent cache runs and caller-prepared images do not
interfere. Unity teardown unloads and removes owned fixtures even when an
assertion aborts a case. All twelve cases remove their private directory on exit;
cleanup errors make the run fail.

`make -C test/cache check` checks repeat and concurrent runs with existing
caller fixtures. Disposable assertion mutants fail after acquiring each kind
of fixture and verify that teardown closes its file descriptor and removes
owned files, including an unexpected non-NULL result for an invalid capacity.
It also rejects cache mutants that evict the queue tail, break queue links or
leave a reactivated node in the eviction queue.
Alias mutants omit or double active-hit increments and either drop all aliases
on release or leak a reference; the retained-reference case must reject each.
Error mutants return NULL without setting an error for capacities 0 and 1 or
the cache-full probe; each must fail its own error-code assertion.
Layout mutants drop the last value byte in small nodes or the last key byte
in large nodes; the full-payload layout case must reject each.
Branch mutants omit the last child, swap children or truncate normal pointers
to 32 bits; the branch layout case must reject each.
Recovery mutants omit allocation rollback or free-list reuse, retain a failed
full-cache state or leak pins during failure; each must fail the recovery case.
