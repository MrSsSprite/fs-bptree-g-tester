/* One fresh process and directory per probe. The process exits without
 * retrying a failed close or relying on the state of a partially written
 * file. RLIMIT_FSIZE applies only here and the parent captures diagnostics
 * through pipes. */
#define _POSIX_C_SOURCE 200809L
#include "bptree.h"
#include "bptr_internal.h"
#include "bptr_node.h"
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

static int compare(const void *left, const void *right)
{
   return memcmp(left, right, 8);
}

int main(int argc, char **argv)
{
   if (argc != 3) return 2;
   int node = !strcmp(argv[1], "node");
   int header = !strcmp(argv[1], "header");
   if (!node && !header && strcmp(argv[1], "tree")) return 2;
   struct bptr *tree = bptr_init("probe.bptr", !strcmp(argv[2], "lite"),
                                 128, 8, 8, 4, compare);
   if (!tree) return 3;
   uint64_t key = 42, value = 93;
   if (!header && bptr_insert(tree, &key, &value)) return 4;
   struct bptr_node *root = NULL;
   if (node) {
      root = bptr_node_fetch(tree, tree->root_idx);
      if (!root || !root->is_dirty) return 5;
   }

   /* Permit the header alone in the dirty-node cases. For an empty
    * tree deny the header write itself. */
   struct rlimit limit;
   if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR || getrlimit(RLIMIT_FSIZE, &limit))
      return 6;
   limit.rlim_cur = header ? 0 : 128;
   if (setrlimit(RLIMIT_FSIZE, &limit)) return 7;
   int status = node ? bptr_node_flush(tree, root) : bptr_unload(tree);
   if (status != BPTR_E_FACCESS) {
      fprintf(stderr, "%s: expected file access error, got %d\n", argv[1], status);
      return 1;
   }
   if (node && !root->is_dirty) {
      fputs("failed write marked the node clean\n", stderr);
      return 1;
   }
   _exit(0);
}
