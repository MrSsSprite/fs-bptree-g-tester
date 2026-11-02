#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
/*----------------------------- Private Includes -----------------------------*/
#include "values.h"
#include "find.h"
#include "temp_image.h"
#include "progress.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
/*--------------------------- Private Includes END ---------------------------*/

#define PROFILE_COUNT 10u
#define KEY_MAX 257u
#define VALUE_MAX 513u

struct value_profile
{
   struct temp_layout layout;
   struct temp_image_stats stats;
   _Bool descending;
   char name[80], path[PATH_MAX];
};

static struct value_profile profiles[PROFILE_COUNT];
static const struct temp_image_shape shape = {2, NULL, 0};
static struct value_profile *active;
static struct bptr *tree;
static char directory[PATH_MAX];
static size_t prepared;
static _Bool started, complete;

/* Prefix ordering deliberately makes suffix bytes irrelevant to equality.
 * Non-unit signed results exercise the comparator contract in both directions. */
static int compare(const void *lhs, const void *rhs)
{
   const unsigned char *a = lhs, *b = rhs;
   unsigned width = active->layout.key_size == 1 ? 1 : 2;
   int relation = memcmp(a, b, width);

   if (relation == 0) return 0;
   if (active->descending) relation = -relation;
   return relation < 0 ? -19 : 23;
}


static int image_compare(const void *lhs, const void *rhs, void *context)
{
   (void)context;
   return compare(lhs, rhs);
}


static void make_key(const struct value_profile *p, uint64_t ordinal,
                      unsigned char *key)
{
   uint64_t rank = p->descending ? p->stats.records - ordinal : ordinal + 1;
   unsigned code = (unsigned)(rank * 2);

   for (size_t i = 0; i < p->layout.key_size; i++)
      key[i] = (unsigned char)(ordinal * 29 + i * 11);
   if (p->layout.key_size == 1) key[0] = (unsigned char)code;
   else
    {
      key[0] = (unsigned char)(code >> 8);
      key[1] = (unsigned char)code;
    }
}


static void make_value(const struct value_profile *p, uint64_t ordinal,
                        unsigned char *value)
{
   for (size_t i = 0; i < p->layout.value_size; i++)
      value[i] = (unsigned char)(ordinal * 37 + i * 17 + (i >> 8));
   value[0] = ordinal % 2 ? 0xff : 0;
   if (p->layout.value_size > 1) value[p->layout.value_size - 1] = 0xff;
}


static int image_record(void *context, uint64_t ordinal, void *key, void *value)
{
   const struct value_profile *p = context;

   make_key(p, ordinal, key);
   make_value(p, ordinal, value);
   return 0;
}


static void remove_prepared(const char *retain)
{
   for (size_t i = 0; i < prepared; i++)
      if (profiles[i].path[0] &&
          (retain == NULL || strcmp(retain, profiles[i].path) != 0))
       {
         if (remove(profiles[i].path) != 0 && errno != ENOENT)
            fprintf(stderr, "find values: cannot remove %s: %s\n",
                     profiles[i].path, strerror(errno));
         profiles[i].path[0] = '\0';
       }
   if (retain == NULL && directory[0])
    {
      if (rmdir(directory) != 0 && errno != ENOENT)
         fprintf(stderr, "find values: cannot remove %s: %s\n",
                  directory, strerror(errno));
      directory[0] = '\0';
    }
}


/* This is fixture preparation, never a Unity case or an operation under test. */
int find_values_prepare(void)
{
   static const struct
    { uint16_t key, value; uint32_t node; _Bool descending; }
   layouts[] = {{1, 1, 100, 0}, {3, 7, 112, 0}, {7, 3, 128, 1},
                {8, 513, 1120, 1}, {257, 17, 900, 0}};
   static const char *parents[] =
      {"bptr_files", "bptr_files/temp", "bptr_files/temp/find-values"};
   char path[] = "bptr_files/temp/find-values/run-XXXXXX";

   for (size_t i = 0; i < sizeof parents / sizeof *parents; i++)
      if (mkdir(parents[i], 0755) != 0 && errno != EEXIST)
       {
         fprintf(stderr, "find values: mkdir %s: %s\n", parents[i],
                  strerror(errno));
         return -1;
       }
   if (mkdtemp(path) == NULL)
    {
      fprintf(stderr, "find values: mkdtemp: %s\n", strerror(errno));
      return -1;
    }
   snprintf(directory, sizeof directory, "%s", path);
   for (unsigned lite = 0; lite < 2; lite++)
      for (size_t i = 0; i < sizeof layouts / sizeof *layouts; i++)
       {
         struct value_profile *p = &profiles[prepared];
         struct temp_image_result result;
         struct temp_records records = {0, p, image_record};
         struct temp_order order = {p, image_compare};
         int needed;

         p->layout = (struct temp_layout){layouts[i].node, layouts[i].key,
                                          layouts[i].value, (_Bool)lite};
         p->descending = layouts[i].descending;
         snprintf(p->name, sizeof p->name, "%s-k%u-v%u-%s",
                   lite ? "lite" : "normal", (unsigned)p->layout.key_size,
                   (unsigned)p->layout.value_size,
                   p->descending ? "descending" : "ascending");
         needed = snprintf(p->path, sizeof p->path, "%s/%s.bptr", directory,
                            p->name);
         if (needed < 0 || (size_t)needed >= sizeof p->path)
          {
            fprintf(stderr, "find values: profile path too long\n");
            remove_prepared(NULL);
            return -1;
          }
         active = p;
         if (temp_image_plan(&p->layout, &shape, &p->stats, &result) != 0 ||
             p->stats.records == 0 ||
             p->stats.records * 2 > (p->layout.key_size == 1 ? 254u : 65534u))
          {
            fprintf(stderr, "find values: %s: invalid plan: %s: %s\n",
                     p->name, result.invariant, result.detail);
            remove_prepared(NULL);
            active = NULL;
            return -1;
          }
         records.count = p->stats.records;
         if (temp_image_generate(p->path, &p->layout, &shape, &records, &order,
                                  &result) != 0)
          {
            fprintf(stderr, "find values: %s: prepare failed: %s: %s\n",
                     p->name, result.invariant, result.detail);
            remove_prepared(NULL);
            active = NULL;
            return -1;
          }
         prepared++;
       }
   active = NULL;
   return 0;
}


static void close_tree(void)
{
   int status;

   if (tree == NULL) return;
   status = bptr_unload(tree);
   if (status == 0 || bptr_errno == BPTR_E_FCLOSE) tree = NULL;
   find_require(status == 0, "%s: bptr_unload failed: %d", active->name, status);
}


static void query(uint64_t ordinal, _Bool equivalent, _Bool missing,
                   _Bool check_errno)
{
   /* The uint64_t member fixes base alignment; +1 is deliberately unaligned. */
   union { uint64_t alignment; unsigned char bytes[KEY_MAX + 2]; } key;
   union { uint64_t alignment; unsigned char bytes[VALUE_MAX + 18]; } output;
   unsigned char original[KEY_MAX + 2], expected[VALUE_MAX];
   const struct value_profile *p = active;
   unsigned char *input = key.bytes + 1, *value = output.bytes + 1;
   int status, wanted = missing ? BPTR_E_NOT_FOUND : BPTR_E_SUCCESS;

   memset(key.bytes, 0x6c, sizeof key.bytes);
   make_key(p, ordinal, input);
   make_value(p, ordinal, expected);
   if (equivalent)
      for (size_t i = 2; i < p->layout.key_size; i++) input[i] ^= 0xa7;
   if (missing)
    {
      /* Code zero and odd (2*N+1) are absent in either comparison direction. */
      unsigned code = ordinal == 0 ? 0 : (unsigned)(2 * p->stats.records + 1);
      if (p->layout.key_size == 1) input[0] = (unsigned char)code;
      else { input[0] = (unsigned char)(code >> 8); input[1] = (unsigned char)code; }
    }
   memcpy(original, key.bytes, sizeof original);
   memset(output.bytes, 0xa5, sizeof output.bytes);
   bptr_errno = BPTR_E_EMPTY_TREE;
   status = bptr_find(tree, input, value);
   find_require(status == wanted,
                  "%s: ordinal %" PRIu64 " equivalent %d missing %d: "
                  "expected status %d, actual %d errno %d", p->name, ordinal,
                  equivalent, missing, wanted, status, bptr_errno);
   find_require(memcmp(key.bytes, original, sizeof original) == 0,
                  "%s: ordinal %" PRIu64 ": query key or guards changed",
                  p->name, ordinal);
   find_require(output.bytes[0] == 0xa5,
                  "%s: ordinal %" PRIu64 ": output leading guard changed",
                  p->name, ordinal);
   for (size_t i = p->layout.value_size + 1; i < sizeof output.bytes; i++)
      find_require(output.bytes[i] == 0xa5,
                     "%s: ordinal %" PRIu64 ": output guard byte %zu changed",
                     p->name, ordinal, i);
   for (size_t i = 0; i < p->layout.value_size; i++)
      find_require(value[i] == (missing ? 0xa5 : expected[i]),
                     "%s: ordinal %" PRIu64 " equivalent %d missing %d: "
                     "value byte %zu expected %02x actual %02x", p->name,
                     ordinal, equivalent, missing, i,
                     (unsigned)(missing ? 0xa5 : expected[i]), (unsigned)value[i]);
   if (missing && check_errno)
      find_require(bptr_errno == BPTR_E_EMPTY_TREE,
                     "%s: missing ordinal %" PRIu64 ": changed stale errno to %d",
                     p->name, ordinal, bptr_errno);
}


void test_find_values(void)
{
   uint64_t queries = 0;

   started = 1;
   find_require(prepared == PROFILE_COUNT, "value profiles were not prepared");
   for (size_t i = 0; i < prepared; i++)
    {
      struct temp_image_result result;
      struct temp_records records;
      struct temp_order order;

      active = &profiles[i];
      records = (struct temp_records){active->stats.records, active, image_record};
      order = (struct temp_order){active, image_compare};
      progress_update("    value profiles: %s (%zu/%u)", active->name, i + 1,
                       PROFILE_COUNT);
      for (unsigned pass = 0; pass < 2; pass++)
       {
         tree = bptr_load(active->path, BPTR_CACHE_CAPACITY_MIN, compare);
         find_require(tree != NULL, "%s: bptr_load failed: %d", active->name,
                        bptr_errno);
         for (uint64_t n = 0; n < active->stats.records; n++)
          {
            uint64_t ordinal = pass == 0 ? n : active->stats.records - n - 1;
            query(ordinal, 0, 0, 0);
            queries++;
            if (active->layout.key_size > 2)
             {
               query(ordinal, 1, 0, 0);
               queries++;
             }
          }
         /* A cold traversal may clear errno while evicting. Repeating the
          * same query holds its root and leaf in the two-slot cache, so the
          * second miss isolates whether the missing-key branch sets errno. */
         query(0, 0, 1, 0);
         query(0, 0, 1, 1);
         query(active->stats.records - 1, 0, 1, 0);
         query(active->stats.records - 1, 0, 1, 1);
         queries += 4;
         close_tree();
         find_require(temp_image_verify(active->path, &active->layout, &records,
                                         &order, &shape, NULL, &result) == 0,
                        "%s: persisted verification: %s: %s", active->name,
                        result.invariant, result.detail);
       }
      find_require(remove(active->path) == 0, "%s: remove %s failed: %s",
                     active->name, active->path, strerror(errno));
      active->path[0] = '\0';
    }
   active = NULL;
   find_require(rmdir(directory) == 0, "value profiles: rmdir %s: %s",
                  directory, strerror(errno));
   directory[0] = '\0';
   complete = 1;
   progress_done("    value profiles: PASS (%u profiles, %" PRIu64 " queries)",
                  PROFILE_COUNT, queries);
}


void find_values_cleanup(void)
{
   int status = 0;

   if (!started || complete) return;
   if (tree != NULL)
    {
      status = bptr_unload(tree);
      if (status == 0 || bptr_errno == BPTR_E_FCLOSE) tree = NULL;
    }
   if (active != NULL && active->path[0] && access(active->path, F_OK) == 0)
    {
      fprintf(stderr, "find: retained failed value profile %s\n", active->path);
      remove_prepared(active->path);
    }
   else remove_prepared(NULL);
   if (status != 0)
      fprintf(stderr, "find values: teardown bptr_unload failed: %d\n", status);
   /* All later teardowns must leave the retained evidence untouched. */
   complete = 1;
}
