/* Check projected path coverage independently of the sampler's catalog. */
#include "sampling.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void require(int condition, const char *message)
{
    if (!condition) { fprintf(stderr, "insert sampler: %s\n", message); exit(1); }
}

static void full(_Bool lite, uint32_t height)
{
    struct temp_layout layout = {128, 8, 8, lite};
    struct temp_image_shape shape = {height, NULL, 0};
    size_t gaps[8192], count, fan = lite ? 6 : 4, leaves = 1;
    char reason[400];
    unsigned char seen[4][4][6][6] = {{{{0}}}};
    for (uint32_t i = 1; i < height; i++) leaves *= fan;
    require(insert_sample_gaps(&layout, &shape, gaps, 8192, &count,
                               reason, sizeof reason) == 0, reason);
    require(count > 9 && gaps[0] == 0 && gaps[count - 1] == leaves * 4,
            "missing endpoints or no improvement over old global samples");
    for (size_t i = 0; i < count; i++) {
        require(i == 0 || gaps[i] > gaps[i - 1], "samples must be sorted and unique");
        require(gaps[i] <= leaves * 4, "out-of-range sample");
        if (!gaps[i]) continue;
        size_t leaf = (gaps[i] - 1) / 4, path[4];
        for (size_t depth = height - 1; depth-- != 0;) {
            path[depth] = leaf % fan;
            leaf /= fan;
        }
        for (size_t a = 0; a < height - 1; a++)
            for (size_t b = a; b < height - 1; b++)
                seen[a][b][path[a]][path[b]] = 1;
    }
    for (size_t a = 0; a < height - 1; a++)
        for (size_t b = a + 1; b < height - 1; b++)
            for (size_t x = 0; x < fan; x++) for (size_t y = 0; y < fan; y++)
                require(seen[a][b][x][y], "missing feasible pair of child positions");
}

int main(void)
{
    for (unsigned lite = 0; lite < 2; lite++) {
        for (uint32_t height = 3; height <= 5; height++) full(lite, height);
        struct temp_layout layout = {128, 8, 8, lite};
        uint32_t path[] = {1, 1, 1};
        struct temp_occupancy leaf = {path, 3, 2};
        struct temp_image_shape shape = {4, &leaf, 1};
        size_t gaps[8192], count, fan = lite ? 6 : 4;
        char reason[400];
        require(insert_sample_gaps(&layout, &shape, gaps, 8192, &count,
                                   reason, sizeof reason) == 0, reason);
        /* No earlier leaf is overridden: offset is computed directly. The
         * all-middle path is not a first/last projection representative. */
        size_t offset = (fan * fan + fan + 1) * 4;
        int anchored = 0;
        for (size_t i = 0; i < count; i++) anchored |= gaps[i] == offset + 1;
        require(anchored, "sparse override lost its own leaf anchor");
        require(insert_sample_gaps(&layout, &shape, gaps, 1, &count,
                                   reason, sizeof reason) != 0 && strstr(reason, "small"),
                "insufficient output capacity silently passed");
    }
    puts("insert sampler: pairwise child roles, sparse anchors and bounded output: PASS");
    return 0;
}
