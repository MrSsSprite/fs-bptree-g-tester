#define _POSIX_C_SOURCE 200809L
#include "harness.h"
#include "../src/bptr_static.h"
#include "bptr_io.h"
#include "unity.h"

#include <inttypes.h>
#include <string.h>
#include <unistd.h>

/* Only the private bptr_node.o calls these wrappers. Never assert or longjmp
 * inside core. Fail one real cache miss, then allow all rollback reads. */
static struct
{
   bptr_node_t fault, failed_fetch, watch;
   unsigned fault_height, reads;
} probe;

int split_read(struct bptr *tree, bptr_node_t index)
{
   if (index == probe.watch) probe.reads++;
   if (index == probe.fault)
    {
      probe.fault = 0;
      probe.fault_height = tree->height;
      return BPTR_E_FACCESS;
    }
   return bptr_io_fread_node(tree, index);
}

struct bptr_node *split_fetch(struct bptr *tree, bptr_node_t index)
{
   struct bptr_node *node = bptr_node_fetch(tree, index);
   if (!node) probe.failed_fetch = index;
   return node;
}

void setUp(void) { }

void tearDown(void)
{
   alarm(0);
   insert_cleanup();
}

static int compare(const void *left, const void *right)
{
   uint32_t a, b;
   memcpy(&a, left, sizeof a);
   memcpy(&b, right, sizeof b);
   return (a > b) - (a < b);
}

static const struct temp_layout normal = {96, 4, 4, 0};
static const struct temp_layout lite = {96, 4, 4, 1};
static const struct temp_layout wide = {104, 4, 4, 1};

static void begin(const char *name, struct temp_layout layout)
{
   const struct insert_config config = {
      .layout = layout, .cache = 64, .compare = compare, .profile = "u32-asc"
   };

   memset(&probe, 0, sizeof probe);
   alarm(30); /* Bound even a stale hash entry looping inside bptr_find_node. */
   insert_begin(name, &config);
}

static void payload(uint32_t key, unsigned char value[24])
{
   for (size_t i = 0; i < 24; i++)
      value[i] = (unsigned char)(key * 37 + (key >> 8) + i * 13);
}

static void add(uint32_t key)
{
   unsigned char value[24];
   payload(key, value);
   insert_apply_unobserved(&key, value);
}

static void descending(const char *name, struct temp_layout layout, int high)
{
   begin(name, layout);
   insert_create();
   for (int key = high; key >= 20; key -= 10) add(key);
}

/* Independent images have keys 20, 30, ... and every node full except
 * optionally the root. Thus each leaf slot selects a known promotion arm. */
static void generate(const char *name, struct temp_layout layout,
                     unsigned height, unsigned root_keys)
{
   const struct temp_occupancy root = {NULL, 0, root_keys};
   const struct temp_image_shape shape = {height, &root, root_keys != 0};
   struct temp_image_stats stats;
   struct temp_image_result result;

   begin(name, layout);
   int status = temp_image_plan(&layout, &shape, &stats, &result);
   insert_require(status == TEMP_IMAGE_OK, "plan: %s", result.detail);
   for (uint32_t i = 0; i < stats.records; i++)
    {
      uint32_t key = 20 + 10 * i;
      unsigned char value[24];
      payload(key, value);
      insert_seed_record(&key, value);
    }
   insert_generate(&shape);
}

static struct bptr_node *fetch(bptr_node_t index)
{
   struct insert_state *s = &insert_state;
   s->refs[0] = bptr_node_fetch(s->tree, index);
   insert_require(s->refs[0] && s->refs[0]->node_idx == index,
                  "fetch node %" PRIuFAST64, index);
   return s->refs[0];
}

static void release(void)
{
   bptr_node_unload(insert_state.tree, insert_state.refs[0]);
   insert_state.refs[0] = NULL;
}

static bptr_node_t child(bptr_node_t index, unsigned slot)
{
   struct bptr_node *node = fetch(index);
   insert_require(node->level && slot <= node->key_count,
                  "missing child %u of node %" PRIuFAST64, slot, index);
   bptr_node_t result = _node_brch_vals_get(insert_state.tree, node, slot);
   release();
   return result;
}

struct metadata
{
   bptr_node_t root;
   uint_fast64_t nodes, records;
   uint_fast32_t height;
};

static struct metadata snapshot(void)
{
   struct bptr *tree = insert_state.tree;
   return (struct metadata){tree->root_idx, tree->node_cnt,
                            tree->record_cnt, tree->height};
}

static void check_metadata(struct metadata expected)
{
   struct metadata actual = snapshot();
   insert_require(actual.root == expected.root && actual.nodes == expected.nodes &&
                  actual.records == expected.records && actual.height == expected.height,
                  "root/nodes/records/height changed to %" PRIuFAST64 "/%" PRIuFAST64
                  "/%" PRIuFAST64 "/%" PRIuFAST32, actual.root, actual.nodes,
                  actual.records, actual.height);
}

static bptr_node_t lookup(uint32_t key)
{
   struct insert_state *s = &insert_state;
   struct bptr_find_res res = bptr_find_node(s->tree, &key);
   s->refs[0] = res.node;
   insert_require(res.node && res.is_found && res.node->level == 0 &&
                  res.idx < res.node->key_count &&
                  compare(res.node->keys + res.idx * sizeof key, &key) == 0,
                  "lookup key %" PRIu32, key);
   bptr_node_t index = res.node->node_idx;
   release();
   return index;
}

static void verify(struct metadata expected)
{
   struct insert_model *model = &insert_state.model;
   check_metadata(expected);
   /* The live oracle walks every child, checks separators against subtree
    * minima, and matches all next links and record bytes in tree order. */
   insert_check_live();
   for (size_t i = 0; i < model->count; i++)
    {
      uint32_t key;
      memcpy(&key, insert_model_key(model, i), sizeof key);
      lookup(key);
    }
}

static void finish(struct metadata expected)
{
   verify(expected);
   insert_checkpoint(1); /* Also verify the closed file, including free blocks. */
   verify(expected);
   insert_discard();
}

static struct metadata fail_insert(uint32_t key, unsigned cache, int error)
{
   unsigned char value[24];
   bptr_node_t fault = probe.fault;

   payload(key, value);
   /* The baseline walk can read the very child we intend to fail. */
   probe.fault = 0;
   insert_check_live();
   struct metadata before = snapshot();
   insert_reopen(cache); /* Fixture inspection must not warm this cache. */
   probe.reads = 0;
   probe.fault = fault;
   char phase[96];
   snprintf(phase, sizeof phase, "%s value=%u cache=%u key=%" PRIu32,
            insert_state.tree->is_lite ? "lite" : "normal",
            (unsigned)insert_state.tree->value_size, cache, key);
   insert_expect_error(&key, value, error, phase);
   check_metadata(before);
   if (error == BPTR_E_FACCESS)
      insert_require(probe.fault_height && !probe.fault, "read fault did not fire");
   return before;
}

static void test_leaf_parent_split_error(void)
{
   const uint32_t keys[] = {10, 25, 35, 45, 55};
   for (int mode = 0; mode <= 1; mode++)
    {
      for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
       {
         descending("leaf-parent", mode ? lite : normal, 90);
         /* Eight keys leave one spare separator in lite mode. Split the
          * rightmost leaf without changing [20,30,40,50] on the left. */
         if (mode) { add(100); add(110); add(120); }
         insert_require(insert_state.tree->height == 2, "expected branch root");
         finish(fail_insert(keys[i], 3, BPTR_E_CACHE_FULL));
       }

      for (unsigned width = 8; width <= 24; width += 16)
       {
         struct temp_layout layout = {96, 4, width, mode};
         /* Leaf capacities two and one, including both sides of max_sz=1. */
         unsigned capacity = width == 8 ? 2 : 1;
         for (unsigned slot = 0; slot <= capacity; slot++)
          {
            generate("leaf-width", layout, 2, 0);
            finish(fail_insert(15 + 10 * slot, 3, BPTR_E_CACHE_FULL));
          }
       }
    }
}

static void child_cache_error(uint32_t key, bptr_node_t victim)
{
   struct metadata before = fail_insert(key, 5, BPTR_E_CACHE_FULL);
   insert_require(probe.failed_fetch == victim,
                  "expected child %" PRIuFAST64 " to exhaust cache, got %" PRIuFAST64,
                  victim, probe.failed_fetch);
   finish(before);
}

static void test_child_update_cache_full(void)
{
   for (uint32_t key = 25; key <= 55; key += 30)
    {
      descending("five-slot", normal, 130);
      bptr_node_t branch = child(insert_state.tree->root_idx, 0);
      child_cache_error(key, child(branch, 1));
    }
   descending("split-root", normal, 90);
   child_cache_error(25, child(insert_state.tree->root_idx, 1));

   /* brch.up=5, okc=2. For slot 3 the first two moved children are
    * pinned, so the old rightmost child is the first real miss. */
   for (unsigned slot = 0; slot < 5; slot++)
    {
      generate("branch-arm", wide, 3, 2);
      bptr_node_t branch = child(insert_state.tree->root_idx, 0);
      unsigned miss = slot < 2 ? 2 : slot == 3 ? 4 : 3;
      child_cache_error(25 + 50 * slot, child(branch, miss));
    }

   /* A three-child, non-full parent. One record per leaf, values six
    * times the pointer width. Never erase the adjacent live children. */
   for (unsigned slot = 0; slot < 3; slot++)
    {
      generate("parent-position", (struct temp_layout){96, 4, 24, 1}, 3, 2);
      bptr_node_t branch = child(insert_state.tree->root_idx, slot);
      child_cache_error(25 + 40 * slot, child(branch, 2));
    }
}

static void test_full_root_cascade(void)
{
   for (unsigned cache = 6; cache <= 7; cache++)
      for (unsigned slot = 0; slot < 3; slot++)
       {
         generate("three-level", normal, 3, 0);
         bptr_node_t root = insert_state.tree->root_idx;
         bptr_node_t sibling = child(root, 1);
         probe.watch = child(child(root, 0), 1);
         struct metadata before = fail_insert(25 + slot * 40, cache, BPTR_E_CACHE_FULL);
         if (cache == 6 && slot == 0)
            insert_require(probe.reads == 2, "rollback did not reload evicted leaf");
         if (cache == 7)
            insert_require(probe.failed_fetch == sibling, "expected root child miss");
         finish(before);
       }
}

static void test_four_level_cascade(void)
{
   for (unsigned cache = 6; cache <= 9; cache++)
    {
      generate("four-level", normal, 4, 0);
      bptr_node_t root = insert_state.tree->root_idx;
      bptr_node_t branch = child(root, 0);
      /* Even capacities run out allocating a sibling. Odd capacities
       * reach the next child-update loop, one level higher at nine. */
      bptr_node_t miss = cache % 2 ? child(cache == 7 ? branch : root, 1) : 0;
      struct metadata before = fail_insert(25, cache, BPTR_E_CACHE_FULL);
      insert_require(probe.failed_fetch == miss &&
                     insert_state.tree->free_list.cnt == (cache < 8 ? 3u : 5u),
                     "unexpected rollback depth at cache %u", cache);
      finish(before);
    }

   generate("deferred", normal, 4, 0);
   struct metadata before = snapshot();
   add(25); /* All three internal frames defer the left-hand insert. */
   struct metadata after = snapshot();
   insert_require(after.height == 5 && after.root != before.root &&
                  after.nodes == before.nodes + 5 && after.records == before.records + 1,
                  "expected four siblings and a new root");
   finish(after);
}

static void test_reclaim_and_reuse(void)
{
   /* Separate copies let us check the failed image through reopen AND
    * preserve the exact cache state between the two inserts. */
   for (int reuse = 0; reuse <= 1; reuse++)
    {
      descending("reclaim", normal, 130);
      add(122);
      add(124);
      struct metadata before = fail_insert(10, 3, BPTR_E_CACHE_FULL);
      if (!reuse)
       {
         finish(before);
         continue;
       }

      struct bptr *tree = insert_state.tree;
      bptr_node_t vacant = tree->free_list.head;
      insert_require(vacant != 0, "missing vacated leaf");
      add(126);
      insert_require(lookup(126) == vacant, "new leaf did not reuse free-list head");
      before.records++;
      before.nodes++;
      finish(before);
    }
}

static void test_evicted_child_io_error(void)
{
   generate("evicted-child", wide, 2, 0);
   bptr_node_t root = insert_state.tree->root_idx;
   /* Five pinned slots leave one for the three inherited children.
    * Reading child 3 evicts child 2. Fail on 4, then reread 3 and 2. */
   probe.watch = child(root, 2);
   probe.fault = child(root, 4);
   struct metadata before = fail_insert(25, 6, BPTR_E_FACCESS);
   insert_require(probe.reads == 2, "rollback did not reload evicted child");
   finish(before);
}

static void test_full_parent_io_error(void)
{
   generate("before-promotion", normal, 3, 0);
   probe.fault = child(child(insert_state.tree->root_idx, 0), 2);
   struct metadata before = fail_insert(25, 6, BPTR_E_FACCESS);
   insert_require(probe.fault_height == 3 && insert_state.tree->free_list.cnt == 2,
                  "root split before child updates finished");
   finish(before);
}

static void test_root_child_io_error(void)
{
   for (unsigned slot = 0; slot < 3; slot++)
    {
      generate("root-child", normal, 3, 0);
      probe.fault = child(insert_state.tree->root_idx, 2);
      struct metadata before = fail_insert(25 + slot * 40, 8, BPTR_E_FACCESS);
      insert_require(probe.fault_height == 4, "expected temporary new root");
      finish(before);
    }
}

static void test_parent_load_error(void)
{
   generate("parent-load", normal, 2, 0);
   struct insert_state *s = &insert_state;
   bptr_node_t root = s->tree->root_idx;
   bptr_node_t first = child(root, 0), last = child(root, 2);
   insert_reopen(2);
   /* Give the allocation slot a known previous identity. Keep root cold. */
   fetch(first);
   release();
   fetch(last);
   release();

   probe.fault = root;
   s->refs[1] = bptr_node_new(s->tree, root);
   TEST_ASSERT_NULL(s->refs[1]);
   TEST_ASSERT_EQUAL_INT(BPTR_E_FACCESS, bptr_errno);
   TEST_ASSERT_EQUAL_UINT32(2, probe.fault_height);
   bptr_node_t vacant = s->tree->free_list.head;
   TEST_ASSERT_NOT_EQUAL(0, vacant);

   s->refs[1] = bptr_node_new(s->tree, root);
   TEST_ASSERT_NOT_NULL(s->refs[1]);
   TEST_ASSERT_EQUAL_UINT64(vacant, s->refs[1]->node_idx);
   s->refs[1]->next = 0;
   TEST_ASSERT_EQUAL_PTR(s->refs[1], fetch(vacant));
   release();
   bptr_node_unload(s->tree, s->refs[1]);
   s->refs[1] = NULL;

   /* A duplicate hash entry may still name the same slot until eviction. */
   fetch(first);
   release();
   fetch(last);
   release();
   struct bptr_node *again = fetch(vacant);
   TEST_ASSERT_EQUAL_UINT64(root, again->parent);
   release();
   insert_discard(); /* The standalone allocation is intentionally unlinked. */
}

static int prefix_compare(const void *a, const void *b)
{
   return memcmp(a, b, 2);
}

static void test_invalid_split(void)
{
   /* A 128-byte leaf holds six 3/7 records. Only the first two key
    * bytes participate in equality, including at the last slot. */
   for (unsigned lite = 0; lite <= 1; ++lite)
      for (unsigned trial = 0; trial < 4; ++trial)
       {
         const struct insert_config config = {
            .layout = {128, 3, 7, lite}, .cache = 8, .compare = prefix_compare,
            .profile = "prefix-asc", .prefix_bytes = 2
         };
         unsigned count = trial == 0 ? 5 : 6;
         const struct temp_occupancy root = {NULL, 0, count};
         const struct temp_image_shape shape = {1, &root, 1};
         unsigned char key[3] = {0, 0, 0x35}, value[7];
         char name[80];
         snprintf(name, sizeof name, "invalid-split-%u-%u", lite, trial);
         insert_begin(name, &config);
         for (unsigned i = 0; i < count; ++i) {
            key[1] = 2 * i;
            memset(value, i, sizeof value);
            insert_seed_record(key, value);
         }
         insert_generate(&shape);
         struct metadata before = snapshot();
         struct bptr_node *leaf = fetch(before.root);
         TEST_ASSERT_EQUAL_UINT32(count, leaf->key_count);
         if (trial == 0) key[1] = 1;       /* new key, non-full leaf */
         if (trial == 2) key[1] = 0;       /* first key, replacement */
         if (trial == 3) key[2] ^= 0xff;   /* equivalent last key */
         if (trial != 1) memset(value, 0xef, sizeof value);
         bptr_errno = 0;
         bptr_node_t index = bptr_node_split(insert_state.tree, leaf, key, value);
         int error = bptr_errno;
         release();
         TEST_ASSERT_EQUAL_UINT64_MESSAGE(0, index, "invalid split succeeded");
         TEST_ASSERT_EQUAL_INT_MESSAGE(BPTR_E_FN_INPUT, error, "invalid split error");
         check_metadata(before);
         insert_check_live();
         insert_checkpoint(1);
         check_metadata(before);
         insert_check_live();
         insert_discard();
       }
}

int main(void)
{
   insert_work_dir = ".cache/node_split";
   UNITY_BEGIN();
   RUN_TEST(test_leaf_parent_split_error);
   RUN_TEST(test_child_update_cache_full);
   RUN_TEST(test_full_root_cascade);
   RUN_TEST(test_four_level_cascade);
   RUN_TEST(test_reclaim_and_reuse);
   RUN_TEST(test_evicted_child_io_error);
   RUN_TEST(test_full_parent_io_error);
   RUN_TEST(test_root_child_io_error);
   RUN_TEST(test_parent_load_error);
   RUN_TEST(test_invalid_split);
   insert_summary();
   return UNITY_END();
}
