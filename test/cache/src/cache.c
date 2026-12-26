/*----------------------------- Private Includes -----------------------------*/
#include "cache.h"
#include "unity.h"
#include "bptree.h"
#include "bptr_internal.h"
#include "bptr_node.h"
#include "bptr_cache.h"
#include "test_bptr_temp.h"
#include "test_bptr_setup.h"
#include "node_layout.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
/*--------------------------- Private Includes END ---------------------------*/


/*---------------------- Private Function Declarations -----------------------*/
static int cmp_u32_local(const void *lhs, const void *rhs);
static void bptr_cleanup_file(const char *fnm);
static void assert_node_md_matches(const struct bptr *bptr);
static void assert_node_aligned(const struct bptr_node *node);
static void check_branch_persistence(_Bool is_lite, const char *fnm);
/*-------------------- Private Function Declarations END ---------------------*/


/*----------------------------- Public Functions -----------------------------*/
void test_cache_init(void)
{
   struct bptr_temp *temp_matrix[] =
    { lite_temps, norm_temps, };
   size_t temp_matrix_sz[] =
    { lite_temps_sz, norm_temps_sz, };
   const char *mes[sizeof(temp_matrix)/sizeof(*temp_matrix)] =
    { "\tLite Templates:", "\tNorm Templates:" };

   // Initialize Tree — verify cache is allocated and node_md is populated
   puts("Cache Initialization:");
   for (size_t ti = 0; ti < sizeof(temp_matrix)/sizeof(*temp_matrix); ti++)
    {
      struct bptr_temp *temp_it = temp_matrix[ti];
      struct bptr *bptr;
      puts(mes[ti]);
      for (size_t i = 0; i < temp_matrix_sz[ti]; i++)
       {
         printf("\t\tStarting Test: %s...", temp_it[i].fnm);
         bptr = _bptr_create(temp_it + i);
         TEST_ASSERT_NOT_NULL_MESSAGE(bptr->cache,
                                      "cache not allocated");
         assert_node_md_matches(bptr);
         TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                       "bptr_unload failure");
         bptr_cleanup_file(temp_it[i].fnm);
         puts("Succeeded.");
       }
    }
}


void test_cache_node_lifecycle(void)
{
   struct bptr_temp template =
    { "cache_lifecycle.bptr", 1, BPTR_NODE_BYTE_DEFAULT,
      sizeof(uint32_t), sizeof(uint32_t), 4, cmp_u32_local };
   struct bptr_node *node, *node2;
   struct bptr *bptr;
   bptr_node_t node_idx;

   puts("\tNode Lifecycle (create→release→fetch→release):");

   // Create tree with small cache (4 slots)
   printf("\t\tCreating tree...");
   bptr = _bptr_create(&template);
   TEST_ASSERT_NOT_NULL(bptr->cache);
   assert_node_md_matches(bptr);
   puts("done.");

   // Create root node
   printf("\t\tCreating root node...");
   node = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL_MESSAGE(node, "bptr_node_new returned NULL");
   assert_node_aligned(node);
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, node->level,
                                    "root node should be at level 0 (leaf)");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(BPTR_NODE_FLAG_VALID, node->flags,
                                    "new node flags should have only BPTR_NODE_FLAG_VALID set");
   TEST_ASSERT_NOT_EQUAL_UINT64_MESSAGE(0, node->node_idx,
                                        "node_idx should be allocated (non-zero)");
   TEST_ASSERT_EQUAL_PTR_MESSAGE(bptr_leaf_vali(bptr, node, 0),
                                 bptr_node_vals(bptr, node),
                                 "bptr_node_vals must match bptr_leaf_vali(0) for leaf");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(
      0, (uint64_t)((uintptr_t)bptr_node_vals(bptr, node) % _Alignof(max_align_t)),
      "leaf vals area must be aligned to max_align_t");
   node_idx = node->node_idx;
   puts("done.");

   // Release node (refcount drops 2→1, node becomes INACTIVE)
   printf("\t\tReleasing node...");
   bptr_node_unload(bptr, node);
   puts("done.");

   // Re-fetch same node — should be a cache HIT (same pointer)
   printf("\t\tRe-fetching node (expect cache HIT)...");
   node2 = bptr_node_fetch(bptr, node_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(node2, "cache HIT: node should still be in cache");
   TEST_ASSERT_EQUAL_PTR_MESSAGE(node, node2,
                                 "cache HIT: fetched pointer must match original");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(node_idx, node2->node_idx,
                                    "node_idx should be preserved");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, node2->level,
                                    "level should be preserved");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(BPTR_NODE_FLAG_VALID, node2->flags,
                                    "flags should be preserved");
   puts("done.");

   // Release again
   printf("\t\tFinal release...");
   bptr_node_unload(bptr, node2);
   puts("done.");

   // Cleanup
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                 "bptr_unload failure");
   bptr_cleanup_file(template.fnm);
   puts("\tNode Lifecycle Test: Succeeded.");
}


void test_cache_data_persistence(void)
{
   /* key_size=4, value_size=8, node_size=512 yields non-zero alignment padding
    * between leaf keys[] and vals_off, exercising aligned inline value access. */
   struct bptr_temp template =
    { "cache_data_persist.bptr", 1, BPTR_NODE_BYTE_DEFAULT,
      sizeof(uint32_t), sizeof(uint64_t), 2, cmp_u32_local };
   struct bptr_node *node_a, *parent, *node_b;
   struct bptr *bptr;
   const uint32_t a_keys[2] = { 0xDEADBEEFu, 0xFEEDFACEu };
   const uint64_t a_vals[2] = { 0x1122334455667788ULL, 0xCAFEBABE01020304ULL };
   const uint32_t p_key = 0x55555555u;
   const bptr_node_t p_children[2] = { 101u, 202u };
   const uint32_t b_key = 0x13572468u;
   const uint64_t b_val = 0xA5A5A5A55A5A5A5AULL;
   uint32_t recovered_key;
   uint64_t recovered_val;
   bptr_node_t a_idx, p_idx, b_idx;

   puts("\tData Persistence (write→flush/dirty-evict→reload):");

   // Create tree with cache_cap=2
   printf("\t\tCreating tree...");
   bptr = _bptr_create(&template);
   assert_node_md_matches(bptr);
   puts("done.");

   // Create root leaf node A (height 0 -> level 0, height becomes 1)
   printf("\t\tCreating leaf node A...");
   node_a = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(node_a);
   assert_node_aligned(node_a);
   TEST_ASSERT_EQUAL_UINT16(0, node_a->level);
   TEST_ASSERT_EQUAL_UINT16(BPTR_NODE_FLAG_VALID, node_a->flags);
   a_idx = node_a->node_idx;
   puts("done.");

   // Write test keys and values into node A
   printf("\t\tWriting leaf keys and values to node A...");
   for (size_t i = 0; i < 2; i++)
    {
      memcpy(node_a->keys + i * bptr->key_size, &a_keys[i], sizeof(a_keys[i]));
      memcpy(bptr_leaf_vali(bptr, node_a, i), &a_vals[i], sizeof(a_vals[i]));
    }
   node_a->key_count = 2;
   node_a->is_dirty = 1;
   puts("done.");

   // Flush A (persist to disk, is_dirty cleared)
   printf("\t\tFlushing node A...");
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_node_flush(bptr, node_a),
                                 "flush node A failed");
   TEST_ASSERT_FALSE_MESSAGE(node_a->is_dirty,
                             "is_dirty should be cleared after flush");
   /* Read before eviction or close can repair an omitted write. Check the
    * packed payload independently of the library's in-memory offsets. */
   {
      char path[256];
      _bptr_path(path, sizeof path, template.fnm);
      FILE *file = fopen(path, "rb");
      TEST_ASSERT_NOT_NULL(file);
      unsigned char payload[sizeof a_keys + sizeof a_vals];
      int read_ok = fseek(file, (long)(a_idx * template.node_sz + 64), SEEK_SET) == 0 &&
                    fread(payload, 1, sizeof payload, file) == sizeof payload;
      TEST_ASSERT_EQUAL_INT(0, fclose(file));
      TEST_ASSERT_TRUE_MESSAGE(read_ok, "explicit flush did not write the payload");
      TEST_ASSERT_EQUAL_MEMORY_MESSAGE(a_keys, payload, sizeof a_keys,
                                       "explicit flush keys");
      TEST_ASSERT_EQUAL_MEMORY_MESSAGE(a_vals, payload + sizeof a_keys, sizeof a_vals,
                                       "explicit flush values");
   }
   puts("done.");

   // Release A (refcount 2→1, INACTIVE, oldest in eviction queue)
   printf("\t\tReleasing node A (now INACTIVE, oldest in eviction queue)...");
   bptr_node_unload(bptr, node_a);
   puts("done.");

   // Create branch node P (height 1 -> level 1) and leave it dirty for auto-flush on eviction
   printf("\t\tCreating dirty branch node P (level 1)...");
   parent = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(parent);
   assert_node_aligned(parent);
   TEST_ASSERT_EQUAL_UINT16(1, parent->level);
   TEST_ASSERT_EQUAL_UINT16(BPTR_NODE_FLAG_VALID, parent->flags);
   p_idx = parent->node_idx;
   memcpy(parent->keys, &p_key, sizeof(p_key));
   bptr_brch_vals(bptr, parent, BPTR_LITE_PTR_TYPE)[0] =
      (BPTR_LITE_PTR_TYPE)p_children[0];
   bptr_brch_vals(bptr, parent, BPTR_LITE_PTR_TYPE)[1] =
      (BPTR_LITE_PTR_TYPE)p_children[1];
   parent->key_count = 1;
   parent->is_dirty = 1;
   puts("done.");

   // Release P (INACTIVE, queue: A(oldest) → P(newest))
   printf("\t\tReleasing branch node P...");
   bptr_node_unload(bptr, parent);
   puts("done.");

   // Create child leaf B under P — fetches cached P, then evicts clean A
   printf("\t\tCreating dirty leaf node B under P (triggers eviction of clean A)...");
   node_b = bptr_node_new(bptr, p_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(node_b,
                                "should succeed: A was evicted to free slot");
   assert_node_aligned(node_b);
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, node_b->level,
                                    "child of level-1 parent must be level 0 (leaf)");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(BPTR_NODE_FLAG_VALID, node_b->flags,
                                    "child leaf flags should be BPTR_NODE_FLAG_VALID");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(p_idx, node_b->parent,
                                    "child leaf parent should match p_idx");
   b_idx = node_b->node_idx;
   memcpy(node_b->keys, &b_key, sizeof(b_key));
   memcpy(bptr_leaf_vali(bptr, node_b, 0), &b_val, sizeof(b_val));
   node_b->key_count = 1;
   node_b->is_dirty = 1;
   puts("done.");

   // Release B (refcount 2→1, queue: P(oldest) → B(newest))
   printf("\t\tReleasing leaf node B...");
   bptr_node_unload(bptr, node_b);
   puts("done.");

   // Re-fetch A from disk — cache miss → evicts & auto-flushes dirty branch P + loads A
   printf("\t\tRe-fetching evicted leaf A (expect cache MISS, evicts dirty P)...");
   node_a = bptr_node_fetch(bptr, a_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(node_a,
                                "node A should be loadable from disk after eviction");
   assert_node_aligned(node_a);
   puts("done.");

   // Verify restored data for A
   printf("\t\tVerifying recovered data for leaf A...");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, node_a->level, "node A level should be 0");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(BPTR_NODE_FLAG_VALID, node_a->flags,
                                    "node A flags should be BPTR_NODE_FLAG_VALID");
   TEST_ASSERT_EQUAL_UINT32_MESSAGE(2, node_a->key_count,
                                    "key_count should be 2");
   for (size_t i = 0; i < 2; i++)
    {
      memcpy(&recovered_key, node_a->keys + i * bptr->key_size, sizeof(recovered_key));
      TEST_ASSERT_EQUAL_HEX32_MESSAGE(a_keys[i], recovered_key,
                                      "recovered key should match original");
      memcpy(&recovered_val, bptr_leaf_vali(bptr, node_a, i), sizeof(recovered_val));
      TEST_ASSERT_EQUAL_HEX64_MESSAGE(a_vals[i], recovered_val,
                                      "recovered value should match original");
    }
   TEST_ASSERT_FALSE_MESSAGE(node_a->is_dirty,
                             "loaded node A should not be dirty");
   bptr_node_unload(bptr, node_a);
   puts("done.");

   // Re-fetch P from disk — cache miss → evicts & auto-flushes dirty leaf B + loads P
   printf("\t\tRe-fetching evicted dirty branch P (evicts dirty leaf B)...");
   parent = bptr_node_fetch(bptr, p_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(parent,
                                "branch P should be loadable from disk after dirty eviction");
   assert_node_aligned(parent);
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(1, parent->level, "branch P level should be 1");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(BPTR_NODE_FLAG_VALID, parent->flags,
                                    "branch P flags should be BPTR_NODE_FLAG_VALID");
   TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, parent->key_count,
                                    "branch P key_count should be 1");
   memcpy(&recovered_key, parent->keys, sizeof(recovered_key));
   TEST_ASSERT_EQUAL_HEX32_MESSAGE(p_key, recovered_key,
                                   "recovered branch P key should match original");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(p_children[0], _node_brch_vals_get(bptr, parent, 0),
                                    "branch P child[0] should match original");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(p_children[1], _node_brch_vals_get(bptr, parent, 1),
                                    "branch P child[1] should match original");
   TEST_ASSERT_FALSE_MESSAGE(parent->is_dirty,
                             "loaded branch P should not be dirty");
   bptr_node_unload(bptr, parent);
   puts("done.");

   // Re-fetch B from disk — verifies dirty eviction flushed both key and aligned leaf value
   printf("\t\tRe-fetching evicted dirty leaf B...");
   node_b = bptr_node_fetch(bptr, b_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(node_b,
                                "leaf B should be loadable from disk after dirty eviction");
   assert_node_aligned(node_b);
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, node_b->level, "leaf B level should be 0");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(BPTR_NODE_FLAG_VALID, node_b->flags,
                                    "leaf B flags should be BPTR_NODE_FLAG_VALID");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(p_idx, node_b->parent,
                                    "leaf B parent should be preserved");
   TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, node_b->key_count,
                                    "leaf B key_count should be 1");
   memcpy(&recovered_key, node_b->keys, sizeof(recovered_key));
   TEST_ASSERT_EQUAL_HEX32_MESSAGE(b_key, recovered_key,
                                   "recovered leaf B key should match original");
   memcpy(&recovered_val, bptr_leaf_vali(bptr, node_b, 0), sizeof(recovered_val));
   TEST_ASSERT_EQUAL_HEX64_MESSAGE(b_val, recovered_val,
                                   "recovered leaf B value should match original");
   TEST_ASSERT_FALSE_MESSAGE(node_b->is_dirty,
                             "loaded leaf B should not be dirty");
   bptr_node_unload(bptr, node_b);
   puts("done.");

   // Cleanup leaf+dirty-eviction test
   printf("\t\tCleaning up leaf persistence test...");
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                 "bptr_unload failure");
   bptr_cleanup_file(template.fnm);
   puts("done.");

   // Branch node persistence across flush -> evict -> reload (lite and norm)
   check_branch_persistence(1, "cache_brch_lite.bptr");
   check_branch_persistence(0, "cache_brch_norm.bptr");

   puts("\tData Persistence Test: Succeeded.");
}


void test_cache_capacity_boundaries(void)
{
   struct bptr *bptr;
   struct bptr_node *node1, *node2, *node3, *node_hit;
   char path[256];

   puts("\tCache Capacity Boundaries:");

   // --- Test invalid (under-minimum) cache capacities on bptr_init ---
   puts("\t\tInvalid capacity tests (bptr_init):");

   printf("\t\t  capacity=0...");
   _bptr_path(path, sizeof(path), "cache_bound_0.bptr");
   bptr_errno = 0;
   bptr = bptr_init(path, 1, BPTR_NODE_BYTE_DEFAULT,
                    sizeof(uint32_t), sizeof(uint32_t),
                    0, cmp_u32_local);
   TEST_ASSERT_NULL_MESSAGE(bptr,
                            "bptr_init(cache_cap=0) should return NULL");
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_FN_INPUT, bptr_errno,
                                 "bptr_errno should be BPTR_E_FN_INPUT for cap=0");
   bptr_cleanup_file("cache_bound_0.bptr");
   puts("passed.");

   printf("\t\t  capacity=1...");
   bptr_errno = 0;
   bptr = bptr_init(path, 1, BPTR_NODE_BYTE_DEFAULT,
                    sizeof(uint32_t), sizeof(uint32_t),
                    1, cmp_u32_local);
   TEST_ASSERT_NULL_MESSAGE(bptr,
                            "bptr_init(cache_cap=1) should return NULL (< MIN)");
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_FN_INPUT, bptr_errno,
                                 "bptr_errno should be BPTR_E_FN_INPUT for cap=1");
   bptr_cleanup_file("cache_bound_0.bptr");
   puts("passed.");

   // --- Test invalid (under-minimum) cache capacities on bptr_load ---
   puts("\t\tInvalid capacity tests (bptr_load):");
   {
      struct bptr_temp valid_tmpl =
       { "cache_bound_load.bptr", 1, BPTR_NODE_BYTE_DEFAULT,
         sizeof(uint32_t), sizeof(uint32_t), BPTR_CACHE_CAPACITY_MIN,
         cmp_u32_local };
      bptr = _bptr_create(&valid_tmpl);
      TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                    "bptr_unload failure");
      _bptr_path(path, sizeof(path), valid_tmpl.fnm);

      printf("\t\t  bptr_load capacity=0...");
      bptr_errno = 0;
      bptr = bptr_load(path, 0, cmp_u32_local);
      TEST_ASSERT_NULL_MESSAGE(bptr,
                               "bptr_load(cache_cap=0) should return NULL");
      TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_FN_INPUT, bptr_errno,
                                    "bptr_errno should be BPTR_E_FN_INPUT for load cap=0");
      puts("passed.");

      printf("\t\t  bptr_load capacity=1...");
      bptr_errno = 0;
      bptr = bptr_load(path, 1, cmp_u32_local);
      TEST_ASSERT_NULL_MESSAGE(bptr,
                               "bptr_load(cache_cap=1) should return NULL (< MIN)");
      TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_FN_INPUT, bptr_errno,
                                    "bptr_errno should be BPTR_E_FN_INPUT for load cap=1");
      puts("passed.");

      bptr_cleanup_file(valid_tmpl.fnm);
   }

   // --- Test cache-full condition ---
   puts("\t\tCache-full eviction test:");
   {
      struct bptr_temp template =
       { "cache_bound_full.bptr", 1, BPTR_NODE_BYTE_DEFAULT,
         sizeof(uint32_t), sizeof(uint32_t), 2, cmp_u32_local };

      printf("\t\t  Creating tree with cache_cap=2...");
      bptr = _bptr_create(&template);
      TEST_ASSERT_NOT_NULL(bptr->cache);
      bptr_errno = 0;
      TEST_ASSERT_NULL_MESSAGE(bptr_node_fetch(bptr, 0), "zero index accepted");
      TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_FN_INPUT, bptr_errno, "zero index error");

      /* Produce a valid cold target, separating cache exhaustion from a
       * request beyond the file. Two newer pins displace this node. */
      node3 = bptr_node_new(bptr, 0);
      TEST_ASSERT_NOT_NULL(node3);
      bptr_node_t cold = node3->node_idx;
      node3->next = 0;
      bptr_node_unload(bptr, node3);
      puts("done.");

      // Pin 2 nodes (both ACTIVE, pool fully occupied, no evictable)
      printf("\t\t  Creating node 1 (ACTIVE)...");
      node1 = bptr_node_new(bptr, 0);
      TEST_ASSERT_NOT_NULL(node1);
      assert_node_aligned(node1);
      puts("done.");

      printf("\t\t  Creating node 2 (ACTIVE, pool now full)...");
      node2 = bptr_node_new(bptr, 0);
      TEST_ASSERT_NOT_NULL(node2);
      assert_node_aligned(node2);
      puts("done.");

      // Cache HIT on already-ACTIVE node must still succeed when pool is full
      printf("\t\t  Fetching already-pinned node 1 (expect cache HIT)...");
      node_hit = bptr_node_fetch(bptr, node1->node_idx);
      TEST_ASSERT_EQUAL_PTR_MESSAGE(node1, node_hit,
                                    "cache HIT on active node should succeed when pool is full");
      bptr_node_unload(bptr, node_hit);
      puts("done.");

      // Attempt to fetch a non-cached node — should fail with CACHE_FULL
      printf("\t\t  Fetching non-cached node_idx (expect BPTR_E_CACHE_FULL)...");
      bptr_errno = 0;
      node3 = bptr_node_fetch(bptr, cold);
      TEST_ASSERT_NULL_MESSAGE(node3,
                               "fetch should return NULL when cache full");
      TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_CACHE_FULL, bptr_errno,
                                    "bptr_errno should be BPTR_E_CACHE_FULL");
      puts("done.");

      // Attempt to create another node while all slots are pinned — should fail with CACHE_FULL
      printf("\t\t  Creating node 3 while full (expect BPTR_E_CACHE_FULL)...");
      bptr_errno = 0;
      node3 = bptr_node_new(bptr, 0);
      TEST_ASSERT_NULL_MESSAGE(node3,
                               "bptr_node_new should return NULL when cache full");
      TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_CACHE_FULL, bptr_errno,
                                    "bptr_errno should be BPTR_E_CACHE_FULL");
      puts("done.");

      // Cleanup
      printf("\t\t  Cleaning up...");
      bptr_node_unload(bptr, node1);
      node3 = bptr_node_fetch(bptr, cold);
      TEST_ASSERT_NOT_NULL_MESSAGE(node3, "released slot unavailable after cache hit");
      TEST_ASSERT_EQUAL_UINT64(cold, node3->node_idx);
      TEST_ASSERT_EQUAL_UINT16(0, node3->level);
      bptr_node_unload(bptr, node3);
      bptr_node_unload(bptr, node2);
      TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                    "bptr_unload failure");
      bptr_cleanup_file(template.fnm);
      puts("done.");
   }

   puts("\tCache Capacity Boundaries Test: Succeeded.");
}
/*--------------------------- Public Functions END ---------------------------*/


/*---------------------------- Private Functions -----------------------------*/
static int cmp_u32_local(const void *lhs, const void *rhs)
{
   uint32_t a, b;
   memcpy(&a, lhs, sizeof(a));
   memcpy(&b, rhs, sizeof(b));
   return (a > b) - (a < b);
}


static void bptr_cleanup_file(const char *fnm)
{
   char path[256];
   _bptr_path(path, sizeof(path), fnm);
   if (remove(path) != 0)
    {
      // File may not exist if init failed — that's fine
      if (errno != ENOENT)
         TEST_FAIL_MESSAGE("failed to remove test file");
    }
}


static void assert_node_md_matches(const struct bptr *bptr)
{
   size_t leaf, branch;
   const char *error = test_node_layout(bptr, &leaf, &branch);
   TEST_ASSERT_NULL_MESSAGE(error, error);
}


static void assert_node_aligned(const struct bptr_node *node)
{
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(
      0, (uint64_t)((uintptr_t)node % _Alignof(struct bptr_node)),
      "cached node does not satisfy struct bptr_node alignment");
}


static void check_branch_persistence(_Bool is_lite, const char *fnm)
{
   struct bptr_temp template =
    { fnm, is_lite, BPTR_NODE_BYTE_DEFAULT,
      sizeof(uint32_t), sizeof(uint64_t), 2, cmp_u32_local };
   const uint32_t keys[2] = { 100u, 200u };
   const bptr_node_t children[3] =
    {
       is_lite ? (bptr_node_t)11u : (bptr_node_t)0x000000010000000BULL,
       is_lite ? (bptr_node_t)22u : (bptr_node_t)0x0000000200000016ULL,
       is_lite ? (bptr_node_t)33u : (bptr_node_t)0x0000000300000021ULL,
    };
   struct bptr *bptr;
   struct bptr_node *node_a, *node_b, *node_c;
   bptr_node_t a_idx;
   size_t ptr_align = is_lite ? _Alignof(BPTR_LITE_PTR_TYPE)
                              : _Alignof(BPTR_NORM_PTR_TYPE);

   printf("\t\tBranch persistence (%s)...", is_lite ? "lite" : "norm");
   bptr = _bptr_create(&template);
   assert_node_md_matches(bptr);

   /* First root node is level 0; second root node is level 1 (branch). */
   node_b = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(node_b);
   TEST_ASSERT_EQUAL_UINT16(0, node_b->level);
   bptr_node_unload(bptr, node_b);

   node_a = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(node_a);
   assert_node_aligned(node_a);
   TEST_ASSERT_EQUAL_UINT16(1, node_a->level);
   TEST_ASSERT_EQUAL_UINT16(BPTR_NODE_FLAG_VALID, node_a->flags);
   a_idx = node_a->node_idx;

   node_a->key_count = 2;
   node_a->is_dirty = 1;

   TEST_ASSERT_EQUAL_UINT32_MESSAGE(3, _node_val_cnt(node_a),
                                    "branch val count must be key_count + 1");
   TEST_ASSERT_EQUAL_PTR_MESSAGE(
      (char *)bptr_brch_vals(bptr, node_a, char),
      bptr_node_vals(bptr, node_a),
      "bptr_node_vals must match bptr_brch_vals for level > 0");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(
      0, (uint64_t)((uintptr_t)bptr_node_vals(bptr, node_a) % ptr_align),
      "branch vals area must satisfy child pointer alignment");

   for (size_t i = 0; i < 2; i++)
      memcpy(node_a->keys + i * bptr->key_size, &keys[i], sizeof(keys[i]));
   for (size_t i = 0; i < 3; i++)
    {
      if (is_lite)
         bptr_brch_vals(bptr, node_a, BPTR_LITE_PTR_TYPE)[i] =
            (BPTR_LITE_PTR_TYPE)children[i];
      else
         bptr_brch_vals(bptr, node_a, BPTR_NORM_PTR_TYPE)[i] =
            (BPTR_NORM_PTR_TYPE)children[i];
    }

   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_node_flush(bptr, node_a),
                                 "flush branch node failed");
   TEST_ASSERT_FALSE(node_a->is_dirty);
   bptr_node_unload(bptr, node_a);

   /* Evict node_a by allocating two other nodes into cache_cap=2 */
   node_b = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(node_b);
   bptr_node_unload(bptr, node_b);
   node_c = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(node_c);
   bptr_node_unload(bptr, node_c);

   /* Re-fetch branch node from disk */
   node_a = bptr_node_fetch(bptr, a_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(node_a,
                                "branch node should reload from disk after eviction");
   assert_node_aligned(node_a);
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(1, node_a->level,
                                    "branch level should be preserved");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(BPTR_NODE_FLAG_VALID, node_a->flags,
                                    "branch flags should be BPTR_NODE_FLAG_VALID");
   TEST_ASSERT_EQUAL_UINT32_MESSAGE(2, node_a->key_count,
                                    "branch key_count should be preserved");
   TEST_ASSERT_FALSE(node_a->is_dirty);

   for (size_t i = 0; i < 2; i++)
    {
      uint32_t got_key;
      memcpy(&got_key, node_a->keys + i * bptr->key_size, sizeof(got_key));
      TEST_ASSERT_EQUAL_UINT32_MESSAGE(keys[i], got_key,
                                       "branch key mismatch after reload");
    }
   for (size_t i = 0; i < 3; i++)
    {
      TEST_ASSERT_EQUAL_UINT64_MESSAGE(
         children[i], _node_brch_vals_get(bptr, node_a, i),
         "branch child pointer mismatch after reload");
    }

   bptr_node_unload(bptr, node_a);
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                 "bptr_unload failure");
   bptr_cleanup_file(fnm);
   puts("done.");
}
/*-------------------------- Private Functions END ---------------------------*/
