#ifndef TEST_FAULT_H
#define TEST_FAULT_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Fire once. The driver requires this marker AND the right Unity failure. */
static int inject(const char *mode)
{
   static int fired;
   const char *selected = getenv("BPTR_TEST_FAULT");
   if (fired || !selected || strcmp(selected, mode)) return 0;
   fired = 1;
   fprintf(stderr, "injected %s\n", mode);
   return 1;
}
#endif
