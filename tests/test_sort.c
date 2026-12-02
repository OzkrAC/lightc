/*
 * test_sort.c: lc_sort of <lightc/sort.h>.
 *
 * Each sort is checked against a reference written here: an insertion
 * sort, which puts each element back after the last of those before it
 * that does not go after it, so it is stable and plainly right. Where the
 * comparison orders whole elements, every byte of them, there is one
 * sorted array, and lc_sort's must be the reference's byte for byte, so a
 * key moved without the rest of its element shows. Where it orders keys
 * only, lc_sort's must be in order and hold the same elements. A copy of
 * lightbox's top-down heapsort, which lc_sort replaces, is the second
 * reference: lc_sort must leave ties where it does.
 *
 * Each array lies in a guarded area, between canary bytes that must be
 * unchanged after the sort, so a write past either end shows. Each
 * comparison counts its calls in its context, and every sort is held to
 * the bound of the header, 2 n floor(log2 n) + 2 n calls, which is below
 * 2 n log2 n + 2 n.
 *
 * test_index runs lc_sort under a seccomp filter that allows no system
 * call, with the program's data read-only and no thread pointer: that it
 * makes none and touches no state of the library is checked there.
 */

#include "test.h"
#include <lightc/sort.h>
#include <lightc/time.h>

/* --- Random numbers, the same in every run: splitmix64 --- */

static uint64_t random_state;

static uint64_t random_next(void) {
    uint64_t z = (random_state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

/* --- Guarded areas --- */

#define GUARD     64
#define CANARY    0xa5
#define MAX_BYTES ((size_t)100000 * 8)
#define AREA      (GUARD + 8 + MAX_BYTES + GUARD)

/* Aligned to 64, so an array at misalign 0 is aligned for any element. */
static _Alignas(64) unsigned char input_area[AREA];      /* the array before the sort */
static _Alignas(64) unsigned char sorted_area[AREA];     /* lc_sort's */
static _Alignas(64) unsigned char expected_area[AREA];   /* the reference's */

/* Fill the start of area, to the end of the guard after an array of
 * bytes bytes, with the canary, and return where the array starts,
 * misalign bytes past the guard before it. */
static unsigned char *place(unsigned char *area, size_t misalign, size_t bytes) {
    lc_bytes_fill(area, CANARY, GUARD + misalign + bytes + GUARD);
    return area + GUARD + misalign;
}

/* Are the guard before the array of bytes bytes at area + GUARD +
 * misalign, and the guard after it, still the canary? */
static bool guards_intact(const unsigned char *area, size_t misalign, size_t bytes) {
    size_t end = GUARD + misalign + bytes;
    for (size_t i = 0; i < GUARD + misalign; i++)
        if (area[i] != CANARY) return false;
    for (size_t i = end; i < end + GUARD; i++)
        if (area[i] != CANARY) return false;
    return true;
}

/* --- Comparisons, each counting its calls in its context --- */

/* The first `key` bytes of each element, as unsigned bytes from the first:
 * with key the element's size, whole elements. */
typedef struct {
    size_t   key;
    bool     descending;
    uint64_t calls;
} by_bytes;

static int32_t compare_bytes(const void *a, const void *b, void *context) {
    by_bytes *by = context;
    by->calls++;
    int32_t r = lc_bytes_compare(a, b, by->key);
    r = (r > 0) - (r < 0);
    return by->descending ? -r : r;
}

typedef struct {
    uint64_t calls;
} counter;

static int32_t compare_u64(const void *a, const void *b, void *context) {
    ((counter *)context)->calls++;
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

/* --- The references --- */

static void swap_bytes(unsigned char *a, unsigned char *b, size_t size) {
    for (size_t i = 0; i < size; i++) {
        unsigned char t = a[i];
        a[i] = b[i];
        b[i] = t;
    }
}

/* The largest element any test sorts with the insertion sort. */
#define MAX_ELEMENT 4097

/* Stable: each element, taken out in turn, goes back in after the last
 * of those before it that does not go after it, and they move up one
 * place to make room. */
static void insertion_sort(void *base, size_t count, size_t size, lc_sort_compare compare, void *context) {
    static unsigned char held[MAX_ELEMENT];
    unsigned char *a = base;
    for (size_t i = 1; i < count; i++) {
        lc_bytes_copy(held, a + i * size, size);
        size_t j = i;
        while (j > 0 && compare(a + (j - 1) * size, held, context) > 0) j--;
        lc_bytes_move(a + (j + 1) * size, a + j * size, (i - j) * size);
        lc_bytes_copy(a + j * size, held, size);
    }
}

/* lightbox's heapsort, of lightbox_tar.c's write_dir and its sift, over
 * elements of any size: top-down, comparing the element sifted with the
 * greater child at each level. */
static void top_down_sift(unsigned char *a, size_t size, size_t root, size_t end,
                          lc_sort_compare compare, void *context) {
    for (;;) {
        size_t child = 2 * root + 1;
        if (child >= end) return;
        if (child + 1 < end && compare(a + child * size, a + (child + 1) * size, context) < 0) child++;
        if (compare(a + root * size, a + child * size, context) >= 0) return;
        swap_bytes(a + root * size, a + child * size, size);
        root = child;
    }
}

static void top_down_heapsort(void *base, size_t count, size_t size, lc_sort_compare compare, void *context) {
    unsigned char *a = base;
    for (size_t i = count / 2; i-- > 0;)
        top_down_sift(a, size, i, count, compare, context);
    for (size_t end = count; end-- > 1;) {
        swap_bytes(a, a + end * size, size);
        top_down_sift(a, size, 0, end, compare, context);
    }
}

/* The header's bound for n elements, 2 n floor(log2 n) + 2 n. */
static uint64_t bound(size_t n) {
    uint64_t log = 0;
    while (((uint64_t)n >> (log + 1)) != 0) log++;
    return 2 * (uint64_t)n * log + 2 * (uint64_t)n;
}

/* --- Arrays of each order --- */

typedef enum { RANDOM, SORTED, REVERSED, ALL_EQUAL } pattern;

static const char *pattern_name(pattern p) {
    switch (p) {
    case RANDOM:   return "random";
    case SORTED:   return "sorted";
    case REVERSED: return "reversed";
    default:       return "all-equal";
    }
}

/* Fill count elements of size bytes at a in the order p. Random bytes,
 * with the first byte of each element of more than one byte below 16, so
 * that many elements share it and the bytes after it decide. */
static void fill(unsigned char *a, size_t count, size_t size, pattern p) {
    size_t bytes = count * size;
    for (size_t i = 0; i < bytes; i++) a[i] = (unsigned char)random_next();
    if (size > 1)
        for (size_t i = 0; i < count; i++) a[i * size] &= 0x0f;
    if (p == ALL_EQUAL) {
        for (size_t i = 1; i < count; i++) lc_bytes_copy(a + i * size, a, size);
    } else if (p != RANDOM) {
        by_bytes whole = { size, false, 0 };
        top_down_heapsort(a, count, size, compare_bytes, &whole);
        if (p == REVERSED)
            for (size_t i = 0; i < count / 2; i++)
                swap_bytes(a + i * size, a + (count - 1 - i) * size, size);
    }
}

static void print_case(const char *what, pattern p, size_t size, size_t count, size_t misalign) {
    _test_print_text("  ");
    _test_print_text(what);
    _test_print_text(": ");
    _test_print_text(pattern_name(p));
    _test_print_text(", ");
    lc_print_unsigned(TEST_FD, count);
    _test_print_text(" elements of ");
    lc_print_unsigned(TEST_FD, size);
    _test_print_text(" bytes, ");
    lc_print_unsigned(TEST_FD, misalign);
    _test_print_text(" bytes past alignment:\n");
}

/* Sort count elements of size bytes in the order p, by whole elements,
 * with lc_sort and with the reference, and check that the two are the
 * same bytes, that the guards are intact and that the calls are within
 * the bound. False, after the case and FAIL lines, if not. */
static bool sorts_as_the_reference(pattern p, size_t size, size_t count, size_t misalign, bool descending) {
    size_t bytes = count * size;
    unsigned char *input = place(input_area, misalign, bytes);
    unsigned char *got = place(sorted_area, misalign, bytes);
    unsigned char *want = place(expected_area, misalign, bytes);
    fill(input, count, size, p);
    lc_bytes_copy(got, input, bytes);
    lc_bytes_copy(want, input, bytes);

    by_bytes by = { size, descending, 0 }, reference = { size, descending, 0 };
    lc_sort(got, count, size, compare_bytes, &by);
    insertion_sort(want, count, size, compare_bytes, &reference);

    bool same = lc_bytes_compare(got, want, bytes) == 0;
    bool intact = guards_intact(sorted_area, misalign, bytes);
    bool within = by.calls <= bound(count);
    if (same && intact && within) return true;
    print_case(descending ? "lc_sort, descending" : "lc_sort", p, size, count, misalign);
    TEST_ASSERT(same);
    TEST_ASSERT(intact);
    TEST_ASSERT(within);
    return false;
}

/* 0 to 64 elements, each count, then counts to 1000 about the powers of
 * two, where the heap gains a level. */
static const size_t counts[] = {
    0,   1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,  15,  16,
    17,  18,  19,  20,  21,  22,  23,  24,  25,  26,  27,  28,  29,  30,  31,  32,  33,
    34,  35,  36,  37,  38,  39,  40,  41,  42,  43,  44,  45,  46,  47,  48,  49,  50,
    51,  52,  53,  54,  55,  56,  57,  58,  59,  60,  61,  62,  63,  64,  65,  100, 127,
    128, 129, 255, 256, 257, 333, 511, 512, 513, 999, 1000,
};

#define COUNTS (sizeof counts / sizeof counts[0])

static const size_t sizes[] = { 1, 8, 24 };

static void sorts_each_count(pattern p) {
    random_state = 0x5eed0000u + (uint64_t)p;
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++)
        for (size_t c = 0; c < COUNTS; c++)
            if (!sorts_as_the_reference(p, sizes[s], counts[c], 0, false)) return;
}

static void test_sorts_random_arrays(void)    { sorts_each_count(RANDOM); }
static void test_sorts_sorted_arrays(void)    { sorts_each_count(SORTED); }
static void test_sorts_reversed_arrays(void)  { sorts_each_count(REVERSED); }
static void test_sorts_all_equal_arrays(void) { sorts_each_count(ALL_EQUAL); }

/* The order is the comparison's, and the comparison has its context: the
 * same comparison, told by its context to reverse the order, sorts each
 * array the other way. */
static void test_order_comes_through_the_context(void) {
    random_state = 0xd0e5u;
    for (pattern p = RANDOM; p <= ALL_EQUAL; p++)
        for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++)
            for (size_t c = 0; c < COUNTS; c += 7)
                if (!sorts_as_the_reference(p, sizes[s], counts[c], 0, true)) return;
}

/* Elements are swapped, never copied through a buffer of some fixed size,
 * so each size sorts, at any alignment: every size from 1 to 40, odd
 * ones too, and pages, one byte over and under. */
static void test_sorts_elements_of_any_size_at_any_alignment(void) {
    static const size_t few[] = { 0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 100 };
    static const size_t page_counts[] = { 0, 1, 2, 3, 7, 16, 33 };
    static const size_t pages[] = { 4095, 4096, 4097 };
    random_state = 0xa119u;
    for (size_t size = 1; size <= 40; size++)
        for (size_t misalign = 0; misalign < 8; misalign++)
            for (size_t c = 0; c < sizeof few / sizeof few[0]; c++)
                if (!sorts_as_the_reference(RANDOM, size, few[c], misalign, false)) return;
    for (size_t s = 0; s < sizeof pages / sizeof pages[0]; s++)
        for (size_t misalign = 0; misalign < 8; misalign += 3)
            for (size_t c = 0; c < sizeof page_counts / sizeof page_counts[0]; c++)
                if (!sorts_as_the_reference(RANDOM, pages[s], page_counts[c], misalign, false)) return;
}

/* By keys only, so that many elements tie: the result is in order, and
 * holds the elements it was given, whatever order the ties take. That it
 * holds them is checked by sorting it and the input again by whole
 * elements, with lightbox's heapsort below, which must then agree byte
 * for byte. */
static void test_ties_keep_every_element(void) {
    random_state = 0x7135u;
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        size_t size = sizes[s];
        for (pattern p = RANDOM; p <= ALL_EQUAL; p++) {
            for (size_t c = 0; c < COUNTS; c++) {
                size_t count = counts[c], bytes = count * size;
                unsigned char *got = place(sorted_area, 0, bytes);
                unsigned char *want = place(expected_area, 0, bytes);
                fill(got, count, size, p);
                for (size_t i = 0; i < count; i++) got[i * size] &= 3;   /* four keys */
                lc_bytes_copy(want, got, bytes);

                by_bytes key = { 1, false, 0 };
                lc_sort(got, count, size, compare_bytes, &key);
                bool in_order = true;
                for (size_t i = 1; i < count; i++)
                    if (got[(i - 1) * size] > got[i * size]) in_order = false;
                bool intact = guards_intact(sorted_area, 0, bytes);
                bool within = key.calls <= bound(count);

                by_bytes whole = { size, false, 0 };
                top_down_heapsort(got, count, size, compare_bytes, &whole);
                top_down_heapsort(want, count, size, compare_bytes, &whole);
                bool same_elements = lc_bytes_compare(got, want, bytes) == 0;

                if (in_order && intact && within && same_elements) continue;
                print_case("lc_sort by a one-byte key", p, size, count, 0);
                TEST_ASSERT(in_order);
                TEST_ASSERT(intact);
                TEST_ASSERT(within);
                TEST_ASSERT(same_elements);
                return;
            }
        }
    }
}

/* What the header advises for a stable order: each element holds its
 * index, and the comparison orders equal keys by it. lc_sort then gives
 * what the stable reference gives by the keys alone. */
typedef struct {
    uint32_t key;
    uint32_t index;
} keyed;

static int32_t compare_key(const void *a, const void *b, void *context) {
    ((counter *)context)->calls++;
    uint32_t x = ((const keyed *)a)->key, y = ((const keyed *)b)->key;
    return (x > y) - (x < y);
}

static int32_t compare_key_then_index(const void *a, const void *b, void *context) {
    int32_t r = compare_key(a, b, context);
    if (r != 0) return r;
    uint32_t x = ((const keyed *)a)->index, y = ((const keyed *)b)->index;
    return (x > y) - (x < y);
}

static void test_an_index_as_tiebreak_gives_the_stable_order(void) {
    random_state = 0x57ab1eu;
    for (size_t c = 0; c < COUNTS; c++) {
        size_t count = counts[c];
        size_t bytes = count * sizeof(keyed);
        keyed *got = (keyed *)place(sorted_area, 0, bytes);
        keyed *want = (keyed *)place(expected_area, 0, bytes);
        for (size_t i = 0; i < count; i++) {
            got[i].key = (uint32_t)(random_next() % 8);
            got[i].index = (uint32_t)i;
        }
        lc_bytes_copy(want, got, bytes);
        counter calls = { 0 }, reference = { 0 };
        lc_sort(got, count, sizeof(keyed), compare_key_then_index, &calls);
        insertion_sort(want, count, sizeof(keyed), compare_key, &reference);
        bool same = lc_bytes_compare(got, want, bytes) == 0;
        if (same) continue;
        print_case("lc_sort by key, then index", RANDOM, sizeof(keyed), count, 0);
        TEST_ASSERT(same);
        return;
    }
}

/* The bottom-up sift finds the place the top-down one does, ties
 * included, so lc_sort leaves elements that tie in the order lightbox's
 * heapsort leaves them, which switching to it then does not change. */
static void test_ties_fall_as_in_lightbox_heapsort(void) {
    random_state = 0x11b0u;
    for (size_t s = 1; s < sizeof sizes / sizeof sizes[0]; s++) {
        size_t size = sizes[s];
        for (pattern p = RANDOM; p <= ALL_EQUAL; p++) {
            for (size_t c = 0; c < COUNTS; c++) {
                size_t count = counts[c], bytes = count * size;
                unsigned char *got = place(sorted_area, 0, bytes);
                unsigned char *want = place(expected_area, 0, bytes);
                fill(got, count, size, p);
                for (size_t i = 0; i < count; i++) got[i * size] &= 3;
                lc_bytes_copy(want, got, bytes);
                by_bytes key = { 1, false, 0 }, reference = { 1, false, 0 };
                lc_sort(got, count, size, compare_bytes, &key);
                top_down_heapsort(want, count, size, compare_bytes, &reference);
                bool same = lc_bytes_compare(got, want, bytes) == 0;
                if (same) continue;
                print_case("lc_sort against a top-down heapsort", p, size, count, 0);
                TEST_ASSERT(same);
                return;
            }
        }
    }
}

/* lightbox_tar.c's use: offsets of names in one text, ordered by the
 * names' bytes, with the text as the context and lc_string_compare as
 * lightbox's text_compare. */
typedef struct {
    const char *text;
    uint64_t    calls;
} names;

static int32_t compare_names(const void *a, const void *b, void *context) {
    names *n = context;
    n->calls++;
    const char *x = n->text + *(const uint32_t *)a, *y = n->text + *(const uint32_t *)b;
    return lc_string_compare(x, lc_string_length(x), y, lc_string_length(y));
}

static void test_sorts_offsets_of_names_as_lightbox_does(void) {
    static char text[1000 * 14];
    random_state = 0x7a4u;
    size_t count = 1000, at = 0;
    uint32_t *got = (uint32_t *)place(sorted_area, 0, count * sizeof(uint32_t));
    uint32_t *want = (uint32_t *)place(expected_area, 0, count * sizeof(uint32_t));
    for (size_t i = 0; i < count; i++) {
        got[i] = (uint32_t)at;
        size_t length = 1 + random_next() % 12;
        for (size_t k = 0; k < length; k++) {
            uint64_t r = random_next();
            /* letters, a dot, and bytes past 0x7f, as UTF-8 names have */
            text[at++] = (char)(r % 4 == 0 ? (unsigned char)(0x80 + r % 0x7f) : r % 4 == 1 ? '.' : 'a' + r % 3);
        }
        text[at++] = '\0';
    }
    lc_bytes_copy(want, got, count * sizeof(uint32_t));
    names n = { text, 0 }, reference = { text, 0 };
    lc_sort(got, count, sizeof(uint32_t), compare_names, &n);
    uint64_t calls = n.calls;
    top_down_heapsort(want, count, sizeof(uint32_t), compare_names, &reference);
    TEST_ASSERT(lc_bytes_compare(got, want, count * sizeof(uint32_t)) == 0);
    size_t out_of_order = 0;
    for (size_t i = 1; i < count; i++)
        if (compare_names(&got[i - 1], &got[i], &n) > 0) out_of_order++;
    TEST_ASSERT_EQ(out_of_order, (size_t)0);
    TEST_ASSERT(guards_intact(sorted_area, 0, count * sizeof(uint32_t)));
    _test_print_text("  1000 names: ");
    lc_print_unsigned(TEST_FD, calls);
    _test_print_text(" comparisons; lightbox's heapsort made ");
    lc_print_unsigned(TEST_FD, reference.calls);
    _test_print_text("\n");
}

/* Nothing to order: count 0 or 1, or size 0. Nothing is read or written,
 * compare is never called, and base may be NULL. */
static void test_nothing_to_order_reads_nothing(void) {
    by_bytes by = { 1, false, 0 };
    lc_sort(NULL, 0, 8, compare_bytes, &by);
    lc_sort(NULL, 1, 8, compare_bytes, &by);
    lc_sort(NULL, 1000, 0, compare_bytes, &by);
    lc_sort(NULL, 0, 0, compare_bytes, &by);
    TEST_ASSERT_EQ(by.calls, (uint64_t)0);

    unsigned char *a = place(sorted_area, 0, 16);
    lc_bytes_fill(a, 0x3c, 16);
    lc_sort(a, 1, 16, compare_bytes, &by);
    lc_sort(a, 16, 0, compare_bytes, &by);
    TEST_ASSERT_EQ(by.calls, (uint64_t)0);
    for (size_t i = 0; i < 16; i++) TEST_ASSERT_EQ(a[i], (unsigned char)0x3c);
    TEST_ASSERT(guards_intact(sorted_area, 0, 16));
}

/* count * size past SIZE_MAX is no array: lc_sort returns at once, with
 * no call and nothing read or written. Had it gone on, it would have
 * reached far past the 64 bytes given, and died. */
static void test_a_count_and_size_that_overflow_do_nothing(void) {
    static const struct { size_t count, size; } cases[] = {
        { SIZE_MAX / 2 + 1, 2 },
        { 2, SIZE_MAX / 2 + 1 },
        { SIZE_MAX, SIZE_MAX },
        { SIZE_MAX / 24 + 1, 24 },
        { (size_t)1 << 32, (size_t)1 << 32 },
    };
    unsigned char *a = place(sorted_area, 0, 64);
    for (size_t i = 0; i < 64; i++) a[i] = (unsigned char)(64 - i);
    by_bytes by = { 1, false, 0 };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        lc_sort(a, cases[i].count, cases[i].size, compare_bytes, &by);
    TEST_ASSERT_EQ(by.calls, (uint64_t)0);
    for (size_t i = 0; i < 64; i++) TEST_ASSERT_EQ(a[i], (unsigned char)(64 - i));
    TEST_ASSERT(guards_intact(sorted_area, 0, 64));
}

/* --- The comparisons it makes --- */

/* n elements of 8 bytes, 0 to n - 1 in the order p, or all 0. */
static void fill_values(uint64_t *a, size_t n, pattern p) {
    for (size_t i = 0; i < n; i++)
        a[i] = p == ALL_EQUAL ? 0 : p == REVERSED ? n - 1 - i : i;
    if (p == RANDOM)
        for (size_t i = n; i > 1; i--) {
            size_t j = random_next() % i;
            uint64_t t = a[i - 1];
            a[i - 1] = a[j];
            a[j] = t;
        }
}

/* Sort them and return the calls, or UINT64_MAX after a FAIL line when the
 * result is not 0 to n - 1, or all 0, in order. */
static uint64_t count_calls(size_t n, pattern p) {
    uint64_t *a = (uint64_t *)place(sorted_area, 0, n * sizeof(uint64_t));
    fill_values(a, n, p);
    counter calls = { 0 };
    lc_sort(a, n, sizeof(uint64_t), compare_u64, &calls);
    bool sorted = true;
    for (size_t i = 0; i < n; i++)
        if (a[i] != (p == ALL_EQUAL ? 0 : i)) sorted = false;
    if (sorted && guards_intact(sorted_area, 0, n * sizeof(uint64_t))) return calls.calls;
    print_case("lc_sort of 8-byte values", p, 8, n, 0);
    TEST_ASSERT(sorted);
    TEST_ASSERT(guards_intact(sorted_area, 0, n * sizeof(uint64_t)));
    return UINT64_MAX;
}

/* Print n's calls for p, and check them against the bound. */
static void report_calls(size_t n, pattern p) {
    uint64_t calls = count_calls(n, p);
    if (calls == UINT64_MAX) return;
    uint64_t log = 0;
    while (((uint64_t)n >> (log + 1)) != 0) log++;
    _test_print_text("  n = ");
    lc_print_unsigned(TEST_FD, n);
    _test_print_text(", ");
    _test_print_text(pattern_name(p));
    _test_print_text(": ");
    lc_print_unsigned(TEST_FD, calls);
    _test_print_text(" calls; n floor(log2 n) = ");
    lc_print_unsigned(TEST_FD, (uint64_t)n * log);
    _test_print_text(", bound 2 n floor(log2 n) + 2 n = ");
    lc_print_unsigned(TEST_FD, bound(n));
    _test_print_text("\n");
    TEST_ASSERT(calls <= bound(n));
}

/* Every count from 0 to 300 in each order, then 1000 in each, printed. */
static void test_comparisons_within_the_bound(void) {
    random_state = 0xb0u;
    for (pattern p = RANDOM; p <= ALL_EQUAL; p++)
        for (size_t n = 0; n <= 300; n++) {
            uint64_t calls = count_calls(n, p);
            if (calls == UINT64_MAX) return;
            if (calls > bound(n)) {
                print_case("lc_sort of 8-byte values", p, 8, n, 0);
                TEST_ASSERT(calls <= bound(n));
                return;
            }
        }
    for (pattern p = RANDOM; p <= ALL_EQUAL; p++) report_calls(1000, p);
}

static void test_comparisons_within_the_bound_for_100000_reversed(void) {
    report_calls(100000, REVERSED);
}

static void test_comparisons_within_the_bound_for_100000_of_each_other_order(void) {
    random_state = 0xb1u;
    report_calls(100000, RANDOM);
    report_calls(100000, SORTED);
    report_calls(100000, ALL_EQUAL);
}

/* 100000 elements of 8 bytes in random order, sorted under the suite's
 * limit of 10 s for a test, by far: the time is printed. */
static void test_sorts_100000_elements_of_8_bytes(void) {
    random_state = 0x100000u;
    uint64_t *a = (uint64_t *)place(sorted_area, 0, 100000 * sizeof(uint64_t));
    fill_values(a, 100000, RANDOM);
    counter calls = { 0 };
    int64_t start = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    lc_sort(a, 100000, sizeof(uint64_t), compare_u64, &calls);
    int64_t took = lc_time_now_ns(LC_CLOCK_MONOTONIC) - start;
    size_t wrong = 0;
    for (size_t i = 0; i < 100000; i++)
        if (a[i] != i) wrong++;
    TEST_ASSERT_EQ(wrong, (size_t)0);
    TEST_ASSERT(guards_intact(sorted_area, 0, 100000 * sizeof(uint64_t)));
    _test_print_text("  100000 elements: ");
    lc_print_unsigned(TEST_FD, (uint64_t)(took / 1000));
    _test_print_text(" us, ");
    lc_print_unsigned(TEST_FD, calls.calls);
    _test_print_text(" calls\n");
}

/* A comparison whose answers are of no order, a coin toss each: lc_sort
 * still ends within the bound and leaves the elements it was given, in
 * some order, and nothing past them changed. */
typedef struct {
    uint64_t state;
    uint64_t calls;
} coin;

static int32_t compare_coin(const void *a, const void *b, void *context) {
    (void)a;
    (void)b;
    coin *c = context;
    c->calls++;
    c->state = c->state * 6364136223846793005u + 1442695040888963407u;
    return (int32_t)(c->state >> 62) - 1;   /* -1, 0, 1 or 2 */
}

static void test_a_comparison_of_no_order_leaves_the_same_elements(void) {
    static const size_t ns[] = { 2, 3, 4, 5, 10, 31, 100, 1000, 4097, 100000 };
    static bool seen[100000];
    for (size_t k = 0; k < sizeof ns / sizeof ns[0]; k++) {
        size_t n = ns[k];
        uint64_t *a = (uint64_t *)place(sorted_area, 0, n * sizeof(uint64_t));
        fill_values(a, n, SORTED);
        coin c = { n, 0 };
        lc_sort(a, n, sizeof(uint64_t), compare_coin, &c);
        lc_bytes_fill(seen, 0, sizeof seen);
        size_t missing = n;
        for (size_t i = 0; i < n; i++)
            if (a[i] < n && !seen[a[i]]) {
                seen[a[i]] = true;
                missing--;
            }
        bool intact = guards_intact(sorted_area, 0, n * sizeof(uint64_t));
        bool within = c.calls <= bound(n);
        if (missing == 0 && intact && within) continue;
        print_case("lc_sort by a coin toss", SORTED, 8, n, 0);
        TEST_ASSERT_EQ(missing, (size_t)0);
        TEST_ASSERT(intact);
        TEST_ASSERT(within);
        return;
    }
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    TEST_RUN(test_sorts_random_arrays);
    TEST_RUN(test_sorts_sorted_arrays);
    TEST_RUN(test_sorts_reversed_arrays);
    TEST_RUN(test_sorts_all_equal_arrays);
    TEST_RUN(test_order_comes_through_the_context);
    TEST_RUN(test_sorts_elements_of_any_size_at_any_alignment);
    TEST_RUN(test_ties_keep_every_element);
    TEST_RUN(test_an_index_as_tiebreak_gives_the_stable_order);
    TEST_RUN(test_ties_fall_as_in_lightbox_heapsort);
    TEST_RUN(test_sorts_offsets_of_names_as_lightbox_does);
    TEST_RUN(test_nothing_to_order_reads_nothing);
    TEST_RUN(test_a_count_and_size_that_overflow_do_nothing);
    TEST_RUN(test_comparisons_within_the_bound);
    TEST_RUN(test_comparisons_within_the_bound_for_100000_reversed);
    TEST_RUN(test_comparisons_within_the_bound_for_100000_of_each_other_order);
    TEST_RUN(test_sorts_100000_elements_of_8_bytes);
    TEST_RUN(test_a_comparison_of_no_order_leaves_the_same_elements);
    return test_main();
}
