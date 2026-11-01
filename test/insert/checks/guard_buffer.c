/* Test the guard helper's own setup cleanup, with no core library linkage. */
#define _POSIX_C_SOURCE 200809L
#include "guard_buffer.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static int opens, closes, protects, unmaps, fail_protect;

int guard_test_open(const char *path, int flags, ...)
{
    int fd = open(path, flags);
    if (fd >= 0) opens++;
    return fd;
}
int guard_test_close(int fd) { closes++; return close(fd); }
int guard_test_munmap(void *address, size_t size) { unmaps++; return munmap(address, size); }
int guard_test_mprotect(void *address, size_t size, int protection)
{
    protects++;
    if (protects == fail_protect) { errno = EACCES; return -1; }
    return mprotect(address, size, protection);
}
static void require(int ok, const char *message)
{
    if (!ok) { fprintf(stderr, "guard buffer check: %s\n", message); exit(1); }
}

int main(void)
{
    unsigned char input[7] = {1, 2, 0, 4, 0xff, 6, 7};
    struct guarded_buffer buffer = {0};
    long page = sysconf(_SC_PAGESIZE);
    require(page > 0, "page size unavailable (setup failure)");
    require(guarded_buffer_create(&buffer, input, 0) == -1 && errno == EINVAL,
            "zero width did not report unsupported setup");
    require(guarded_buffer_create(&buffer, input, (size_t)page + 1) == -1 && errno == EINVAL,
            "oversized width did not report unsupported setup");
    require(opens == 0 && !buffer.mapping, "unsupported width acquired resources");
    for (int failure = 1; failure <= 2; failure++) {
        opens = closes = protects = unmaps = 0;
        fail_protect = failure;
        require(guarded_buffer_create(&buffer, input, sizeof input) == -1 && errno == EACCES,
                "mprotect setup failure was not reported");
        require(opens == closes && opens <= 1 && unmaps == 1 && !buffer.mapping && !buffer.data,
                "partial setup leaked its mapping or descriptor");
    }
    fail_protect = 0;
    opens = closes = protects = unmaps = 0;
    require(guarded_buffer_create(&buffer, input, sizeof input) == 0, "valid setup failed");
    require(buffer.mapping_size == 2 * (size_t)page &&
            buffer.data + sizeof input == buffer.mapping + page &&
            !memcmp(buffer.data, input, sizeof input), "input placement/content differs");
    require(guarded_buffer_destroy(&buffer) == 0 && guarded_buffer_destroy(&buffer) == 0,
            "destroy was not idempotent");
    require(opens == closes && unmaps == 1 && !buffer.mapping && !buffer.mapping_size && !buffer.data,
            "successful setup/destroy did not release ownership");
    puts("insert guard buffer: page placement, unsupported widths and setup cleanup: PASS");
    return 0;
}
