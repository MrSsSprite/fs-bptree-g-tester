/*----------------------------- Private Includes -----------------------------*/
#include "cache.h"
#include "fixtures.h"
#include "unity.h"
#include "bptree.h"
#include "bptr_internal.h"
#include "bptr_node.h"
#include "bptr_cache.h"
#include <string.h>
#include <sys/stat.h>
/*--------------------------- Private Includes END ---------------------------*/


/*---------------------------- Private Functions -----------------------------*/
static int policy_compare(const void *lhs, const void *rhs)
{
   uint32_t a, b;
   memcpy(&a, lhs, sizeof a);
   memcpy(&b, rhs, sizeof b);
   return (a > b) - (a < b);
}


static struct bptr_node *policy_new_leaf(struct bptr *tree)
{
   struct bptr_node *node;
   tree->height = 0;
   node = bptr_node_new(tree, 0);
   TEST_ASSERT_NOT_NULL_MESSAGE(node, "cannot allocate policy fixture node");
   node->prev = node->next = 0;
   node->checksum = 0;
   return node;
}


/** Three independent disk blocks allow pressure in an initially empty cache. */
static struct bptr *policy_prepare(_Bool is_lite, uint32_t node_size)
{
   struct bptr_temp template =
    { "cache_policy.bptr", is_lite, node_size,
      sizeof(uint32_t), sizeof(uint32_t), 2, policy_compare };
   struct bptr *tree = cache_fixture_create(&template);

   for (bptr_node_t idx = 1; idx <= 3; idx++)
    {
      struct bptr_node *node = policy_new_leaf(tree);
      uint32_t key = idx * 10, value = idx * 20;
      TEST_ASSERT_EQUAL_UINT64(idx, node->node_idx);
      node->key_count = 1;
      memcpy(node->keys, &key, sizeof key);
      memcpy(node->vals, &value, sizeof value);
      TEST_ASSERT_EQUAL_INT(BPTR_E_SUCCESS, bptr_node_flush(tree, node));
      bptr_node_unload(tree, node);
    }
   TEST_ASSERT_EQUAL_INT(BPTR_E_SUCCESS, cache_fixture_unload());
   return cache_fixture_load(2, policy_compare);
}


static void policy_mark(struct bptr_node *node)
{
   uint32_t key = 0xAB000000u + node->node_idx;
   uint32_t value = 0xCD000000u + node->node_idx;
   memcpy(node->keys, &key, sizeof key);
   memcpy(node->vals, &value, sizeof value);
   node->is_dirty = 1;
}


static void policy_assert_node(struct bptr_node *node, bptr_node_t idx, _Bool dirty)
{
   uint32_t key, value;
   TEST_ASSERT_NOT_NULL_MESSAGE(node, "policy node was not found");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(idx, node->node_idx, "policy node ID changed");
   TEST_ASSERT_TRUE_MESSAGE(node->is_leaf, "policy node is not a leaf");
   TEST_ASSERT_EQUAL_UINT32(1, node->key_count);
   memcpy(&key, node->keys, sizeof key);
   memcpy(&value, node->vals, sizeof value);
   TEST_ASSERT_EQUAL_HEX32_MESSAGE(0xAB000000u + idx, key, "policy node key changed");
   TEST_ASSERT_EQUAL_HEX32_MESSAGE(0xCD000000u + idx, value, "policy node value changed");
   TEST_ASSERT_EQUAL_INT_MESSAGE(dirty, node->is_dirty, "unexpected disk reload or dirty flag");
}


static void policy_assert_full(struct bptr *tree, bptr_node_t idx)
{
   bptr_errno = BPTR_E_SUCCESS;
   TEST_ASSERT_NULL_MESSAGE(bptr_node_fetch(tree, idx), "pinned cache allowed a miss");
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_CACHE_FULL, bptr_errno,
                                 "cache miss did not report pinned capacity");
}


static void policy_assert_hit(struct bptr *tree, struct bptr_node *expected,
                               bptr_node_t idx)
{
   struct bptr_node *hit = bptr_node_fetch(tree, idx);
   TEST_ASSERT_EQUAL_PTR_MESSAGE(expected, hit, "failed operation displaced a pinned node");
   policy_assert_node(hit, idx, 1);
   bptr_node_unload(tree, hit);
}


static uint64_t policy_file_size(struct bptr *tree)
{
   struct stat info;
   TEST_ASSERT_EQUAL_INT_MESSAGE(0, fstat(fileno(tree->file), &info),
                                 "cannot inspect recovery fixture size");
   TEST_ASSERT_TRUE(info.st_size >= 0);
   return (uint64_t)info.st_size;
}
/*-------------------------- Private Functions END ---------------------------*/


/*----------------------------- Public Functions -----------------------------*/
void test_cache_fifo_eviction(void)
{
   for (unsigned int lite = 0; lite < 2; lite++)
      for (unsigned int allocate = 0; allocate < 2; allocate++)
         for (size_t reverse = 0; reverse < 2; reverse++)
            for (unsigned int refresh = 0; refresh < 2; refresh++)
             {
               struct bptr *tree = policy_prepare((_Bool)lite, BPTR_NODE_BYTE_DEFAULT);
               struct bptr_node *nodes[2], *replacement, *survivor, *reloaded;
               size_t first = reverse, last = 1 - reverse;
               size_t victim = refresh ? last : first;

               printf("\tFIFO (%s, %s, first=%zu, refresh=%u)...\n",
                      lite ? "lite" : "normal", allocate ? "allocate" : "fetch",
                      first + 1, refresh);
               for (size_t i = 0; i < 2; i++)
                {
                  nodes[i] = bptr_node_fetch(tree, i + 1);
                  TEST_ASSERT_NOT_NULL(nodes[i]);
                  policy_mark(nodes[i]);
                }
               bptr_node_unload(tree, nodes[first]);
               bptr_node_unload(tree, nodes[last]);
               if (refresh)
                {
                  struct bptr_node *hit = bptr_node_fetch(tree, first + 1);
                  TEST_ASSERT_EQUAL_PTR(nodes[first], hit);
                  policy_assert_node(hit, first + 1, 1);
                  bptr_node_unload(tree, hit); /* Newly released node joins the tail. */
                }

               replacement = allocate ? policy_new_leaf(tree) : bptr_node_fetch(tree, 3);
               TEST_ASSERT_NOT_NULL(replacement);
               TEST_ASSERT_EQUAL_PTR_MESSAGE(nodes[victim], replacement,
                                             "FIFO did not evict the oldest released node");
               TEST_ASSERT_EQUAL_UINT64(allocate ? 4 : 3, replacement->node_idx);

               survivor = bptr_node_fetch(tree, 2 - victim);
               TEST_ASSERT_EQUAL_PTR_MESSAGE(nodes[1 - victim], survivor,
                                             "FIFO evicted the newer released node");
               policy_assert_node(survivor, 2 - victim, 1);
               policy_assert_full(tree, victim + 1); /* The victim is disk-only. */
               bptr_node_unload(tree, replacement);

               reloaded = bptr_node_fetch(tree, victim + 1);
               TEST_ASSERT_EQUAL_PTR(replacement, reloaded);
               policy_assert_node(reloaded, victim + 1, 0);
               bptr_node_unload(tree, reloaded);
               bptr_node_unload(tree, survivor);
               TEST_ASSERT_EQUAL_INT_MESSAGE(0, cache_fixture_discard(),
                                             "cannot clean FIFO fixture");
             }
}


void test_cache_reference_counting(void)
{
   for (unsigned int lite = 0; lite < 2; lite++)
      for (unsigned int allocate = 0; allocate < 2; allocate++)
         for (size_t count = 2; count <= 3; count++)
          {
            struct bptr *tree = policy_prepare((_Bool)lite, BPTR_NODE_BYTE_DEFAULT);
            struct bptr_node *aliases[3], *other, *replacement, *hit, *reloaded;

            printf("\tReferences (%s, %s, %zu aliases)...\n",
                   lite ? "lite" : "normal", allocate ? "allocate" : "fetch", count);
            aliases[0] = bptr_node_fetch(tree, 1);
            other = bptr_node_fetch(tree, 2);
            TEST_ASSERT_NOT_NULL(aliases[0]);
            TEST_ASSERT_NOT_NULL(other);
            policy_mark(aliases[0]);
            policy_mark(other);
            for (size_t i = 1; i < count; i++)
             {
               aliases[i] = bptr_node_fetch(tree, 1);
               TEST_ASSERT_EQUAL_PTR_MESSAGE(aliases[0], aliases[i],
                                             "active fetch did not return a shared node");
             }

            for (size_t i = 0; i + 1 < count; i++)
             {
               bptr_node_unload(tree, aliases[i]);
               policy_assert_full(tree, 3); /* A still has at least one caller. */
               policy_assert_node(aliases[count - 1], 1, 1);
               policy_assert_node(other, 2, 1);

               /* Cache hits must still work with no free or evictable slots. */
               hit = bptr_node_fetch(tree, 1);
               TEST_ASSERT_EQUAL_PTR(aliases[count - 1], hit);
               bptr_node_unload(tree, hit);
             }

            /* Churn B's slot while the last alias continues to protect A. */
            bptr_node_unload(tree, other);
            replacement = allocate ? policy_new_leaf(tree) : bptr_node_fetch(tree, 3);
            TEST_ASSERT_NOT_NULL(replacement);
            TEST_ASSERT_EQUAL_PTR_MESSAGE(other, replacement,
                                          "pressure evicted a node with a retained alias");
            TEST_ASSERT_EQUAL_UINT64(allocate ? 4 : 3, replacement->node_idx);
            policy_assert_node(aliases[count - 1], 1, 1);

            /* Only the final release may make A's slot available again. */
            bptr_node_unload(tree, aliases[count - 1]);
            other = bptr_node_fetch(tree, 2);
            TEST_ASSERT_NOT_NULL_MESSAGE(other, "final release did not make A evictable");
            TEST_ASSERT_EQUAL_PTR(aliases[0], other);
            policy_assert_node(other, 2, 0);
            policy_assert_full(tree, 1);

            bptr_node_unload(tree, other);
            reloaded = bptr_node_fetch(tree, 1);
            TEST_ASSERT_EQUAL_PTR(other, reloaded);
            policy_assert_node(reloaded, 1, 0);
            bptr_node_unload(tree, reloaded);
            bptr_node_unload(tree, replacement);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, cache_fixture_discard(),
                                          "cannot clean reference-count fixture");
          }
}


void test_cache_full_recovery(void)
{
   const uint32_t sizes[] = { 128, BPTR_NODE_BYTE_DEFAULT, 2048 };

   for (unsigned int lite = 0; lite < 2; lite++)
      for (size_t size = 0; size < sizeof sizes / sizeof *sizes; size++)
         for (unsigned int allocate = 0; allocate < 2; allocate++)
          {
            struct bptr *tree = policy_prepare((_Bool)lite, sizes[size]);
            struct bptr_node *first, *second, *replacement, *reloaded, *hit;
            bptr_node_t root = tree->root_idx;
            uint_fast32_t height = tree->height;
            uint64_t node_count = tree->node_cnt, record_count = tree->record_cnt;
            uint64_t initial_size = policy_file_size(tree);

            printf("\tFull recovery (%s, node=%u, %s)...\n",
                   lite ? "lite" : "normal", sizes[size], allocate ? "allocate" : "fetch");
            TEST_ASSERT_EQUAL_UINT64((uint64_t)4 * sizes[size], initial_size);
            TEST_ASSERT_EQUAL_UINT64(0, tree->free_list.cnt);
            first = bptr_node_fetch(tree, 1);
            second = bptr_node_fetch(tree, 2);
            TEST_ASSERT_NOT_NULL(first);
            TEST_ASSERT_NOT_NULL(second);
            policy_mark(first);
            policy_mark(second);

            for (unsigned int attempt = 0; attempt < 3; attempt++)
             {
               bptr_errno = BPTR_E_SUCCESS;
               replacement = allocate ? bptr_node_new(tree, 0) : bptr_node_fetch(tree, 3);
               TEST_ASSERT_NULL_MESSAGE(replacement, "full pinned cache unexpectedly succeeded");
               TEST_ASSERT_EQUAL_INT(BPTR_E_CACHE_FULL, bptr_errno);
               TEST_ASSERT_EQUAL_UINT64(root, tree->root_idx);
               TEST_ASSERT_EQUAL_UINT32(height, tree->height);
               TEST_ASSERT_EQUAL_UINT64(node_count, tree->node_cnt);
               TEST_ASSERT_EQUAL_UINT64(record_count, tree->record_cnt);
               TEST_ASSERT_EQUAL_UINT64(allocate ? 1 : 0, tree->free_list.cnt);
               TEST_ASSERT_EQUAL_UINT64(allocate ? 4 : 0, tree->free_list.head);
               TEST_ASSERT_EQUAL_UINT64_MESSAGE(initial_size + (allocate ? sizes[size] : 0),
                                                policy_file_size(tree),
                                                "repeated failure leaked a file reservation");
               policy_assert_hit(tree, first, 1);
               policy_assert_hit(tree, second, 2);
             }

            /* Retry without reopening: only the released slot may be reused. */
            bptr_node_unload(tree, first);
            replacement = allocate ? bptr_node_new(tree, 0) : bptr_node_fetch(tree, 3);
            TEST_ASSERT_NOT_NULL_MESSAGE(replacement, "cache did not recover after release");
            TEST_ASSERT_EQUAL_PTR(first, replacement);
            TEST_ASSERT_EQUAL_UINT64_MESSAGE(allocate ? 4 : 3, replacement->node_idx,
                                             "recovery did not reuse the reserved file slot");
            TEST_ASSERT_EQUAL_UINT64(0, tree->free_list.cnt);
            TEST_ASSERT_EQUAL_UINT64(0, tree->free_list.head);
            TEST_ASSERT_EQUAL_UINT64(initial_size + (allocate ? sizes[size] : 0),
                                     policy_file_size(tree));
            TEST_ASSERT_EQUAL_UINT32(height + allocate, tree->height);
            if (allocate)
             {
               uint64_t child = 0;
               TEST_ASSERT_EQUAL_UINT16(height, replacement->level);
               TEST_ASSERT_FALSE(replacement->is_leaf);
               replacement->prev = replacement->next = 0;
               replacement->checksum = 0;
               memcpy(replacement->vals, &child, lite ? 4 : 8);
             }
            policy_assert_hit(tree, second, 2);
            bptr_node_unload(tree, replacement);
            reloaded = bptr_node_fetch(tree, 1);
            TEST_ASSERT_EQUAL_PTR(replacement, reloaded);
            policy_assert_node(reloaded, 1, 0);
            policy_assert_full(tree, 3);
            bptr_node_unload(tree, reloaded);
            bptr_node_unload(tree, second);

            /* Both slots must still support independent pinned residents. */
            hit = bptr_node_fetch(tree, 3);
            TEST_ASSERT_NOT_NULL(hit);
            policy_mark(hit);
            reloaded = bptr_node_fetch(tree, 1);
            policy_assert_node(reloaded, 1, 0);
            policy_assert_node(hit, 3, 1);
            bptr_node_unload(tree, reloaded);
            bptr_node_unload(tree, hit);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, cache_fixture_discard(),
                                          "cannot clean cache-full recovery fixture");
          }
}
/*--------------------------- Public Functions END ---------------------------*/
