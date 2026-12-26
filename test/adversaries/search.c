#include "fault.h"
#include "search.h"
#include "unity.h"

static struct bptr_node *extra;
static int closed;

struct bptr_find_res checked_bptr_find_node(struct bptr *tree, const void *key)
{
   struct bptr_find_res result = bptr_find_node(tree, key);
   if (!result.node) {
      if (bptr_errno == BPTR_E_FACCESS && inject("wrong-read-error"))
         bptr_errno = BPTR_E_EMPTY_TREE;
      return result;
   }
   if (result.is_found && inject("wrong-value"))
      *(unsigned char *)bptr_leaf_vali(tree, result.node, result.idx) ^= 1;
   if (!result.is_found && result.idx == result.node->key_count &&
       inject("miss-boundary")) result.idx = 0;
   if (!result.is_found && inject("query-write"))
      *(unsigned char *)(uintptr_t)key ^= 1;
   if (!result.is_found && !strcmp(Unity.CurrentTestName, "test_search_ownership")
       && inject("miss-leak")) {
      extra = bptr_node_fetch(tree, result.node->node_idx);
      if (!extra) exit(97);
   }
   return result;
}

int checked_bptr_unload(struct bptr *tree)
{
   /* Fail safely if the harness retries a terminal close failure. */
   if (closed && !strcmp(Unity.CurrentTestName, "test_search_empty")) exit(97);
   if (extra) {
      bptr_node_unload(tree, extra);
      extra = NULL;
   }
   int status = bptr_unload(tree);
   if (!status && inject("close-stale-error")) {
      closed = 1;
      bptr_errno = BPTR_E_EMPTY_TREE;
      return BPTR_E_FCLOSE;
   }
   return status;
}
