#include "extended.h"
#include "harness.h"
#include "scenarios.h"
#include <stdint.h>
#include <string.h>

static int compare_i64(const void *left, const void *right)
{
    int64_t a, b;
    memcpy(&a, left, sizeof a);
    memcpy(&b, right, sizeof b);
    return a < b ? -17 : a > b ? 31 : 0;
}

static int compare_wide(const void *left, const void *right)
{
    int result = memcmp(left, right, 257);
    return result < 0 ? -17 : result > 0 ? 31 : 0;
}

/* Long keys share a prefix and differ at the very end. Values have no zero
 * bytes, so accidental clearing cannot match the expected payload. */
static void make_key(unsigned char *key, size_t width, uint64_t id)
{
    if (width == 8) {
        int64_t value = (int64_t)id;
        memcpy(key, &value, sizeof value);
    } else {
        memset(key, 0x9c, width);
        for (size_t i = 0; i < sizeof id; i++) {
            key[width - 1 - i] = (unsigned char)id;
            id >>= 8;
        }
    }
}

static void make_value(unsigned char *value, size_t width, uint64_t id)
{
    for (size_t i = 0; i < width; i++)
        value[i] = (unsigned char)(1 + (id * 37 + i * 17) % 255);
}

void test_insert_layouts(void)
{
    static const struct { uint32_t size; uint16_t key, value; } layouts[] = {
        {112, 8, 8},       /* odd capacity 3 */
        {144, 8, 8},       /* odd capacity 5 */
        {128, 8, 16},      /* capacity 2; historical two-insert regression */
        {512, 8, 8},       /* ordinary block size, capacity 28 */
        {8192, 257, 513}   /* both widths exceed an 8-bit size */
    };
    for (unsigned lite = 0; lite < 2; lite++) {
        if (insert_scenario_layout >= 0 && lite != (unsigned)insert_scenario_layout) continue;
        for (size_t layout = 0; layout < sizeof layouts / sizeof *layouts; layout++) {
            struct insert_config config = {
                {layouts[layout].size, layouts[layout].key,
                 layouts[layout].value, lite}, 128,
                layouts[layout].key == 8 ? compare_i64 : compare_wide,
                layouts[layout].key == 8 ? "i64-asc" : "bytes-nonunit", 0
            };
            size_t capacity = (config.layout.node_size - 64) /
                              (config.layout.key_size + config.layout.value_size);
            /* Every gap immediately below, at, and beyond root-leaf capacity.
             * The post-split cases check logical results without fixing shape. */
            for (size_t count = capacity - 1; count <= capacity + 1; count++) {
                for (size_t gap = 0; gap <= count; gap++) {
                    unsigned char key[257], value[513];
                    char name[160];
                    snprintf(name, sizeof name, "layout-%u-%u-%u-%u-n%zu-gap%zu",
                             lite, config.layout.node_size, config.layout.key_size,
                             config.layout.value_size, count, gap);
                    insert_begin(name, &config);
                    insert_create();
                    for (size_t i = 0; i < count; i++) {
                        make_key(key, config.layout.key_size, 4 * i + 4);
                        make_value(value, config.layout.value_size, i + 10);
                        insert_apply(key, value);
                    }
                    make_key(key, config.layout.key_size, 4 * gap + 2);
                    make_value(value, config.layout.value_size, gap + 100);
                    insert_apply(key, value);
                    memset(value, 0xdd, config.layout.value_size);
                    insert_apply(key, value);
                    insert_checkpoint(1);
                    make_key(key, config.layout.key_size, 4 * gap + 3);
                    make_value(value, config.layout.value_size, gap + 200);
                    insert_apply(key, value);
                    insert_finish();
                }
            }
        }
        struct insert_config regression = {{128, 8, 16, lite}, 128,
                                           compare_i64, "i64-asc", 0};
        char name[80];
        int64_t key = 20;
        unsigned char value[16];
        snprintf(name, sizeof name, "two-insert-regression-%u", lite);
        insert_begin(name, &regression);
        insert_create();
        for (size_t i = 0; i < sizeof value; i++) value[i] = (unsigned char)(0x40 + i);
        insert_apply(&key, value);
        key = 10;
        memset(value, 0xee, sizeof value);
        insert_apply(&key, value);
        insert_finish();
    }
}
