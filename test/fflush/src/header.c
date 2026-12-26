/*----------------------------- Private Includes -----------------------------*/
#include "header.h"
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
static void _bptr_node_md_check(const struct bptr *bptr);
static void _bptr_load_check(struct bptr_temp *template);
static int _cmp_u32(const void *lhs, const void *rhs);
static void _verify_disk_node_meta(const char *path, uint32_t node_size,
                                   _Bool is_lite, bptr_node_t node_idx,
                                   uint16_t exp_flags, uint16_t exp_level,
                                   uint32_t exp_key_count, bptr_node_t exp_parent,
                                   bptr_node_t exp_next);
static void _run_flush_node_and_header(_Bool is_lite, const char *fnm);
/*-------------------- Private Function Declarations END ---------------------*/


/*----------------------------- Public Functions -----------------------------*/
void test_bptr_create(void)
{
   struct bptr_temp *temp_matrix[] =
    { lite_temps, norm_temps, };
   size_t temp_matrix_sz[] =
    { lite_temps_sz, norm_temps_sz, };
   const char *mes[sizeof(temp_matrix)/sizeof(*temp_matrix)] =
    { "\tLite Templates:", "\tNorm Templates:" };

   // Initialize Tree
   puts("Initialize Tree:");
   for (size_t ti = 0; ti < sizeof(temp_matrix)/sizeof(*temp_matrix); ti++)
    {
      struct bptr_temp *temp_it = temp_matrix[ti];
      struct bptr *bptr;
      puts(mes[ti]);
      for (size_t i = 0; i < temp_matrix_sz[ti]; i++)
       {
         printf("\t\tStarting Test: %s...", temp_it[i].fnm);
         bptr = _bptr_create(temp_it + i);
         TEST_ASSERT_NOT_NULL_MESSAGE(bptr->cache, "cache not initialized");
         TEST_ASSERT_EQUAL_UINT32(BPTR_CURRENT_VERSION, bptr->version);
         TEST_ASSERT_EQUAL_UINT8(temp_it[i].is_lite, bptr->is_lite);
         TEST_ASSERT_EQUAL_UINT32(temp_it[i].node_sz, bptr->node_size);
         TEST_ASSERT_EQUAL_UINT16(temp_it[i].key_sz, bptr->key_size);
         TEST_ASSERT_EQUAL_UINT16(temp_it[i].val_sz, bptr->value_size);
         TEST_ASSERT_EQUAL_UINT64(0, bptr->root_idx);
         TEST_ASSERT_EQUAL_UINT64(0, bptr->free_list.head);
         TEST_ASSERT_EQUAL_UINT64(0, bptr->free_list.cnt);
         TEST_ASSERT_EQUAL_UINT64(0, bptr->record_cnt);
         TEST_ASSERT_EQUAL_UINT64(0, bptr->node_cnt);
         TEST_ASSERT_EQUAL_UINT32(0, bptr->height);
         _bptr_node_md_check(bptr);
         TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                       "bptr_unload failure");
         puts("Succeeded.");
       }
    }

   // Load and check
   puts("Load Tree:");
   for (size_t ti = 0; ti < sizeof(temp_matrix)/sizeof(*temp_matrix); ti++)
    {
      struct bptr_temp *temp_it = temp_matrix[ti];
      puts(mes[ti]);
      for (size_t i = 0; i < temp_matrix_sz[ti]; i++)
       {
         char path[256];
         printf("\t\tStarting Test: %s...", temp_it[i].fnm);
         _bptr_load_check(temp_it + i);
         puts("Succeeded.");
         _bptr_path(path, sizeof(path), temp_it[i].fnm);
         TEST_ASSERT_EQUAL_INT_MESSAGE(0, remove(path),
                                       "file remove failure");
       }
    }
}


void test_bptr_flush_node_and_header(void)
{
   puts("Flush Dirty Nodes and Header on Unload:");
   _run_flush_node_and_header(1, "fflush_nodes_lite.bptr");
   _run_flush_node_and_header(0, "fflush_nodes_norm.bptr");
}
/*--------------------------- Public Functions END ---------------------------*/


/*---------------------------- Private Functions -----------------------------*/
static void _bptr_node_md_check(const struct bptr *bptr)
{
   size_t leaf, branch;
   const char *error = test_node_layout(bptr, &leaf, &branch);
   TEST_ASSERT_NULL_MESSAGE(error, error);
}


static void _bptr_load_check(struct bptr_temp *template)
{
   char path[256];
   _bptr_path(path, sizeof(path), template->fnm);
   struct bptr *bptr = bptr_load(path, template->cache_cap, template->cmp);

   TEST_ASSERT_NOT_NULL_MESSAGE(bptr, "bptr_load failure");
   TEST_ASSERT_NOT_NULL_MESSAGE(bptr->cache, "cache not initialized on load");
   TEST_ASSERT_EQUAL_PTR(template->cmp, bptr->compare);
   TEST_ASSERT_EQUAL_UINT32(BPTR_CURRENT_VERSION, bptr->version);
   TEST_ASSERT_EQUAL_UINT64(0, bptr->root_idx);
   TEST_ASSERT_EQUAL_UINT64(0, bptr->free_list.head);
   TEST_ASSERT_EQUAL_UINT64(0, bptr->free_list.cnt);
   TEST_ASSERT_EQUAL_UINT64(0, bptr->record_cnt);
   TEST_ASSERT_EQUAL_UINT64(0, bptr->node_cnt);
   TEST_ASSERT_EQUAL_UINT32(0, bptr->height);
   TEST_ASSERT_EQUAL_UINT8(template->is_lite, bptr->is_lite);
   TEST_ASSERT_EQUAL_UINT32(template->node_sz, bptr->node_size);
   TEST_ASSERT_EQUAL_UINT16(template->key_sz, bptr->key_size);
   TEST_ASSERT_EQUAL_UINT16(template->val_sz, bptr->value_size);
   _bptr_node_md_check(bptr);

   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                 "bptr_unload failure");
}


static int _cmp_u32(const void *lhs, const void *rhs)
{
   uint32_t a, b;
   memcpy(&a, lhs, sizeof(a));
   memcpy(&b, rhs, sizeof(b));
   return (a > b) - (a < b);
}


static void _verify_disk_node_meta(const char *path, uint32_t node_size,
                                   _Bool is_lite, bptr_node_t node_idx,
                                   uint16_t exp_flags, uint16_t exp_level,
                                   uint32_t exp_key_count, bptr_node_t exp_parent,
                                   bptr_node_t exp_next)
{
   unsigned char raw[BPTR_NODE_METADATA_BYTE];
   uint16_t flags, level;
   uint32_t key_count;
   bptr_node_t parent, next;
   FILE *fp = fopen(path, "rb");

   TEST_ASSERT_NOT_NULL_MESSAGE(fp, "failed to open flushed file for binary check");
   TEST_ASSERT_EQUAL_INT_MESSAGE(0, fseek(fp, (long)(node_idx * node_size), SEEK_SET),
                                 "fseek to node block failed");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(sizeof(raw), fread(raw, 1, sizeof(raw), fp),
                                    "fread node metadata failed");
   TEST_ASSERT_EQUAL_INT(0, fclose(fp));

   /* Valid node metadata (see utils/temp/FORMAT.md):
    *   0: u16 flags (bit 0 = BPTR_NODE_FLAG_VALID; no LEAF flag bit)
    *   2: u16 level (0 = leaf)
    *   4: u32 key_count
    *   8: u32 checksum
    *  12: uptr parent
    *  16/20: uptr next
    *  20/28 through 63: unspecified
    */
   memcpy(&flags, raw + 0, sizeof(flags));
   memcpy(&level, raw + 2, sizeof(level));
   memcpy(&key_count, raw + 4, sizeof(key_count));

   if (is_lite)
    {
      BPTR_LITE_PTR_TYPE p, n;
      memcpy(&p, raw + 12, sizeof(p));
      memcpy(&n, raw + 16, sizeof(n));
      parent = p;
      next = n;
    }
   else
    {
      BPTR_NORM_PTR_TYPE p, n;
      memcpy(&p, raw + 12, sizeof(p));
      memcpy(&n, raw + 20, sizeof(n));
      parent = p;
      next = n;
    }

   TEST_ASSERT_EQUAL_HEX16_MESSAGE(exp_flags, flags,
                                   "on-disk node flags mismatch");
   TEST_ASSERT_EQUAL_UINT16_MESSAGE(exp_level, level,
                                    "on-disk node level mismatch");
   TEST_ASSERT_EQUAL_UINT32_MESSAGE(exp_key_count, key_count,
                                    "on-disk node key_count mismatch");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(exp_parent, parent,
                                    "on-disk node parent mismatch");
   TEST_ASSERT_EQUAL_UINT64_MESSAGE(exp_next, next,
                                    "on-disk node next mismatch");
}


/* Inspect only defined bytes. Read through a separate stream before
 * bptr_load or a matching decoder defect can conceal a bad write. */
static void check_bytes(const char *path, long offset, const void *expected,
                        size_t length, const char *message)
{
   unsigned char actual[32];
   TEST_ASSERT_TRUE(length <= sizeof actual);
   FILE *file = fopen(path, "rb");
   TEST_ASSERT_NOT_NULL(file);
   int ok = fseek(file, offset, SEEK_SET) == 0 &&
            fread(actual, 1, length, file) == length;
   TEST_ASSERT_EQUAL_INT(0, fclose(file));
   TEST_ASSERT_TRUE_MESSAGE(ok, message);
   TEST_ASSERT_EQUAL_MEMORY_MESSAGE(expected, actual, length, message);
}

static void _run_flush_node_and_header(_Bool is_lite, const char *fnm)
{
   struct bptr_temp template =
    { fnm, is_lite, BPTR_NODE_BYTE_DEFAULT,
      sizeof(uint32_t), sizeof(uint64_t), 4, _cmp_u32 };
   const uint32_t leaf_keys[2] = { 10u, 20u };
   const uint64_t leaf_vals[2] = { 0x1010101020202020ULL, 0x3030303040404040ULL };
   const uint32_t brch_key = 20u;
   const bptr_node_t leaf_next = 22u;
   const bptr_node_t brch_next = 33u;
   char path[256];
   struct bptr *bptr;
   struct bptr_node *leaf, *brch;
   bptr_node_t leaf_idx, brch_idx;
   bptr_node_t brch_children[2];

   printf("\tStarting Test (%s): %s...", is_lite ? "lite" : "norm", fnm);
   bptr = _bptr_create(&template);

   leaf = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(leaf);
   TEST_ASSERT_EQUAL_UINT16(0, leaf->level);
   TEST_ASSERT_EQUAL_HEX16(BPTR_NODE_FLAG_VALID, leaf->flags);
   leaf_idx = leaf->node_idx;

   brch = bptr_node_new(bptr, 0);
   TEST_ASSERT_NOT_NULL(brch);
   TEST_ASSERT_EQUAL_UINT16(1, brch->level);
   TEST_ASSERT_EQUAL_HEX16(BPTR_NODE_FLAG_VALID, brch->flags);
   brch_idx = brch->node_idx;

   brch_children[0] = leaf_idx;
   brch_children[1] = is_lite ? (bptr_node_t)99u : (bptr_node_t)0x0000000400000063ULL;

   /* Populate leaf (level 0) without explicitly flushing */
   leaf->parent = brch_idx;
   leaf->next = leaf_next;
   leaf->key_count = 2;
   for (size_t i = 0; i < 2; i++)
    {
      memcpy(leaf->keys + i * bptr->key_size, &leaf_keys[i], sizeof(leaf_keys[i]));
      memcpy(bptr_leaf_vali(bptr, leaf, i), &leaf_vals[i], sizeof(leaf_vals[i]));
    }
   leaf->is_dirty = 1;

   /* Populate branch (level 1) without explicitly flushing */
   brch->parent = 0;
   brch->next = brch_next;
   brch->key_count = 1;
   memcpy(brch->keys, &brch_key, sizeof(brch_key));
   for (size_t i = 0; i < 2; i++)
    {
      if (is_lite)
         bptr_brch_vals(bptr, brch, BPTR_LITE_PTR_TYPE)[i] =
            (BPTR_LITE_PTR_TYPE)brch_children[i];
      else
         bptr_brch_vals(bptr, brch, BPTR_NORM_PTR_TYPE)[i] =
            (BPTR_NORM_PTR_TYPE)brch_children[i];
    }
   brch->is_dirty = 1;

   bptr_node_unload(bptr, leaf);
   bptr_node_unload(bptr, brch);

   bptr->root_idx = brch_idx;
   bptr->height = 2;
   bptr->node_cnt = 2;
   bptr->record_cnt = 2;

   /* Unload must flush both dirty cached nodes and header to disk */
   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                 "bptr_unload failure");

   /* Check both node headers independently before reloading */
   _bptr_path(path, sizeof(path), fnm);
   _verify_disk_node_meta(path, template.node_sz, is_lite, leaf_idx,
                          BPTR_NODE_FLAG_VALID, 0, 2,
                          brch_idx, leaf_next);
   _verify_disk_node_meta(path, template.node_sz, is_lite, brch_idx,
                          BPTR_NODE_FLAG_VALID, 1, 1,
                          0, brch_next);
   uint64_t records = 2;
   uint32_t height = 2;
   check_bytes(path, 16, &records, sizeof records, "disk record count");
   check_bytes(path, 24, &height, sizeof height, "disk height");
   long leaf_data = (long)(leaf_idx * template.node_sz + 64);
   long branch_data = (long)(brch_idx * template.node_sz + 64);
   check_bytes(path, leaf_data, leaf_keys, sizeof leaf_keys, "disk leaf keys");
   check_bytes(path, leaf_data + sizeof leaf_keys, leaf_vals, sizeof leaf_vals,
               "disk leaf values");
   check_bytes(path, branch_data, &brch_key, sizeof brch_key, "disk branch key");
   for (size_t i = 0; i < 2; i++) {
      uint32_t narrow = (uint32_t)brch_children[i];
      uint64_t wide = brch_children[i];
      size_t width = is_lite ? sizeof narrow : sizeof wide;
      check_bytes(path, branch_data + sizeof brch_key + i * width,
                  is_lite ? (const void *)&narrow : (const void *)&wide,
                  width, "disk branch children");
   }

   /* Reload tree and verify header + nodes via bptr_load & bptr_node_fetch */
   bptr = bptr_load(path, template.cache_cap, template.cmp);
   TEST_ASSERT_NOT_NULL_MESSAGE(bptr, "bptr_load failure");
   TEST_ASSERT_EQUAL_UINT64(brch_idx, bptr->root_idx);
   TEST_ASSERT_EQUAL_UINT32(2, bptr->height);
   TEST_ASSERT_EQUAL_UINT64(2, bptr->node_cnt);
   TEST_ASSERT_EQUAL_UINT64(2, bptr->record_cnt);
   _bptr_node_md_check(bptr);

   leaf = bptr_node_fetch(bptr, leaf_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(leaf, "failed to fetch flushed leaf");
   TEST_ASSERT_EQUAL_UINT16(0, leaf->level);
   TEST_ASSERT_EQUAL_HEX16(BPTR_NODE_FLAG_VALID, leaf->flags);
   TEST_ASSERT_EQUAL_UINT32(2, leaf->key_count);
   TEST_ASSERT_EQUAL_UINT64(brch_idx, leaf->parent);
   TEST_ASSERT_EQUAL_UINT64(leaf_next, leaf->next);
   TEST_ASSERT_FALSE(leaf->is_dirty);
   for (size_t i = 0; i < 2; i++)
    {
      uint32_t k;
      uint64_t v;
      memcpy(&k, leaf->keys + i * bptr->key_size, sizeof(k));
      memcpy(&v, bptr_leaf_vali(bptr, leaf, i), sizeof(v));
      TEST_ASSERT_EQUAL_UINT32(leaf_keys[i], k);
      TEST_ASSERT_EQUAL_HEX64(leaf_vals[i], v);
    }
   bptr_node_unload(bptr, leaf);

   brch = bptr_node_fetch(bptr, brch_idx);
   TEST_ASSERT_NOT_NULL_MESSAGE(brch, "failed to fetch flushed branch");
   TEST_ASSERT_EQUAL_UINT16(1, brch->level);
   TEST_ASSERT_EQUAL_HEX16(BPTR_NODE_FLAG_VALID, brch->flags);
   TEST_ASSERT_EQUAL_UINT32(1, brch->key_count);
   TEST_ASSERT_EQUAL_UINT64(0, brch->parent);
   TEST_ASSERT_EQUAL_UINT64(brch_next, brch->next);
   TEST_ASSERT_FALSE(brch->is_dirty);
   {
      uint32_t k;
      memcpy(&k, brch->keys, sizeof(k));
      TEST_ASSERT_EQUAL_UINT32(brch_key, k);
   }
   for (size_t i = 0; i < 2; i++)
      TEST_ASSERT_EQUAL_UINT64(brch_children[i], _node_brch_vals_get(bptr, brch, i));
   bptr_node_unload(bptr, brch);

   TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_SUCCESS, bptr_unload(bptr),
                                 "bptr_unload failure");
   TEST_ASSERT_EQUAL_INT_MESSAGE(0, remove(path), "file remove failure");
   puts("Succeeded.");
}
/*-------------------------- Private Functions END ---------------------------*/
