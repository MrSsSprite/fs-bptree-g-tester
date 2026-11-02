#ifndef FIND_VALUES_H
#define FIND_VALUES_H

/* Prepare core-independent fixtures before Unity establishes its abort frame. */
int find_values_prepare(void);
void test_find_values(void);
/* Release live handles after an assertion; preserve the failed profile image. */
void find_values_cleanup(void);

#endif
