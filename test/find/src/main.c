/*----------------------------- Private Includes -----------------------------*/
#include "find.h"
#include "values.h"
#include "unity.h"
#include <stdio.h>
#include <stdlib.h>
/*--------------------------- Private Includes END ---------------------------*/

void setUp(void) { }
void tearDown(void) { find_values_cleanup(); find_cleanup(); }

/*----------------------------------- MAIN -----------------------------------*/
int main(int argc, char *argv[])
{
   const char *dir = argc == 2 ? argv[1] : TEMPLATES_DEFAULT_DIR;
   const struct template *templates;
   size_t count;
   char reason[PATH_MAX + 128];
   int status;

   puts("Test Unit: find");
   if (argc > 2)
    {
      fprintf(stderr, "usage: %s [TEMPLATE_DIR]\n", argv[0]);
      return EXIT_FAILURE;
    }
   if (argc == 2)
      printf("find: using the templates in %s\n", dir);
   else
      printf("find: no template directory given; using the default %s\n", dir);

   status = templates_load_dir(dir, reason, sizeof reason);
   if (status == TEMPLATES_E_DIR || status == TEMPLATES_E_EMPTY)
    {
      fprintf(stderr, "find: warning: nothing to test: %s\n", reason);
      return EXIT_SUCCESS;
    }
   if (status != TEMPLATES_OK)
    {
      fprintf(stderr, "find: %s\n", reason);
      return EXIT_FAILURE;
    }

   templates = templates_get(&count);
   if (find_values_prepare() != 0)
    {
      templates_cleanup();
      return EXIT_FAILURE;
    }
   UNITY_BEGIN();
   RUN_TEST(test_find_empty);
   RUN_TEST(test_find_values);
   for (size_t i = 0; i < count; i++)
    {
      find_template = &templates[i];
      RUN_TEST(test_find_hits);
      RUN_TEST(test_find_misses);
      RUN_TEST(test_find_release);
      RUN_TEST(test_find_cache_failures);
      RUN_TEST(test_find_io_failures);
    }
   status = UNITY_END();
   find_values_cleanup();
   templates_cleanup();
   return status;
}
/*--------------------------------- MAIN END ---------------------------------*/
