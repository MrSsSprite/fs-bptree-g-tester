#include "fault.h"
#include "bptr_static.h"

bptr_node_t checked_bptr_node_split(struct bptr *tree, struct bptr_node *leaf,
                                   const void *key, const void *value)
{
   /* Store the damaged input too. A verifier using the post-call value
    * as its expectation would accept this. */
   if (inject("caller-value")) *(unsigned char *)(uintptr_t)value ^= 1;
   bptr_node_t index = bptr_node_split(tree, leaf, key, value);
   if (!index) {
      if (leaf->key_count == 6 && inject("accepted-duplicate")) return 1;
      if (inject("rejection-error")) bptr_errno = BPTR_E_CACHE_FULL;
      if (inject("rejection-damage"))
         *(unsigned char *)bptr_leaf_vali(tree, leaf, 0) ^= 1;
      return 0;
   }

   if (inject("sibling")) return leaf->node_idx;
   if (inject("occupancy")) leaf->key_count--;
   if (inject("live-value")) *(unsigned char *)bptr_leaf_vali(tree, leaf, 0) ^= 1;
   if (inject("broken-link")) {
      struct bptr_node *right = bptr_node_fetch(tree, index);
      if (!right) exit(97);
      right->next = index;
      bptr_node_unload(tree, right);
   }
   if (inject("wrong-height")) tree->height++;
   return index;
}
