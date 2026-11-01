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

static int compare_i64_desc(const void *left, const void *right)
{
    return -compare_i64(left, right);
}

static int compare_three(const void *left, const void *right)
{
    int result = memcmp(left, right, 3);
    return result < 0 ? -17 : result > 0 ? 31 : 0;
}

static void permutation(size_t *order, size_t count, uint64_t seed)
{
    uint64_t state = seed ? seed : UINT64_C(0x319642b2d24d8ec3);
    for (size_t i = 0; i < count; i++) order[i] = i;
    for (size_t i = count; i > 1; i--) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        size_t position = (size_t)(state % i);
        size_t saved = order[i - 1];
        order[i - 1] = order[position];
        order[position] = saved;
    }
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

void test_insert_batches(void)
{
    enum { COUNT = 192, BATCH = 48 };
    for (unsigned lite = 0; lite < 2; lite++) {
        if (insert_scenario_layout >= 0 && lite != (unsigned)insert_scenario_layout) continue;
        for (unsigned small = 0; small < 2; small++) {
            for (unsigned mode = 0; mode < 3; mode++) {
                struct insert_config config = {{128, 8, 8, lite}, small ? 16 : 4096,
                                               compare_i64, "i64-asc", 0};
                size_t order[COUNT];
                char name[100];
                unsigned char value[8];
                if (mode == 2) permutation(order, COUNT, insert_seed ^ (lite * 7 + small));
                else for (size_t i = 0; i < COUNT; i++)
                    order[i] = mode == 0 ? i : COUNT - 1 - i;
                snprintf(name, sizeof name, "batch-%u-cache%u-order%u", lite,
                         (unsigned)config.cache, mode);
                insert_begin(name, &config);
                insert_create();
                for (size_t i = 0; i < COUNT; i++) {
                    int64_t key = (int64_t)(order[i] * 4);
                    make_value(value, sizeof value, order[i] + 40);
                    insert_apply_unobserved(&key, value);
                    memset(value, 0xee, sizeof value);
                    if (i % 7 == 0) insert_apply_unobserved(&key, value);
                    if ((i + 1) % BATCH == 0) {
                        insert_check_live();
                        if (i + 1 != COUNT) insert_checkpoint(1);
                    }
                }
                insert_require(!small || insert_state.tree->node_cnt > config.cache,
                               "batch working set did not exceed the small cache");
                /* Old keys remain first-insert-wins after all four batches. */
                for (size_t i = 0; i < COUNT; i++) {
                    int64_t key = (int64_t)(i * 4);
                    memset(value, 0x5a, sizeof value);
                    insert_apply_unobserved(&key, value);
                }
                insert_finish();
            }
        }
    }
}

void test_insert_instances(void)
{
    for (unsigned lite = 0; lite < 2; lite++) {
        if (insert_scenario_layout >= 0 && lite != (unsigned)insert_scenario_layout) continue;
        /* Vary widths in one run and direction with identical widths in the
         * other. Reloading either case must leave its dirty peer usable. */
        for (unsigned mixed = 0; mixed < 2; mixed++) {
            struct insert_config configs[2] = {
                {{128, 8, 8, lite}, 4096, compare_i64, "i64-asc", 0},
                {{144, 8, 8, !lite}, 16, compare_i64_desc, "i64-desc", 0}
            };
            if (mixed) {
                configs[1].layout = (struct temp_layout){128, 3, 7, !lite};
                configs[1].compare = compare_three;
                configs[1].profile = "bytes-nonunit";
            }
            for (unsigned context = 0; context < 2; context++) {
                char name[100];
                insert_select(context);
                snprintf(name, sizeof name, "instances-%u-%u-tree%u", lite, mixed, context);
                insert_begin(name, &configs[context]);
                insert_create();
            }
            for (size_t i = 0; i < 96; i++) {
                for (unsigned turn = 0; turn < 2; turn++) {
                    unsigned context = (unsigned)((turn + i) % 2);
                    unsigned char key[8], value[8];
                    const struct insert_config *config = &configs[context];
                    insert_select(context);
                    if (config->layout.key_size == 8) make_key(key, 8, i * 4);
                    else { key[0] = 0x80; key[1] = 0; key[2] = (unsigned char)i; }
                    make_value(value, config->layout.value_size, i + context * 300);
                    insert_apply_unobserved(key, value);
                    if (i % 9 == 0) {
                        memset(value, 0xcc, config->layout.value_size);
                        insert_apply_unobserved(key, value);
                    }
                }
                if (i == 31 || i == 63) {
                    insert_select(i == 31 ? 0 : 1);
                    insert_check_live();
                    insert_checkpoint(1);
                    /* Resume the peer immediately, before reading the newly
                     * loaded tree, so both lifecycles remain interleaved. */
                    insert_select(i == 31 ? 1 : 0);
                    insert_check_live();
                }
            }
            for (unsigned context = 0; context < 2; context++) {
                insert_select(context);
                insert_finish();
            }
            insert_select(0);
        }
    }
}
