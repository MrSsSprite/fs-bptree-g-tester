/*----------------------------- Private Includes -----------------------------*/
#include "find.h"
#include "tools.h"
#include "progress.h"
#include "unity.h"
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
/*--------------------------- Private Includes END ---------------------------*/

const struct template *find_template;
struct find_state find_state;

static void _verify(void);
static void _remove(void);

/*----------------------------- Public Functions -----------------------------*/
void find_require(_Bool ok, const char *format, ...)
{
   char message[PATH_MAX + 512], context[PATH_MAX * 2 + 512];
   va_list args;

   if (ok) return;
   va_start(args, format);
   vsnprintf(message, sizeof message, format, args);
   va_end(args);
   progress_break();
   if (find_state.tmpl != NULL &&
       strstr(message, find_state.tmpl->path) == NULL)
    {
      snprintf(context, sizeof context, "%s: %s", find_state.tmpl->path, message);
      TEST_FAIL_MESSAGE(context);
    }
   TEST_FAIL_MESSAGE(message);
}


void find_path_prepare(void)
{
   struct find_state *s = &find_state;
   const char *dirs[] = {"bptr_files", "bptr_files/temp", "bptr_files/temp/find"};
   char directory[] = "bptr_files/temp/find/run-XXXXXX";
   int needed;

   find_require(s->dir[0] == '\0', "previous find fixture is still active");
   for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++)
    {
      int status = mkdir(dirs[i], 0755);
      find_require(status == 0 || errno == EEXIST, "cannot create %s: %s",
                    dirs[i], strerror(errno));
    }
   find_require(mkdtemp(directory) != NULL, "cannot create find directory: %s",
                 strerror(errno));
   snprintf(s->dir, sizeof s->dir, "%s", directory);
   needed = snprintf(s->path, sizeof s->path, "%s/instance.bptr", s->dir);
   find_require(needed >= 0 && (size_t)needed < sizeof s->path,
                 "find instance path is too long");
}


void find_close(void)
{
   struct find_state *s = &find_state;
   int status;

   if (s->tree == NULL) return;
   for (size_t i = 0; i < sizeof s->refs / sizeof *s->refs; i++)
      if (s->refs[i] != NULL)
       {
         bptr_node_unload(s->tree, s->refs[i]);
         s->refs[i] = NULL;
       }
   status = bptr_unload(s->tree);
   if (status == 0 || bptr_errno == BPTR_E_FCLOSE) s->tree = NULL;
   find_require(status == 0, "%s: bptr_unload failed: %d", s->path, status);
}


void find_reopen(void)
{
   find_close();
   find_state.tree = bptr_load(find_state.path, BPTR_CACHE_CAPACITY_MIN, cmp_i64);
   find_require(find_state.tree != NULL, "%s: bptr_load failed: %d",
                 find_state.path, bptr_errno);
}


void find_prepare(void)
{
   struct find_state *s = &find_state;
   char reason[256];
   int status;
   __int128 last, value;

   find_path_prepare();
   s->tmpl = find_template;
   progress_update("    prepare %s", s->tmpl->path);
   status = tools_instantiate(s->tmpl->path, s->path);
   tools_strstatus(reason, sizeof reason, TOOLS_TEMP_INST, status);
   find_require(status == 0, "failed to copy to %s: %s", s->path, reason);
   /* The library can rewrite unused header bytes on unload: verify the COPY. */
   _verify();
   find_reopen();
   find_require(s->tree->key_size == sizeof(int64_t) &&
                s->tree->value_size == sizeof(int64_t),
                "lattice templates require int64_t keys and values");
   find_require(s->tree->height == s->tmpl->lay_cnt &&
                s->tmpl->interval > 0 && s->tree->record_cnt > 0,
                "invalid template height, interval or record count");
   s->records = s->tree->record_cnt;
   last = (__int128)s->tmpl->st + (__int128)(s->records - 1) * s->tmpl->interval;
   value = last * 2;
   find_require(last >= INT64_MIN && last <= INT64_MAX &&
                value >= INT64_MIN && value <= INT64_MAX &&
                (__int128)s->tmpl->st * 2 >= INT64_MIN &&
                (__int128)s->tmpl->st * 2 <= INT64_MAX,
                "key/value lattice exceeds int64_t range");
   /* No node access precedes the first query: this is a genuinely cold load. */
}


int64_t find_key(uint64_t ordinal)
{
   const struct template *tmpl = find_state.tmpl;
   __int128 key = (__int128)tmpl->st + (__int128)ordinal * tmpl->interval;

   find_require(ordinal < find_state.records && key >= INT64_MIN &&
                 key <= INT64_MAX, "key arithmetic overflow at record %" PRIu64,
                 ordinal);
   return (int64_t)key;
}


void find_check(int64_t key, int expected_status, const char *phase)
{
   struct find_state *s = &find_state;
   unsigned char output[sizeof(int64_t) + 2], expected[sizeof output];
   int64_t input = key, value = 0;
   int status, actual_errno;
   const int stale = BPTR_E_FN_INPUT;

   memset(output, 0xa5, sizeof output);
   memcpy(expected, output, sizeof output);
   if (expected_status == BPTR_E_SUCCESS)
    {
      __int128 doubled = (__int128)key * 2;
      find_require(doubled >= INT64_MIN && doubled <= INT64_MAX,
                    "query %" PRId64 ": value arithmetic overflow", key);
      value = (int64_t)doubled;
      memcpy(expected + 1, &value, sizeof value);
    }
   bptr_errno = stale;
   status = bptr_find(s->tree, &input, output + 1);
   actual_errno = bptr_errno;
   find_require(status == expected_status,
                 "%s query %" PRId64 ": expected status %d; actual %d errno %d",
                 phase, key, expected_status, status, actual_errno);
   find_require(input == key, "%s query %" PRId64 ": input key changed",
                 phase, key);
   find_require(memcmp(output, expected, sizeof output) == 0,
                 "%s query %" PRId64 ": %s", phase, key,
                 expected_status == BPTR_E_SUCCESS
                    ? "wrong value or output guard overwritten"
                    : "failure changed output or guards");
   if (expected_status == BPTR_E_NOT_FOUND && s->tree->height == 1)
      find_require(actual_errno == stale,
                    "%s query %" PRId64 ": missing key changed errno %d to %d",
                    phase, key, stale, actual_errno);
   else if (expected_status != BPTR_E_SUCCESS &&
            expected_status != BPTR_E_NOT_FOUND)
      find_require(actual_errno == expected_status,
                    "%s query %" PRId64 ": expected errno %d; actual %d",
                    phase, key, expected_status, actual_errno);
   if (expected_status == BPTR_E_SUCCESS) s->hits++;
   if (expected_status == BPTR_E_NOT_FOUND) s->misses++;
}


void test_find_empty(void)
{
   static const int64_t keys[] = {INT64_MIN, 0, INT64_MAX};

   for (unsigned int lite = 0; lite < 2; lite++)
    {
      find_path_prepare();
      find_state.tree = bptr_init(find_state.path, (_Bool)lite, 128, 8, 8,
                                   BPTR_CACHE_CAPACITY_MIN, cmp_i64);
      find_require(find_state.tree != NULL, "empty bptr_init failed: %d",
                    bptr_errno);
      for (unsigned int load = 0; load < 2; load++)
       {
         if (load) find_reopen();
         for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
            find_check(keys[i], BPTR_E_EMPTY_TREE, "empty tree");
         find_require(find_state.tree->root_idx == 0 &&
                       find_state.tree->height == 0 &&
                       find_state.tree->record_cnt == 0 &&
                       find_state.tree->node_cnt == 0,
                       "empty find changed tree metadata");
       }
      find_discard();
    }
   puts("    empty trees: PASS (2 layouts, 12 queries)");
}


void test_find_hits(void)
{
   uint64_t queries;

   find_prepare();
   /* Forward then reverse traversals force repeated eviction in a two-slot
    * cache. Expected values come from the lattice, never the search helper. */
   for (unsigned int pass = 0; pass < 2; pass++)
      for (uint64_t i = 0; i < find_state.records; i++)
       {
         uint64_t ordinal = pass ? find_state.records - 1 - i : i;
         if (i % 1024 == 0)
            progress_update("    hits %s: pass %u/2 record %" PRIu64 "/%" PRIu64,
                              find_template->path, pass + 1, i + 1,
                              find_state.records);
         find_check(find_key(ordinal), BPTR_E_SUCCESS, "hit");
       }
   queries = find_state.hits;
   find_finish();
   progress_done("    hits %s: PASS (%" PRIu64 " queries)",
                   find_template->path, queries);
}


void test_find_misses(void)
{
   int64_t first, last;
   uint64_t queries;

   find_prepare();
   first = find_key(0);
   last = find_key(find_state.records - 1);
   if (first > INT64_MIN)
    {
      find_check(INT64_MIN, BPTR_E_NOT_FOUND, "before first");
      if (first - 1 != INT64_MIN)
         find_check(first - 1, BPTR_E_NOT_FOUND, "before first");
    }
   for (uint64_t i = 1; i < find_state.records; i++)
    {
      int64_t a = find_key(i - 1), b = find_key(i);
      if (i % 1024 == 0)
         progress_update("    misses %s: gap %" PRIu64 "/%" PRIu64,
                           find_template->path, i, find_state.records - 1);
      if ((__int128)b - a <= 1) continue;
      find_check(a + 1, BPTR_E_NOT_FOUND, "gap");
      if (a + 1 != b - 1) find_check(b - 1, BPTR_E_NOT_FOUND, "gap");
    }
   if (last < INT64_MAX)
    {
      find_check(last + 1, BPTR_E_NOT_FOUND, "after last");
      if (last + 1 != INT64_MAX)
         find_check(INT64_MAX, BPTR_E_NOT_FOUND, "after last");
    }
   queries = find_state.misses;
   find_finish();
   progress_done("    misses %s: PASS (%" PRIu64 " queries)",
                   find_template->path, queries);
}


void find_finish(void) { find_close(); _verify(); _remove(); }
void find_discard(void) { find_close(); _remove(); }


void find_cleanup(void)
{
   struct find_state *s = &find_state;
   int status = 0;

   progress_break();
   if (s->tree != NULL)
    {
      for (size_t i = 0; i < sizeof s->refs / sizeof *s->refs; i++)
         if (s->refs[i] != NULL) bptr_node_unload(s->tree, s->refs[i]);
      status = bptr_unload(s->tree);
    }
   if (s->path[0] && access(s->path, F_OK) == 0)
      fprintf(stderr, "find: retained failed instance %s\n", s->path);
   else if (s->dir[0]) rmdir(s->dir);
   memset(s, 0, sizeof *s);
   find_require(status == 0, "find: teardown bptr_unload failed: %d", status);
}
/*--------------------------- Public Functions END ---------------------------*/

/*---------------------------- Private Functions -----------------------------*/
static void _verify(void)
{
   struct find_state *s = &find_state;
   char reason[256];
   int status = tools_verify(s->tmpl, 0, 0, 0, NULL, s->path);

   tools_strstatus(reason, sizeof reason, TOOLS_TEMP_VERIFY, status);
   find_require(status == 0, "failed to verify %s: %s", s->path, reason);
}


static void _remove(void)
{
   struct find_state *s = &find_state;

   find_require(remove(s->path) == 0, "%s: remove failed: %s", s->path,
                 strerror(errno));
   find_require(rmdir(s->dir) == 0, "%s: rmdir failed: %s", s->dir,
                 strerror(errno));
   memset(s, 0, sizeof *s);
}
/*-------------------------- Private Functions END ---------------------------*/
