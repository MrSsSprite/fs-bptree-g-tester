/*----------------------------- Private Includes -----------------------------*/
#include "cache.h"
#include "fixtures.h"
#include "unity.h"
#include "bptree.h"
#include "bptr_internal.h"
#include "bptr_node.h"
#include <string.h>
/*--------------------------- Private Includes END ---------------------------*/


/*---------------------------- Private Variables -----------------------------*/
static const uint32_t node_sizes[] = { 128, BPTR_NODE_BYTE_DEFAULT, 2048 };
static const struct { uint16_t key, value; } record_sizes[] =
 { { 4, 4 }, { 8, 4 }, { 4, 8 }, { 8, 16 } };
static uint16_t compare_size;
/*-------------------------- Private Variables END ---------------------------*/


/*---------------------------- Private Functions -----------------------------*/
static int layout_compare(const void *lhs, const void *rhs)
{ return memcmp(lhs, rhs, compare_size); }


static void layout_assert_geometry(struct bptr *tree, _Bool is_lite,
                                    uint32_t node_size, uint16_t key_size, uint16_t value_size)
{
   TEST_ASSERT_EQUAL_INT(is_lite, tree->is_lite);
   TEST_ASSERT_EQUAL_UINT32(node_size, tree->node_size);
   TEST_ASSERT_EQUAL_UINT16(key_size, tree->key_size);
   TEST_ASSERT_EQUAL_UINT16(value_size, tree->value_size);
}


static unsigned char layout_byte(unsigned int tag, bptr_node_t idx,
                                 size_t record, size_t byte, unsigned int field)
{ return (unsigned char)(tag + idx * 13 + record * 17 + byte * 29 + field * 101); }


static bptr_node_t layout_pointer(const struct bptr *tree, unsigned int tag,
                                  bptr_node_t idx, size_t field)
{
   uint64_t high = tree->is_lite ? UINT64_C(0x80000000) : UINT64_C(0x1234567800000000);
   return high + tag * 257 + idx * 13 + field;
}


static size_t layout_leaf_count(const struct bptr *tree)
{ return (tree->node_size - 64) / (tree->key_size + tree->value_size); }


static size_t layout_branch_count(const struct bptr *tree)
{
   size_t width = tree->is_lite ? 4 : 8;
   return (tree->node_size - 64 - width) / (tree->key_size + width);
}


static void layout_write(struct bptr *tree, struct bptr_node *node, unsigned int tag,
                          _Bool branch)
{
   size_t count = branch ? layout_branch_count(tree) : layout_leaf_count(tree);

   TEST_ASSERT_EQUAL_INT(!branch, node->is_leaf);
   TEST_ASSERT_EQUAL_UINT64(count + 1,
                            branch ? tree->node_bound.brch.up : tree->node_bound.leaf.up);
   TEST_ASSERT_EQUAL_PTR(node->keys + count * tree->key_size, node->vals);
   node->key_count = count;
   node->parent = layout_pointer(tree, tag, node->node_idx, 0);
   node->prev = layout_pointer(tree, tag, node->node_idx, 1);
   node->next = layout_pointer(tree, tag, node->node_idx, 2);
   node->checksum = 0x8A400000u + tag;
   for (size_t record = 0; record < count; record++)
      for (size_t byte = 0; byte < tree->key_size; byte++)
         node->keys[record * tree->key_size + byte] =
            layout_byte(tag, node->node_idx, record, byte, 0);
   if (branch)
    {
      for (size_t child = 0; child <= count; child++)
       {
         uint64_t value = layout_pointer(tree, tag, node->node_idx, child + 3);
         if (tree->is_lite)
          {
            uint32_t lite_value = value;
            memcpy((char *)node->vals + child * 4, &lite_value, 4);
          }
         else
            memcpy((char *)node->vals + child * 8, &value, 8);
       }
    }
   else
      for (size_t record = 0; record < count; record++)
         for (size_t byte = 0; byte < tree->value_size; byte++)
            ((unsigned char *)node->vals)[record * tree->value_size + byte] =
               layout_byte(tag, node->node_idx, record, byte, 1);
   node->is_dirty = 1;
}


static void layout_assert(struct bptr *tree, struct bptr_node *node,
                           bptr_node_t idx, unsigned int tag, _Bool dirty, _Bool branch)
{
   size_t count = branch ? layout_branch_count(tree) : layout_leaf_count(tree);

   TEST_ASSERT_NOT_NULL_MESSAGE(node, "layout node was not found");
   TEST_ASSERT_EQUAL_UINT64(idx, node->node_idx);
   TEST_ASSERT_EQUAL_INT_MESSAGE(!branch, node->is_leaf,
                                 "reused slot retained the wrong node type");
   TEST_ASSERT_EQUAL_UINT16(branch ? 1 : 0, node->level);
   TEST_ASSERT_EQUAL_HEX16(BPTR_NODE_FLAG_VALID | (branch ? 0 : BPTR_NODE_FLAG_LEAF), node->flags);
   TEST_ASSERT_EQUAL_UINT32(count, node->key_count);
   TEST_ASSERT_EQUAL_PTR(node->keys + count * tree->key_size, node->vals);
   TEST_ASSERT_EQUAL_UINT64(layout_pointer(tree, tag, idx, 0), node->parent);
   TEST_ASSERT_EQUAL_UINT64(layout_pointer(tree, tag, idx, 1), node->prev);
   TEST_ASSERT_EQUAL_UINT64(layout_pointer(tree, tag, idx, 2), node->next);
   TEST_ASSERT_EQUAL_HEX32(0x8A400000u + tag, node->checksum);
   TEST_ASSERT_EQUAL_INT(dirty, node->is_dirty);
   for (size_t record = 0; record < count; record++)
      for (size_t byte = 0; byte < tree->key_size; byte++)
         TEST_ASSERT_EQUAL_HEX8_MESSAGE(layout_byte(tag, idx, record, byte, 0),
            (unsigned char)node->keys[record * tree->key_size + byte], "layout key byte lost");
   if (branch)
    {
      for (size_t child = 0; child <= count; child++)
       {
         uint64_t actual;
         if (tree->is_lite)
          {
            uint32_t value;
            memcpy(&value, (char *)node->vals + child * 4, 4);
            actual = value;
          }
         else
            memcpy(&actual, (char *)node->vals + child * 8, 8);
         TEST_ASSERT_EQUAL_HEX64_MESSAGE(layout_pointer(tree, tag, idx, child + 3), actual,
                                         "layout child pointer lost, truncated or reordered");
       }
    }
   else
      for (size_t record = 0; record < count; record++)
         for (size_t byte = 0; byte < tree->value_size; byte++)
            TEST_ASSERT_EQUAL_HEX8_MESSAGE(layout_byte(tag, idx, record, byte, 1),
               ((unsigned char *)node->vals)[record * tree->value_size + byte], "layout value byte lost");
}


static struct bptr_node *layout_new_node(struct bptr *tree, _Bool branch)
{
   struct bptr_node *node;
   tree->height = branch ? 1 : 0;
   node = bptr_node_new(tree, 0);
   TEST_ASSERT_NOT_NULL_MESSAGE(node, "cannot allocate layout fixture node");
   node->prev = node->next = 0;
   node->checksum = 0;
   return node;
}


static struct bptr *layout_prepare(_Bool is_lite, uint32_t node_size,
                                   uint16_t key_size, uint16_t value_size, _Bool branch)
{
   struct bptr_temp template =
    { "cache_layouts.bptr", is_lite, node_size, key_size, value_size, 2, layout_compare };
   struct bptr *tree = cache_fixture_create(&template);
   layout_assert_geometry(tree, is_lite, node_size, key_size, value_size);

   /* The branch case mixes a full branch block with full leaf neighbors. */
   for (bptr_node_t idx = 1; idx <= 3; idx++)
    {
      struct bptr_node *node = layout_new_node(tree, branch && idx == 1);
      TEST_ASSERT_EQUAL_UINT64(idx, node->node_idx);
      layout_write(tree, node, 0x17, branch && idx == 1);
      TEST_ASSERT_EQUAL_INT(BPTR_E_SUCCESS, bptr_node_flush(tree, node));
      bptr_node_unload(tree, node);
    }
   TEST_ASSERT_EQUAL_INT(BPTR_E_SUCCESS, cache_fixture_unload());
   tree = cache_fixture_load(2, layout_compare);
   layout_assert_geometry(tree, is_lite, node_size, key_size, value_size);
   return tree;
}


static void layout_run(_Bool is_lite, uint32_t node_size, uint16_t key_size,
                        uint16_t value_size, _Bool allocate, _Bool branch)
{
   struct bptr *tree;
   struct bptr_node *victim, *pinned, *hit, *replacement, *reloaded;
   size_t leaf_storage, branch_storage;
   size_t pointer_size = is_lite ? 4 : 8;

   printf("\t%s layout (%s, node=%u, key=%u, value=%u, %s)...\n",
          branch ? "Branch" : "Leaf", is_lite ? "lite" : "normal", node_size, key_size, value_size,
          allocate ? "allocate" : "fetch");
   compare_size = key_size;
   tree = layout_prepare(is_lite, node_size, key_size, value_size, branch);
   victim = bptr_node_fetch(tree, 1);
   pinned = bptr_node_fetch(tree, 2);
   TEST_ASSERT_NOT_NULL(victim);
   TEST_ASSERT_NOT_NULL(pinned);
   layout_write(tree, victim, 0xA1, branch); /* Do not flush the updated full payload. */
   hit = bptr_node_fetch(tree, 1);
   TEST_ASSERT_EQUAL_PTR(victim, hit);
   layout_assert(tree, hit, 1, 0xA1, 1, branch);
   bptr_node_unload(tree, hit);
   bptr_node_unload(tree, victim);

   replacement = allocate ? layout_new_node(tree, 0) : bptr_node_fetch(tree, 3);
   TEST_ASSERT_NOT_NULL(replacement);
   TEST_ASSERT_EQUAL_PTR_MESSAGE(victim, replacement, "layout victim was not evicted");
   TEST_ASSERT_EQUAL_UINT64(allocate ? 4 : 3, replacement->node_idx);
   layout_assert(tree, pinned, 2, 0x17, 0, 0);

   /* Poison the reused payload so stale RAM cannot satisfy the disk check.
    * Use the larger legal payload, not unused bytes at the end of a block. */
   leaf_storage = layout_leaf_count(tree) * (key_size + value_size);
   branch_storage = ((node_size - 64 - pointer_size) / (key_size + pointer_size)) *
                    (key_size + pointer_size) + pointer_size;
   memset(replacement->keys, 0, leaf_storage > branch_storage ? leaf_storage : branch_storage);
   replacement->is_dirty = 1;
   bptr_node_unload(tree, replacement);
   reloaded = bptr_node_fetch(tree, 1);
   TEST_ASSERT_EQUAL_PTR(replacement, reloaded);
   layout_assert(tree, reloaded, 1, 0xA1, 0, branch);
   bptr_node_unload(tree, reloaded);
   bptr_node_unload(tree, pinned);

   TEST_ASSERT_EQUAL_INT(BPTR_E_SUCCESS, cache_fixture_unload());
   tree = cache_fixture_load(2, layout_compare);
   layout_assert_geometry(tree, is_lite, node_size, key_size, value_size);
   reloaded = bptr_node_fetch(tree, 1);
   layout_assert(tree, reloaded, 1, 0xA1, 0, branch);
   bptr_node_unload(tree, reloaded);
   reloaded = bptr_node_fetch(tree, 2);
   layout_assert(tree, reloaded, 2, 0x17, 0, 0);
   bptr_node_unload(tree, reloaded);
   TEST_ASSERT_EQUAL_INT_MESSAGE(0, cache_fixture_discard(), "cannot clean layout fixture");
}
/*-------------------------- Private Functions END ---------------------------*/


/*----------------------------- Public Functions -----------------------------*/
void test_cache_leaf_layouts(void)
{
   for (unsigned int lite = 0; lite < 2; lite++)
      for (size_t size = 0; size < sizeof node_sizes / sizeof *node_sizes; size++)
         for (size_t record = 0; record < sizeof record_sizes / sizeof *record_sizes; record++)
            for (unsigned int allocate = 0; allocate < 2; allocate++)
               layout_run((_Bool)lite, node_sizes[size], record_sizes[record].key,
                           record_sizes[record].value, (_Bool)allocate, 0);
}


void test_cache_branch_layouts(void)
{
   for (unsigned int lite = 0; lite < 2; lite++)
      for (size_t size = 0; size < sizeof node_sizes / sizeof *node_sizes; size++)
         for (size_t record = 0; record < sizeof record_sizes / sizeof *record_sizes; record++)
            for (unsigned int allocate = 0; allocate < 2; allocate++)
               layout_run((_Bool)lite, node_sizes[size], record_sizes[record].key,
                           record_sizes[record].value, (_Bool)allocate, 1);
}
/*--------------------------- Public Functions END ---------------------------*/
