#ifndef TEST_NODE_LAYOUT_H
#define TEST_NODE_LAYOUT_H

#include "bptr_internal.h"
#include "bptr_node.h"
#include <stddef.h>
#include <stdint.h>

/* Derive capacities from FORMAT.md. The in-memory ranges have exclusive
 * bounds. Values must be aligned and cannot overlap even a full key array.
 * No specific amount of padding is required. */
static inline const char *test_node_layout(const struct bptr *tree,
                                         size_t *leaf, size_t *branch)
{
   size_t ptr = tree->is_lite ? 4 : 8;
   size_t key = tree->key_size, value = tree->value_size;
   if (!key || !value || tree->node_size < 64 + ptr ||
       tree->node_size > UINT32_MAX)
      return "impossible node geometry";

   *leaf = (tree->node_size - 64) / (key + value);
   *branch = (tree->node_size - 64 - ptr) / (key + ptr);
   if (*leaf < 1 || *branch < 2) return "insufficient node capacity";

   for (size_t i = 0; i < 2; ++i) {
      size_t capacity = i ? *leaf : *branch;
      size_t min = i ? (*leaf + 1) / 2 : *branch / 2;
      size_t alignment = i ? _Alignof(max_align_t) :
         (tree->is_lite ? _Alignof(uint32_t) : _Alignof(uint64_t));
      if (tree->node_md[i].low != min - 1 || tree->node_md[i].up != capacity + 1)
         return i ? "leaf node_md bounds" : "branch node_md bounds";
      size_t off = tree->node_md[i].vals_off;
      if (off < offsetof(struct bptr_node, keys) + capacity * key || off % alignment)
         return i ? "leaf node_md storage" : "branch node_md storage";
   }
   return NULL;
}
#endif
