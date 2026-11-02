#ifndef FIND_H
#define FIND_H

#include "templates.h"
#include "bptr_node.h"
#include <stddef.h>

/* Teardown owns handles and every acquired reference across Unity longjmps. */
struct find_state
{
   const struct template *tmpl;
   struct bptr *tree;
   struct bptr_node *refs[4];
   char dir[PATH_MAX], path[PATH_MAX];
   uint64_t records, hits, misses;
};

extern const struct template *find_template;
extern struct find_state find_state;

void find_require(_Bool ok, const char *format, ...);
void find_path_prepare(void);
void find_prepare(void);
void find_close(void);
void find_reopen(void);
void find_finish(void);
void find_discard(void);
void find_cleanup(void);
int64_t find_key(uint64_t ordinal);
/* Seeds stale errno, checks input/guards, exact value and failure preservation.
 * Fetch/empty errors publish their error. Only a single-leaf miss checks errno
 * preservation: successful eviction during taller walks may clear errno. */
void find_check(int64_t key, int expected_status, const char *phase);

void test_find_empty(void);
void test_find_hits(void);
void test_find_misses(void);
void test_find_release(void);
void test_find_cache_failures(void);
void test_find_io_failures(void);

#endif
