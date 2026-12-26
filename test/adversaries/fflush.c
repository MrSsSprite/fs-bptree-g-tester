#include "fault.h"
#include "bptree.h"
#include "bptr_internal.h"

static char filename[256];

struct bptr *checked_bptr_init(const char *path, _Bool lite, uint32_t size,
                               uint16_t key, uint16_t value, uint64_t cache,
                               int (*compare)(const void *, const void *))
{
   if (strlen(path) >= sizeof filename) exit(97);
   strcpy(filename, path);
   return bptr_init(path, lite, size, key, value, cache, compare);
}

static void flip(long offset)
{
   FILE *file = fopen(filename, "r+b");
   if (!file || fseek(file, offset, SEEK_SET)) exit(97);
   int byte = fgetc(file);
   if (byte == EOF || fseek(file, offset, SEEK_SET) ||
       fputc(byte ^ 1, file) == EOF || fclose(file)) exit(97);
}

int checked_bptr_unload(struct bptr *tree)
{
   _Bool lite = tree->is_lite;
   uint32_t size = tree->node_size;
   long root = (long)(tree->root_idx * size);
   int populated = tree->record_cnt == 2;
   int status = bptr_unload(tree);
   if (status || !populated) return status;

   /* Alter a single defined field only after the real close. */
   if (inject("header-count")) flip(16);
   if (lite && inject("leaf-value")) {
      FILE *file = fopen(filename, "rb");
      uint32_t leaf;
      if (!file || fseek(file, root + 64 + 4, SEEK_SET) ||
          fread(&leaf, sizeof leaf, 1, file) != 1 || fclose(file)) exit(97);
      flip((long)leaf * size + 64 + 2 * 4);
   }
   if (!lite && inject("wide-pointer")) {
      const uint16_t endian = 1;
      long upper = *(const unsigned char *)&endian ? 4 : 0;
      flip(root + 64 + 4 + 8 + upper);
   }
   return status;
}
