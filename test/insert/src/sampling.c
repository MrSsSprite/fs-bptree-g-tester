#include "sampling.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_DEPTH = 8 };
struct leaf { uint32_t path[MAX_DEPTH], keys; size_t offset; };
struct catalog {
    const struct temp_image_shape *shape;
    struct leaf *leaves;
    size_t count, offset;
    uint32_t leaf_keys, branch_keys;
};

static uint32_t keys_at(const struct catalog *c, const uint32_t *path, size_t depth)
{
    for (size_t i = 0; i < c->shape->override_count; i++) {
        const struct temp_occupancy *o = &c->shape->overrides[i];
        if (o->depth == depth && (!depth || !memcmp(o->path, path, depth * sizeof *path)))
            return o->keys;
    }
    return depth + 1 == c->shape->height ? c->leaf_keys : c->branch_keys;
}

static void walk(struct catalog *c, uint32_t *path, size_t depth)
{
    uint32_t keys = keys_at(c, path, depth);
    if (depth + 1 == c->shape->height) {
        struct leaf *leaf = &c->leaves[c->count++];
        memcpy(leaf->path, path, depth * sizeof *path);
        leaf->keys = keys;
        leaf->offset = c->offset;
        c->offset += keys;
    } else {
        for (uint32_t i = 0; i <= keys; i++) {
            path[depth] = i;
            walk(c, path, depth + 1);
        }
    }
}

static int add(size_t *gaps, size_t capacity, size_t *count, size_t gap)
{
    for (size_t i = 0; i < *count; i++) if (gaps[i] == gap) return 0;
    if (*count == capacity) return 1;
    gaps[(*count)++] = gap;
    return 0;
}

static int compare_size(const void *left, const void *right)
{
    size_t a = *(const size_t *)left, b = *(const size_t *)right;
    return (a > b) - (a < b);
}

int insert_sample_gaps(const struct temp_layout *layout, const struct temp_image_shape *shape,
                       size_t *gaps, size_t capacity, size_t *count,
                       char *reason, size_t reason_size)
{
    struct temp_image_stats stats;
    struct temp_image_result result;
    struct catalog c = {0};
    unsigned char *selected = NULL;
    uint32_t path[MAX_DEPTH] = {0};
    int status = 1;
    *count = 0;
    if (temp_image_plan(layout, shape, &stats, &result) != 0) {
        snprintf(reason, reason_size, "plan: %s: %s", result.invariant, result.detail);
        return 1;
    }
    if (!shape->height || shape->height > MAX_DEPTH || stats.leaves > 2048 ||
        stats.records > 10000) {
        snprintf(reason, reason_size, "sampling requires height 1..8 and bounded fixtures");
        return 1;
    }
    c.shape = shape;
    c.leaf_keys = (layout->node_size - 64) / (layout->key_size + layout->value_size);
    uint32_t pointer = layout->is_lite ? 4 : 8;
    c.branch_keys = (layout->node_size - 64 - pointer) / (layout->key_size + pointer);
    c.leaves = calloc((size_t)stats.leaves, sizeof *c.leaves);
    selected = calloc((size_t)stats.leaves, 1);
    if (!c.leaves || !selected) {
        snprintf(reason, reason_size, "sampler allocation failed");
        goto done;
    }
    walk(&c, path, 0);
    if (c.count != stats.leaves || c.offset != stats.records) {
        snprintf(reason, reason_size, "fixture catalog disagrees with independent plan");
        goto done;
    }
    size_t depth = shape->height - 1;
    selected[0] = selected[c.count - 1] = 1;
    /* For each realized projection choose its first and last leaf. Diagonal
     * pairs also cover all single-level child roles in two-level fixtures. */
    for (size_t a = 0; a < depth; a++) for (size_t b = a; b < depth; b++) {
        for (size_t i = 0; i < c.count; i++) {
            size_t first = i, last = i;
            for (size_t j = 0; j < c.count; j++) {
                if (c.leaves[i].path[a] != c.leaves[j].path[a] ||
                    c.leaves[i].path[b] != c.leaves[j].path[b]) continue;
                if (j < first) first = j;
                if (j > last) last = j;
            }
            selected[first] = selected[last] = 1;
        }
    }
    for (size_t o = 0; o < shape->override_count; o++) {
        const struct temp_occupancy *override = &shape->overrides[o];
        size_t first = c.count, last = c.count;
        for (size_t i = 0; i < c.count; i++) {
            if (override->depth && memcmp(override->path, c.leaves[i].path,
                                          override->depth * sizeof *path)) continue;
            if (first == c.count) first = i;
            last = i;
        }
        if (first != c.count) selected[first] = selected[last] = 1;
    }
    if (add(gaps, capacity, count, 0) ||
        add(gaps, capacity, count, (size_t)stats.records)) goto full;
    for (size_t i = 0; i < c.count; i++) {
        if (!selected[i]) continue;
        const struct leaf *leaf = &c.leaves[i];
        size_t positions[] = {1, (leaf->keys + 1) / 2, leaf->keys};
        for (size_t j = 0; j < sizeof positions / sizeof *positions; j++)
            if (add(gaps, capacity, count, leaf->offset + positions[j])) goto full;
    }
    qsort(gaps, *count, sizeof *gaps, compare_size);
    status = 0;
    goto done;
full:
    snprintf(reason, reason_size, "gap output buffer is too small");
done:
    free(selected);
    free(c.leaves);
    return status;
}
