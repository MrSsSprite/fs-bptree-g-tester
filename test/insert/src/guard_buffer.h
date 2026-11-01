#ifndef INSERT_GUARD_BUFFER_H
#define INSERT_GUARD_BUFFER_H
#include <stddef.h>

struct guarded_buffer {
    unsigned char *mapping;
    size_t mapping_size;
    const unsigned char *data;
};

/* Initialize out to zero. Nonzero widths through one page are supported;
 * unsupported widths/setup failures return -1 with errno, never test success.
 * Input ends at a read-only page boundary followed by an inaccessible page. */
int guarded_buffer_create(struct guarded_buffer *out, const void *source, size_t size);
int guarded_buffer_destroy(struct guarded_buffer *buffer);
#endif
