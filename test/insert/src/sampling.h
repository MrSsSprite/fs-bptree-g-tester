#ifndef INSERT_SAMPLING_H
#define INSERT_SAMPLING_H
#include "temp_image.h"

/* Select realizable gaps from fixture geometry, without loading the tree.
 * Every feasible pair of child positions at distinct levels is represented;
 * sparse overrides additionally anchor their first and last descendant leaf.
 * Callers own the output. No exact post-insertion topology is prescribed. */
int insert_sample_gaps(const struct temp_layout *, const struct temp_image_shape *,
                       size_t *gaps, size_t capacity, size_t *count,
                       char *reason, size_t reason_size);
#endif
