#include "fault.h"
#include "bptree.h"
#include "bptr_internal.h"
#include "bptr_node.h"
#include "unity.h"

struct bptr *checked_bptr_init(const char *path, _Bool lite, uint32_t size,
                               uint16_t key, uint16_t value, uint64_t cache,
                               int (*compare)(const void *, const void *))
{
   struct bptr *tree = bptr_init(path, lite, size, key, value, cache, compare);
   if (tree && inject("bad-capacity")) tree->node_md[1].up++;
   return tree;
}

int checked_bptr_node_flush(struct bptr *tree, struct bptr_node *node)
{
   if (inject("false-flush")) {
      node->is_dirty = 0;
      return BPTR_E_SUCCESS;
   }
   return bptr_node_flush(tree, node);
}

struct bptr_node *checked_bptr_node_fetch(struct bptr *tree, bptr_node_t index)
{
   struct bptr_node *node = bptr_node_fetch(tree, index);
   if (!index && inject("wrong-index-error")) bptr_errno = BPTR_E_CACHE_FULL;
   if (node && !strcmp(Unity.CurrentTestName, "test_cache_capacity_boundaries")
       && inject("leaked-hit"))
      (void)bptr_node_fetch(tree, index);
   return node;
}
