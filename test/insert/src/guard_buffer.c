#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#define _DEFAULT_SOURCE 1
#include "guard_buffer.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

int guarded_buffer_create(struct guarded_buffer *out, const void *source, size_t size)
{
    long page_long = sysconf(_SC_PAGESIZE);
    if (page_long <= 0) { errno = EINVAL; return -1; }
    size_t page = (size_t)page_long;
    if (!size || size > page || page > SIZE_MAX / 2) { errno = EINVAL; return -1; }
    int fd = -1, extra = 0;
#if defined(MAP_ANONYMOUS)
    extra = MAP_ANONYMOUS;
#elif defined(MAP_ANON)
    extra = MAP_ANON;
#else
    fd = open("/dev/zero", O_RDWR);
    if (fd < 0) return -1;
#endif
    unsigned char *mapping = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | extra, fd, 0);
    int saved_errno = errno;
    if (fd >= 0) (void)close(fd);
    if (mapping == MAP_FAILED) { errno = saved_errno; return -1; }
    if (mprotect(mapping + page, page, PROT_NONE)) goto fail;
    unsigned char *data = mapping + page - size;
    memcpy(data, source, size);
    if (mprotect(mapping, page, PROT_READ)) goto fail;
    out->mapping = mapping;
    out->mapping_size = 2 * page;
    out->data = data;
    return 0;
fail:
    saved_errno = errno;
    (void)munmap(mapping, 2 * page);
    errno = saved_errno;
    return -1;
}

int guarded_buffer_destroy(struct guarded_buffer *buffer)
{
    if (!buffer->mapping) return 0;
    if (munmap(buffer->mapping, buffer->mapping_size)) return -1;
    memset(buffer, 0, sizeof *buffer);
    return 0;
}
