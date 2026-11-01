#!/usr/bin/env python3
"""Exercise cache fixture isolation and disposable assertion/cache mutants."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[3]
CASE_COUNT = 12


def replace_once(source, old, new):
    assert source.count(old) == 1, old
    return source.replace(old, new)


def snapshot(directory):
    return {
        str(path.relative_to(directory)): path.read_bytes() if path.is_file() else None
        for path in directory.rglob("*")
    }


def run(binary, directory, failed_case=None, other_failures=False):
    result = subprocess.run([str(binary)], cwd=directory, capture_output=True,
                            text=True, timeout=10)
    summary = re.search(r"(\d+) Tests (\d+) Failures", result.stdout)
    assert summary and int(summary[1]) == CASE_COUNT, result.stdout
    failures = int(summary[2])
    assert failures >= 1 if failed_case else failures == 0, result.stdout
    if failed_case and not other_failures:
        assert failures == 1, result.stdout
    assert result.returncode == failures, result.stdout + result.stderr
    assert f"{CASE_COUNT} Tests {failures} Failures" in result.stdout, result.stdout
    if failed_case:
        assert f":{failed_case}:FAIL:" in result.stdout, result.stdout
    else:
        assert result.stdout.count("\tLeaf layout (") == 48, "incomplete leaf layout matrix"
        assert result.stdout.count("\tBranch layout (") == 48, "incomplete branch layout matrix"
        assert result.stdout.count("\tFull recovery (") == 12, "incomplete full-cache recovery matrix"
    assert not result.stderr, result.stderr
    return result


def policy_mutants(directory):
    relative = "core/src/bptr_cache.c"
    source = (ROOT / relative).read_text()
    changes = [
        ("fifo-uses-tail", "   uint64_t ret = cache->evict_head;",
         "   uint64_t ret = cache->evict_tail;"),
        ("fifo-unlinked-tail", "   GET_POOL_EN(cache, cache->evict_tail)->evict_next = pool_idx;",
         "   /* old tail was not linked */"),
        ("fifo-hit-keeps-queue-entry", "         if (pool_en->refcnt == 1)",
         "         if (0)"),
    ]
    for name, old, new in changes:
        yield build(directory, name, {relative: replace_once(source, old, new)}), "test_cache_fifo_eviction"
    changes = [
        ("refs-active-hit-not-counted", "         pool_en->refcnt++;",
         "         if (pool_en->refcnt == 1) pool_en->refcnt++;"),
        ("refs-active-hit-counted-twice", "         pool_en->refcnt++;",
         "         pool_en->refcnt += pool_en->refcnt >= 2 ? 2 : 1;"),
        ("refs-release-drops-all-aliases", "   if (--pool_en->refcnt == 1)",
         "   if ((pool_en->refcnt = pool_en->refcnt > 2 ? 1 : pool_en->refcnt - 1) == 1)"),
        ("refs-release-leaks-alias", "   if (--pool_en->refcnt == 1)",
         "   if ((pool_en->refcnt == 3 ? pool_en->refcnt : --pool_en->refcnt) == 1)"),
    ]
    for name, old, new in changes:
        yield build(directory, name, {relative: replace_once(source, old, new)}), "test_cache_reference_counting"


def error_mutants(directory):
    relative = "core/src/bptr_core.c"
    source = (ROOT / relative).read_text()
    anchor = "   /* Node must be large enough to at least contain"
    for capacity in (0, 1):
        mutant = replace_once(source, anchor,
                              f"   if (cache_capacity == {capacity}) return NULL;\n\n" + anchor)
        yield build(directory, f"errno-capacity-{capacity}-omitted", {relative: mutant})
    relative = "core/src/bptr_cache.c"
    source = (ROOT / relative).read_text()
    anchor = "   if (node_idx == 0) { bptr_errno = BPTR_E_FN_INPUT; return NULL; }"
    mutant = replace_once(source, anchor, "   if (node_idx == 999) return NULL;\n" + anchor)
    yield build(directory, "errno-cache-full-omitted", {relative: mutant})


def layout_mutants(directory):
    relative = "core/src/bptr_node.c"
    source = (ROOT / relative).read_text()
    start = source.index("void bptr_node_marshal(struct bptr *self, struct bptr_node *node)\n{")
    end = source.index("void bptr_node_unmarshal(", start)
    segment = source[start:end]
    changes = [
        ("layout-small-value-tail", "   iter_write(buf_it, node->vals, _node_val_arr_size(self, node));",
         "   iter_write(buf_it, node->vals, _node_val_arr_size(self, node) -\n"
         "      (self->node_size == 128 && node->is_leaf && node->key_count > 0));"),
        ("layout-large-key-tail", "             self->key_size * node->key_count);",
         "             self->key_size * node->key_count -\n"
         "             (self->node_size == 2048 && node->is_leaf && node->key_count > 0));"),
    ]
    for name, old, new in changes:
        mutant = source[:start] + replace_once(segment, old, new) + source[end:]
        yield build(directory, name, {relative: mutant}), "test_cache_leaf_layouts"
    anchor = "   iter_write(buf_it, node->vals, _node_val_arr_size(self, node));"
    changes = [
        ("branch-last-child-omitted", "   iter_write(buf_it, node->vals, _node_val_arr_size(self, node) -\n"
         "      (node->is_leaf ? 0 : (self->is_lite ? 4 : 8)));"),
        ("branch-children-swapped", anchor + "\n   if (!node->is_leaf && node->key_count > 0)\n    {\n"
         "      char *values = (char *)self->fbuf + 64 + self->key_size * node->key_count;\n"
         "      size_t width = self->is_lite ? 4 : 8;\n      char first[8];\n"
         "      memcpy(first, values, width);\n      memcpy(values, values + width, width);\n"
         "      memcpy(values + width, first, width);\n    }"),
        ("branch-normal-pointers-truncated", anchor + "\n   if (!node->is_leaf && !self->is_lite)\n    {\n"
         "      char *values = (char *)self->fbuf + 64 + self->key_size * node->key_count;\n"
         "      for (size_t i = 0; i <= node->key_count; i++)\n       {\n"
         "         uint64_t value;\n         memcpy(&value, values + i * 8, 8);\n"
         "         value = (uint32_t)value;\n         memcpy(values + i * 8, &value, 8);\n       }\n    }"),
    ]
    for name, new in changes:
        mutant = source[:start] + replace_once(segment, anchor, new) + source[end:]
        yield build(directory, name, {relative: mutant}), "test_cache_branch_layouts"
    relative = "core/src/bptr_core.c"
    source = (ROOT / relative).read_text()
    anchor = "   /* Node must be large enough to at least contain"
    mutant = replace_once(source, anchor, "   if (node_size == 128) node_size = 512;\n\n" + anchor)
    yield build(directory, "layout-node-size-ignored", {relative: mutant}), "test_cache_leaf_layouts"


def recovery_mutants(directory):
    relative = "core/src/bptr_node.c"
    source = (ROOT / relative).read_text()
    anchor = "                  if (bptr_node_vacate(self, file_slot))"
    mutant = replace_once(source, anchor, "                  if (0)")
    yield build(directory, "recovery-reservation-not-vacated", {relative: mutant})
    anchor = "   if (self->free_list.cnt)"
    mutant = replace_once(source, anchor, "   if (0)")
    yield build(directory, "recovery-free-slot-not-reused", {relative: mutant})

    relative = "core/src/bptr_cache.c"
    source = (ROOT / relative).read_text()
    mutant = replace_once(source, "struct bptr_cache\n{", "struct bptr_cache\n{\n   _Bool full_failed;")
    mutant = replace_once(mutant, "   cache->pool_sz = 0;",
                           "   cache->pool_sz = 0;\n   cache->full_failed = 0;")
    anchor = "EVICT_ERR:      _set_errno(BPTR_E_CACHE_FULL);"
    assert mutant.count(anchor) == 2
    mutant = mutant.replace(anchor, "EVICT_ERR:      cache->full_failed = 1; _set_errno(BPTR_E_CACHE_FULL);")
    anchor = "   // Cache MISS\n"
    mutant = replace_once(mutant, anchor, anchor +
                           "   if (cache->full_failed) { bptr_errno = BPTR_E_CACHE_FULL; return NULL; }\n")
    yield build(directory, "recovery-sticky-full-state", {relative: mutant})

    anchor = "      if (bptr_errno) goto EVICT_ERR;"
    assert source.count(anchor) == 2
    mutant = source.replace(anchor, "      if (bptr_errno)\n       {\n"
                            "         for (uint64_t i = 0; i < cache->pool_cap; i++)\n"
                            "            if (GET_POOL_EN(cache, i)->refcnt >= 2) GET_POOL_EN(cache, i)->refcnt++;\n"
                            "         goto EVICT_ERR;\n       }")
    yield build(directory, "recovery-leaks-pinned-references", {relative: mutant})


def build(directory, name, sources):
    includes = [ROOT / path for path in
                ("test/cache/src", "test/helper", "core", "core/src", "deps/unity/src")]
    replacements = {}
    for number, (relative, source) in enumerate(sources.items()):
        path = directory / f"{name}-{number}.c"
        obj = directory / f"{name}-{number}.o"
        path.write_text(source)
        subprocess.run(["gcc", "-g", "-DBPTR_TESTING",
                        *("-I" + str(path) for path in includes),
                        "-c", str(path), "-o", str(obj)], check=True,
                       capture_output=True, text=True)
        if relative.startswith("core/"):
            original = ROOT / "obj/core" / (Path(relative).stem + ".o")
        else:
            original = ROOT / "obj/cache/src" / (Path(relative).stem + ".o")
        replacements[original] = obj
    objects = [*sorted((ROOT / "obj/cache/src").glob("*.o")),
               *sorted((ROOT / "obj/core").glob("*.o")), ROOT / "obj/unity.o",
               *sorted((ROOT / "obj/test_util").glob("*.o"))]
    assert replacements.keys() <= set(objects), replacements
    binary = directory / name
    subprocess.run(["gcc", *(str(replacements.get(obj, obj)) for obj in objects),
                    "-o", str(binary)], check=True, capture_output=True, text=True)
    return binary


PROBE = r'''
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
int cache_probe_fd = -1;
static int cache_probe_failures;
static void cache_probe_closed(void)
{
   if (cache_probe_fd < 0) return;
   errno = 0;
   if (fcntl(cache_probe_fd, F_GETFD) != -1 || errno != EBADF)
    {
      fputs("fixture descriptor remained open after teardown\n", stderr);
      cache_probe_failures++;
    }
   cache_probe_fd = -1;
}
'''


def cleanup_mutants(directory):
    main = (ROOT / "test/cache/src/main.c").read_text()
    anchor = "   int persistence_status = cache_persistence_cleanup();"
    main = PROBE + replace_once(main, anchor, anchor + "\n   cache_probe_closed();")
    main = replace_once(main, "   return result;",
                        "   return cache_probe_failures ? 90 : result;")
    targets = [
        ("init", "test/cache/src/cache.c", "test_cache_init",
         "         bptr = cache_fixture_create(temp_it + i);", "bptr"),
        ("lifecycle", "test/cache/src/cache.c", "test_cache_node_lifecycle",
         "\n   bptr = cache_fixture_create(&template);", "bptr"),
        ("capacity", "test/cache/src/cache.c", "test_cache_capacity_boundaries",
         "\n      bptr = cache_fixture_create(&template);", "bptr"),
        ("policy", "test/cache/src/policy.c", "test_cache_fifo_eviction",
         "   struct bptr *tree = cache_fixture_create(&template);", "tree"),
        ("layout", "test/cache/src/layouts.c", "test_cache_leaf_layouts",
         "   struct bptr *tree = cache_fixture_create(&template);", "tree"),
        ("collision", "test/cache/src/collisions.c", "test_cache_hash_collisions",
         '   TEST_ASSERT_NOT_NULL_MESSAGE(collision_tree, "cannot reopen collision fixture");',
         "collision_tree"),
        ("collision-create", "test/cache/src/collisions.c", "test_cache_hash_collisions",
         '   TEST_ASSERT_NOT_NULL_MESSAGE(collision_tree, "cannot create collision fixture");',
         "collision_tree"),
        ("persistence", "test/cache/src/persistence.c", "test_cache_data_persistence",
         '   TEST_ASSERT_NOT_NULL_MESSAGE(persistence_tree, "cannot reopen persistence fixture");',
         "persistence_tree"),
        ("persistence-create", "test/cache/src/persistence.c", "test_cache_data_persistence",
         '   TEST_ASSERT_NOT_NULL_MESSAGE(persistence_tree, "cannot create persistence fixture");',
         "persistence_tree"),
    ]
    for name, relative, case, anchor, tree in targets:
        source = (ROOT / relative).read_text()
        source = replace_once(source, anchor, anchor +
                              '\n   if (!cache_probe_injected++)\n    {'
                              f'\n      cache_probe_fd = fileno({tree}->file);'
                              '\n      TEST_FAIL_MESSAGE("injected after acquisition");\n    }')
        source = "extern int cache_probe_fd;\nstatic int cache_probe_injected;\n" + source
        yield build(directory, "cleanup-" + name,
                    {relative: source, "test/cache/src/main.c": main}), case

    relative = "test/cache/src/cache.c"
    source = (ROOT / relative).read_text()
    anchor = "   bptr = cache_fixture_try_create(&invalid);"
    source = source.replace(anchor, "   invalid.cache_cap = 2;\n" + anchor +
                            "\n   cache_probe_fd = fileno(bptr->file);", 1)
    source = "extern int cache_probe_fd;\n" + source
    yield build(directory, "cleanup-unexpected-init",
                {relative: source, "test/cache/src/main.c": main}), "test_cache_capacity_boundaries"


def main():
    with tempfile.TemporaryDirectory(prefix="cache-integration-") as temporary:
        directory = Path(temporary)
        work = directory / "work"
        files = work / "bptr_files"
        files.mkdir(parents=True)
        for name in ("cache_lifecycle.bptr", "cache_data_persist.bptr", "lite_DEF_u32_u32.bptr"):
            (files / name).write_bytes(b"caller-prepared fixture: " + name.encode())
        (files / "cache-preserved").mkdir()
        (files / "cache-preserved/sentinel").write_bytes(b"keep caller directories")
        before = snapshot(work)
        binary = ROOT / "bin/cache"
        for _ in range(2):
            run(binary, work)
            assert snapshot(work) == before, "sequential run changed caller files"
        with ThreadPoolExecutor(max_workers=2) as workers:
            list(workers.map(lambda _: run(binary, work), range(2)))
        assert snapshot(work) == before, "parallel runs leaked or changed fixtures"
        print("PASS: repeat runs, concurrent runs and caller fixture preservation")
        for mutant, case in cleanup_mutants(directory):
            run(mutant, work, case)
            assert snapshot(work) == before, mutant.name + " leaked or changed fixtures"
            print("PASS: " + mutant.name + " closes its descriptor and removes owned files")
        for mutant, case in policy_mutants(directory):
            run(mutant, work, case, other_failures=True)
            assert snapshot(work) == before, mutant.name + " leaked or changed fixtures"
            print("PASS: detected " + mutant.name)
        for mutant in error_mutants(directory):
            run(mutant, work, "test_cache_capacity_boundaries")
            assert snapshot(work) == before, mutant.name + " leaked or changed fixtures"
            print("PASS: detected " + mutant.name)
        for mutant, case in layout_mutants(directory):
            run(mutant, work, case, other_failures=True)
            assert snapshot(work) == before, mutant.name + " leaked or changed fixtures"
            print("PASS: detected " + mutant.name)
        for mutant in recovery_mutants(directory):
            run(mutant, work, "test_cache_full_recovery", other_failures=True)
            assert snapshot(work) == before, mutant.name + " leaked or changed fixtures"
            print("PASS: detected " + mutant.name)
        run(binary, work)
        assert snapshot(work) == before, "retry after failures changed caller files"


if __name__ == "__main__":
    main()
