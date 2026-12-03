/*
 * model_hashmap — lc_hashmap against a plain model.
 *
 * The model is a list of the keys and values the map should hold, found by
 * a hash of its own (djb2) through chains, so it shares nothing with
 * lc_hashmap's Robin Hood table but the keys. The input is a list of
 * operations, each run on both:
 *
 *   SET             lc_hashmap_set of a key and a value, which may be
 *                   NULL; a key already there takes the new value
 *   GET, CONTAINS   lc_hashmap_get and lc_hashmap_contains: the model's
 *                   value, or NULL and false for a key it lacks
 *   REMOVE          lc_hashmap_remove: the value removed, or NULL
 *   ITERATE         lc_hashmap_iterate, whose function stops it after as
 *                   many entries as the input says, or none: each key it
 *                   is given is in the model with its value, and is given
 *                   once, and a whole pass gives every key
 *   ITERATE_REMOVE  lc_hashmap_iterate whose function removes the key it
 *                   is given when the input says so (see below)
 *   FILL            up to 255 keys set in a row, so the table grows
 *   CLEAR           lc_hashmap_destroy, then lc_hashmap_create
 *
 * A key is one of 256 short ones ("k0" to "k255"), which collide often, or
 * up to 16 bytes of the input with no NUL. Each is passed from a block of
 * malloc's that is freed after the call, so ASan stops a map that keeps
 * the caller's pointer instead of its own copy.
 *
 * After each operation lc_hashmap_count must be the model's count, and
 * after each that can change the table, the table must keep its
 * invariants (check_table): a capacity of 0 with no entries, or
 * a power of two of at least 16, filled to at most 75%; as many occupied
 * slots as the count; each entry's distance its slot's distance from the
 * slot its cached hash picks; and no entry further from its slot than one
 * more than the entry before it, which lc_hashmap_get's early stop needs.
 * At the end of the input every key of the model must be found with its
 * value, and lc_hashmap_destroy must free every block, which LeakSanitizer
 * checks.
 *
 * Known defects of lightc it allows, by their ids, so the item that
 * fixes one deletes its allowance:
 *
 *   DS-hashmap-iter-remove  removing the current key from inside
 *                   lc_hashmap_iterate moves the next entry back into the
 *                   current slot, which the iteration then passes, so it
 *                   skips that entry; C.4 closes it. Until then a pass of
 *                   ITERATE_REMOVE need not give each key exactly once:
 *                   the target checks only that each key given is in the
 *                   model with its value, that each removal removes it,
 *                   and the count and invariants after.
 *
 * Input, read with tests/fuzz/fuzz.h: operations until the input ends,
 * each a byte whose value modulo MAP_KINDS is its kind, then its
 * arguments, as the functions below read them. tests/fuzz/seeds.sh writes
 * inputs of this form.
 */
#define _GNU_SOURCE
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lightdata/hashmap.h>

#include "fuzz.h"

#define TARGET "model_hashmap"

/* The allowances of known defects: the item that fixes one sets it to 0
 * and then deletes it. */
#define ALLOW_DS_HASHMAP_ITER_REMOVE 1   /* DS-hashmap-iter-remove, closed by C.4 */

#define MAX_OPS 2000
#define MAX_KEY 16
#define MAX_FILLS 8
#define MODEL_MAX 4096
#define MODEL_BUCKETS 1024

enum kind {
    MAP_SET, MAP_GET, MAP_CONTAINS, MAP_REMOVE, MAP_ITERATE,
    MAP_ITERATE_REMOVE, MAP_FILL, MAP_CLEAR, MAP_KINDS
};

/* --- The model: entries in chains of a djb2 hash --- */

typedef struct {
    char key[MAX_KEY + 8];
    void *value;
    int next;          /* the next entry of its chain, or of the free list */
    bool live;
    uint32_t visits;   /* times the pass going on gave it */
} model_entry;

static model_entry model[MODEL_MAX];
static int buckets[MODEL_BUCKETS];
static int free_list;     /* entries removed, to use again, or -1 */
static size_t model_count;
/* The entries used since the model was cleared are those below model_top,
 * so the loops over the model end there. */
static int model_top;

static uint32_t model_hash(const char *key) {
    uint32_t h = 5381;
    for (; *key; key++) h = h * 33 + (uint8_t)*key;
    return h % MODEL_BUCKETS;
}

static void model_clear(void) {
    for (int i = 0; i < MODEL_BUCKETS; i++) buckets[i] = -1;
    for (int i = 0; i < model_top; i++) model[i].live = false;
    free_list = -1;
    model_count = 0;
    model_top = 0;
}

static model_entry *model_find(const char *key) {
    for (int i = buckets[model_hash(key)]; i >= 0; i = model[i].next)
        if (strcmp(model[i].key, key) == 0) return &model[i];
    return NULL;
}

/* Set key to value; false when the model is full and key is new. */
static bool model_set(const char *key, void *value) {
    model_entry *e = model_find(key);
    if (e != NULL) {
        e->value = value;
        return true;
    }
    int i;
    if (free_list >= 0) {
        i = free_list;
        free_list = model[i].next;
    } else if (model_top < MODEL_MAX) {
        i = model_top++;
    } else {
        return false;
    }
    uint32_t h = model_hash(key);
    snprintf(model[i].key, sizeof model[i].key, "%s", key);
    model[i].value = value;
    model[i].live = true;
    model[i].visits = 0;
    model[i].next = buckets[h];
    buckets[h] = i;
    model_count++;
    return true;
}

static void model_remove(const char *key) {
    int *link = &buckets[model_hash(key)];
    for (int i = *link; i >= 0; link = &model[i].next, i = *link) {
        if (strcmp(model[i].key, key) != 0) continue;
        *link = model[i].next;
        model[i].live = false;
        model[i].next = free_list;
        free_list = i;
        model_count--;
        return;
    }
}

/* --- The map's table --- */

static void check_table(const lc_hashmap *map, const char *after) {
    if (map->capacity == 0) {
        if (map->entries != NULL || map->count != 0)
            fuzz_fail(TARGET, "after %s: capacity 0 with entries %p and count %zu", after, (void *)map->entries, map->count);
        return;
    }
    size_t capacity = map->capacity, mask = capacity - 1;
    if (capacity < 16 || (capacity & mask) != 0)
        fuzz_fail(TARGET, "after %s: capacity %zu is no power of two of at least 16", after, capacity);
    if (map->count * 100 > capacity * 75)
        fuzz_fail(TARGET, "after %s: %zu entries fill more than 75%% of %zu slots", after, map->count, capacity);
    size_t occupied = 0;
    for (size_t i = 0; i < capacity; i++) {
        const lc_hashmap_entry *e = &map->entries[i];
        if (e->key == NULL) continue;
        occupied++;
        size_t distance = (i - (e->hash & mask)) & mask;
        if (e->distance != distance)
            fuzz_fail(TARGET, "after %s: slot %zu, key \"%s\", has distance %" PRIu32 ", %zu from its slot",
                      after, i, e->key, e->distance, distance);
        if (e->distance > 0) {
            const lc_hashmap_entry *before = &map->entries[(i - 1) & mask];
            if (before->key == NULL || before->distance + 1 < e->distance)
                fuzz_fail(TARGET, "after %s: slot %zu has distance %" PRIu32 " after %s of distance %" PRIu32,
                          after, i, e->distance, before->key ? "an entry" : "an empty slot", before->distance);
        }
    }
    if (occupied != map->count)
        fuzz_fail(TARGET, "after %s: %zu slots occupied, count %zu", after, occupied, map->count);
}

static void check_count(const lc_hashmap *map, const char *after) {
    if (lc_hashmap_count(map) != model_count)
        fuzz_fail(TARGET, "after %s: lc_hashmap_count is %zu, the model holds %zu", after, lc_hashmap_count(map), model_count);
}

/* Every key of the model, found with its value. */
static void check_contents(const lc_hashmap *map, const char *after) {
    for (int i = 0; i < model_top; i++) {
        if (!model[i].live) continue;
        if (!lc_hashmap_contains(map, model[i].key) || lc_hashmap_get(map, model[i].key) != model[i].value)
            fuzz_fail(TARGET, "after %s: key \"%s\" is not found with its value", after, model[i].key);
    }
}

/* --- Keys --- */

/* A key of the input, in a block of malloc's of its exact size, which the
 * caller frees after the call: one of "k0" to "k255", or up to MAX_KEY
 * bytes of the input with no NUL, as a C string. */
static char *take_key(fuzz_input *in) {
    char text[MAX_KEY + 8];
    uint8_t spec = fuzz_take_u8(in);
    if (spec & 1) {
        snprintf(text, sizeof text, "k%u", (unsigned)fuzz_take_u8(in));
    } else {
        size_t got;
        const uint8_t *bytes = fuzz_take_bytes(in, (spec >> 1) % (MAX_KEY + 1), &got);
        size_t n = 0;
        for (size_t i = 0; i < got; i++)
            if (bytes[i] != 0) text[n++] = (char)bytes[i];
        text[n] = '\0';
    }
    char *key = strdup(text);
    if (key == NULL) abort();
    return key;
}

static uintptr_t next_value = 1;

/* A value: a new non-NULL pointer, or NULL when the input says so. */
static void *take_value(fuzz_input *in) {
    if (fuzz_take_u8(in) % 8 == 0) return NULL;
    return (void *)(next_value++ * 16);
}

/* --- Iteration --- */

typedef struct {
    lc_hashmap *map;
    size_t given;
    size_t stop_after;     /* 0: never */
    uint64_t remove_mask;  /* ITERATE_REMOVE: remove the nth key given when bit n % 64 is set */
    bool removing;
    bool removed_any;
} pass;

static bool visit(const char *key, void *value, void *user_data) {
    pass *p = user_data;
    model_entry *e = model_find(key);
    if (e == NULL)
        fuzz_fail(TARGET, "lc_hashmap_iterate gave key \"%s\", which the map should not hold", key);
    if (e->value != value)
        fuzz_fail(TARGET, "lc_hashmap_iterate gave key \"%s\" with value %p, not %p", key, value, e->value);
    e->visits++;
    size_t n = p->given++;
    if (p->removing && (p->remove_mask >> (n % 64) & 1)) {
        /* Remove the key given, by a copy of it, as the map frees its own. */
        char copy[MAX_KEY + 8];
        snprintf(copy, sizeof copy, "%s", key);
        void *removed = lc_hashmap_remove(p->map, copy);
        if (removed != e->value)
            fuzz_fail(TARGET, "lc_hashmap_remove of \"%s\" inside lc_hashmap_iterate gave %p, not %p", copy, removed, e->value);
        model_remove(copy);
        p->removed_any = true;
    }
    return p->stop_after == 0 || p->given < p->stop_after;
}

static void iterate(fuzz_input *in, lc_hashmap *map, bool removing) {
    pass p = { .map = map, .removing = removing };
    if (removing) p.remove_mask = fuzz_take_u64(in);
    else p.stop_after = fuzz_take_u8(in);
    /* What a whole pass must give: every key live at its start, once. */
    static bool live_before[MODEL_MAX];
    size_t count_before = model_count;
    int top = model_top;
    for (int i = 0; i < top; i++) {
        model[i].visits = 0;
        live_before[i] = model[i].live;
    }

    lc_hashmap_iterate(map, visit, &p);

    bool exact = !removing;
#if !ALLOW_DS_HASHMAP_ITER_REMOVE
    exact = true;
#endif
    /* DS-hashmap-iter-remove: with a removal inside, keys may be skipped. */
    if (!exact && p.removed_any) return;
    size_t want = p.stop_after != 0 && p.stop_after < count_before ? p.stop_after : count_before;
    if (p.given != want)
        fuzz_fail(TARGET, "lc_hashmap_iterate gave %zu keys of %zu, stopping after %zu", p.given, count_before, p.stop_after);
    for (int i = 0; i < top; i++) {
        if (!live_before[i]) continue;
        if (model[i].visits > 1 || (want == count_before && model[i].visits != 1))
            fuzz_fail(TARGET, "lc_hashmap_iterate gave key \"%s\" %" PRIu32 " times", model[i].key, model[i].visits);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    fuzz_input in = fuzz_input_of(data, size);
    model_clear();
    next_value = 1;
    lc_hashmap map = lc_hashmap_create();
    int fills = 0;
    static const char *const names[MAP_KINDS] = {
        "SET", "GET", "CONTAINS", "REMOVE", "ITERATE", "ITERATE_REMOVE", "FILL", "CLEAR",
    };

    for (size_t op = 0; op < MAX_OPS && !fuzz_is_done(&in); op++) {
        enum kind kind = (enum kind)(fuzz_take_u8(&in) % MAP_KINDS);
        switch (kind) {
        case MAP_SET: {
            char *key = take_key(&in);
            void *value = take_value(&in);
            if (model_set(key, value) && lc_is_err(lc_hashmap_set(&map, key, value)))
                fuzz_fail(TARGET, "lc_hashmap_set of \"%s\" failed", key);
            free(key);
            break;
        }
        case MAP_GET: {
            char *key = take_key(&in);
            model_entry *e = model_find(key);
            void *got = lc_hashmap_get(&map, key);
            if (got != (e ? e->value : NULL))
                fuzz_fail(TARGET, "lc_hashmap_get of \"%s\" gave %p, not %p", key, got, e ? e->value : NULL);
            free(key);
            break;
        }
        case MAP_CONTAINS: {
            char *key = take_key(&in);
            bool want = model_find(key) != NULL;
            if (lc_hashmap_contains(&map, key) != want)
                fuzz_fail(TARGET, "lc_hashmap_contains of \"%s\" is %d", key, !want);
            free(key);
            break;
        }
        case MAP_REMOVE: {
            char *key = take_key(&in);
            model_entry *e = model_find(key);
            void *want = e ? e->value : NULL;
            void *got = lc_hashmap_remove(&map, key);
            if (got != want)
                fuzz_fail(TARGET, "lc_hashmap_remove of \"%s\" gave %p, not %p", key, got, want);
            model_remove(key);
            free(key);
            break;
        }
        case MAP_ITERATE:
            iterate(&in, &map, false);
            break;
        case MAP_ITERATE_REMOVE:
            iterate(&in, &map, true);
            break;
        case MAP_FILL: {
            unsigned base = fuzz_take_u8(&in), n = fuzz_take_u8(&in);
            if (++fills > MAX_FILLS) break;
            for (unsigned i = 0; i < n; i++) {
                char text[16];
                snprintf(text, sizeof text, "f%u", base + i);
                char *key = strdup(text);
                if (key == NULL) abort();
                void *value = (void *)(next_value++ * 16);
                if (model_set(key, value) && lc_is_err(lc_hashmap_set(&map, key, value)))
                    fuzz_fail(TARGET, "lc_hashmap_set of \"%s\" failed", key);
                free(key);
            }
            break;
        }
        case MAP_CLEAR:
            lc_hashmap_destroy(&map);
            if (map.entries != NULL || map.capacity != 0 || map.count != 0)
                fuzz_fail(TARGET, "lc_hashmap_destroy left capacity %zu, count %zu", map.capacity, map.count);
            map = lc_hashmap_create();
            model_clear();
            break;
        case MAP_KINDS:
            break;
        }
        check_count(&map, names[kind]);
        /* The table changes only in these, and a check costs a pass over it. */
        if (kind == MAP_SET || kind == MAP_REMOVE || kind == MAP_ITERATE_REMOVE ||
            kind == MAP_FILL || kind == MAP_CLEAR)
            check_table(&map, names[kind]);
    }
    check_contents(&map, "the last operation");
    lc_hashmap_destroy(&map);
    return 0;
}
