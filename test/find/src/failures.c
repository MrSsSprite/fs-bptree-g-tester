/*----------------------------- Private Includes -----------------------------*/
#include "find.h"
#include "progress.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
/*--------------------------- Private Includes END ----------------------------*/


/*----------------------------- Private Structs ------------------------------*/
struct find_nodes
{
   bptr_node_t root, first, second;
};
/*--------------------------- Private Structs END ----------------------------*/


/*---------------------------- Private Functions -----------------------------*/
static void release_ref(unsigned int slot)
{
   bptr_node_unload(find_state.tree, find_state.refs[slot]);
   find_state.refs[slot] = NULL;
}


/** Track the reference before asserting, including an unexpected result. */
static void pin_node(bptr_node_t index, unsigned int slot)
{
   find_require(find_state.refs[slot] == NULL, "pin slot %u already occupied", slot);
   find_state.refs[slot] = bptr_node_fetch(find_state.tree, index);
   find_require(find_state.refs[slot] != NULL,
                "pin node %" PRIuFAST64 ": fetch failed (bptr_errno=%d); "
                "possible leaked search reference", index, bptr_errno);
   find_require(find_state.refs[slot]->node_idx == index,
                "pin node %" PRIuFAST64 ": got node %" PRIuFAST64,
                index, find_state.refs[slot]->node_idx);
}


/** Find the first leaves through child zero and sibling links, independently
 * of bptr_find and bptr_find_node. Do not retain traversal references. */
static struct find_nodes collect_nodes(void)
{
   struct find_nodes nodes = { .root = find_state.tree->root_idx };
   bptr_node_t index = nodes.root;
   uint32_t levels = 0;

   for (;;)
    {
      pin_node(index, 0);
      struct bptr_node *node = find_state.refs[0];
      find_require(++levels <= find_state.tree->height,
                   "child-zero traversal exceeded tree height");
      if (node->is_leaf)
       {
         nodes.first = node->node_idx;
         nodes.second = node->next;
         find_require(node->key_count > 0, "first leaf is empty");
         release_ref(0);
         break;
       }
      index = _node_brch_vals_get(find_state.tree, node, 0);
      find_require(index != 0, "child-zero traversal found a null child");
      release_ref(0);
    }
   find_require((nodes.root == nodes.first) == (nodes.second == 0),
                "root/leaf-chain geometry is inconsistent");
   if (nodes.second != 0)
    {
      pin_node(nodes.second, 0);
      find_require(find_state.refs[0]->is_leaf &&
                   find_state.refs[0]->prev == nodes.first,
                   "second leaf does not link back to first leaf");
      release_ref(0);
    }
   return nodes;
}


/** The first pair excludes the query leaf; the second excludes ancestors.
 * Releasing each pair must leave both minimum-cache slots reusable. */
static void require_reusable(const struct find_nodes *nodes)
{
   pin_node(nodes->root, 1);
   pin_node(nodes->second, 2);
   release_ref(1);
   release_ref(2);
   pin_node(nodes->first, 1);
   pin_node(nodes->second, 2);
   release_ref(1);
   release_ref(2);
}


/** Truncate a closed owned copy, retaining the complete header for cold load. */
static void truncate_before(bptr_node_t index, uint_fast32_t node_size)
{
   uintmax_t bytes;
   off_t length;

   find_require(index > 0 && node_size > 0 && index <= UINTMAX_MAX / node_size,
                "truncate node %" PRIuFAST64 ": invalid file offset", index);
   bytes = (uintmax_t)index * node_size;
   length = (off_t)bytes;
   find_require(length >= 0 && (uintmax_t)length == bytes,
                "truncate node %" PRIuFAST64 ": offset is not representable", index);
   find_require(truncate(find_state.path, length) == 0,
                "truncate %s at node %" PRIuFAST64 ": %s",
                find_state.path, index, strerror(errno));
}
/*-------------------------- Private Functions END ---------------------------*/


/*----------------------------- Public Functions -----------------------------*/
void test_find_release(void)
{
   unsigned int scenarios = 0;
   struct find_nodes nodes;
   int64_t first;

   find_prepare();
   nodes = collect_nodes();
   first = find_key(0);
   find_reopen();
   find_check(first, BPTR_E_SUCCESS, "release after hit");
   if (nodes.second != 0)
    {
      require_reusable(&nodes);
      scenarios++;
    }
   /* Generated values are doubled int64_t keys, so the first key always has
    * room below it. This miss routes to the same leaf as the successful hit. */
   find_require(first > INT64_MIN, "first key has no representable lower miss");
   find_check(first - 1, BPTR_E_NOT_FOUND, "release after miss");
   if (nodes.second != 0)
    {
      require_reusable(&nodes);
      scenarios++;
    }
   find_finish();
   progress_done("    release %s: PASS (%u scenarios)",
                  find_template->path, scenarios);
}


void test_find_cache_failures(void)
{
   unsigned int scenarios = 0;
   struct find_nodes nodes;
   int64_t first;

   find_prepare();
   nodes = collect_nodes();
   first = find_key(0);
   find_reopen();
   if (nodes.second != 0)
    {
      /* Neither pinned leaf is the root: the initial fetch cannot evict. */
      pin_node(nodes.first, 1);
      pin_node(nodes.second, 2);
      find_check(first, BPTR_E_CACHE_FULL, "root cache fetch");
      release_ref(1);
      release_ref(2);
      find_check(first, BPTR_E_SUCCESS, "root cache recovery");
      scenarios++;

      find_reopen();
      /* Root fetch succeeds through the external alias, but the next fetch
       * is blocked by that alias and an unrelated leaf in the other slot. */
      pin_node(nodes.root, 1);
      pin_node(nodes.second, 2);
      find_check(first, BPTR_E_CACHE_FULL, "descendant cache fetch");
      release_ref(1);
      release_ref(2);
      find_check(first, BPTR_E_SUCCESS, "descendant cache recovery");
      scenarios++;

      /* Keep this handle: reopening would hide a leaked error-path reference. */
      require_reusable(&nodes);
      scenarios++;
    }
   find_finish();
   progress_done("    cache failures %s: PASS (%u scenarios)",
                  find_template->path, scenarios);
}


void test_find_io_failures(void)
{
   unsigned int scenarios = 1;
   struct find_nodes nodes;
   uint_fast32_t node_size;
   int64_t key;

   find_prepare();
   nodes = collect_nodes();
   node_size = find_state.tree->node_size;
   key = find_key(0);
   find_close();
   truncate_before(nodes.root, node_size);
   find_reopen();
   find_check(key, BPTR_E_FACCESS, "truncated root fetch");
   find_discard();

   if (nodes.second != 0)
    {
      bptr_node_t index, last = 0;
      uint64_t visited = 0;

      find_prepare();
      nodes = collect_nodes();
      /* Walk the independent sibling chain to choose the last leaf. A block
       * after the root lets that root load before a descendant read fails. */
      for (index = nodes.first; index != 0;)
       {
         pin_node(index, 0);
         find_require(find_state.refs[0]->is_leaf &&
                      ++visited <= find_state.tree->node_cnt,
                      "invalid or cyclic leaf chain in read-failure setup");
         last = index;
         index = find_state.refs[0]->next;
         release_ref(0);
       }
      find_require(last > nodes.root,
                   "last leaf %" PRIuFAST64 " must follow root %" PRIuFAST64
                   " for descendant truncation", last, nodes.root);
      node_size = find_state.tree->node_size;
      key = find_key(find_state.records - 1);
      find_close();
      truncate_before(last, node_size);
      find_reopen();
      find_check(key, BPTR_E_FACCESS, "truncated descendant fetch");
      find_discard();
      scenarios++;
    }
   progress_done("    io failures %s: PASS (%u scenarios)",
                  find_template->path, scenarios);
}
/*--------------------------- Public Functions END ---------------------------*/
