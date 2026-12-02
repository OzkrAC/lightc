/*
 * sort.c: lc_sort, a heapsort of elements of any size that moves them only
 * by swapping them where they lie. No allocation, no recursion, no system
 * call and no state.
 *
 * The heap is a max-heap in the array itself: the children of element i
 * are 2i + 1 and 2i + 2, and none is greater than its parent. It is built
 * from the last parent back to the first; then the root, the greatest, is
 * swapped with the last element of the heap, which is then one shorter,
 * and the heap is restored from its root, until one element is left.
 *
 * Each restoring is a sift that starts as a top-down one and goes on
 * bottom-up. It compares the element with the greater child of the root
 * of the sift, as a top-down sift does, and stops when the element goes
 * no later than that child: so a sift of an element equal to it takes two
 * comparisons, and an array of equal elements about 3 n in all. Else it
 * follows the greater child of each node, from that child down to a leaf,
 * one comparison a level; climbs back from the leaf to the first node
 * that goes after the element, which stays at the root of the sift
 * meanwhile, and ends at that child at the latest, which does; and only
 * then moves the element there, each node of the path above it up one
 * level, by swaps from the top. An element sifted from the root came from
 * the end of the heap, and so is small and belongs near a leaf: the climb
 * back takes one or two comparisons, where a top-down sift, such as
 * lightbox's, compares it with a child at every level. So the sort makes
 * about n log2 n comparisons for most arrays where that one makes about
 * 2 n log2 n. The path, and the place found on it, are the top-down
 * sift's, ties included, so the order made is the same.
 *
 * The bound: a sift from a node of height h makes at most two comparisons
 * at its first level and at most h - 1 down and h - 1 back below it, 2 h
 * in all, and the heights of a heap's n nodes add up to less than n, so
 * building the heap takes fewer than 2 n. Each of the n - 1 sifts from
 * the root of a heap of e elements takes at most 2 floor(log2 e).
 * Together, fewer than 2 n floor(log2 n) + 2 n, whatever compare answers.
 *
 * Indexes and offsets: count * size is checked once, so no offset i * size
 * of an element, i < count, can wrap; the children of a node are computed
 * only below end / 2, where 2i + 2 <= end.
 */

#include <lightc/sort.h>

typedef struct {
    unsigned char  *base;
    size_t          size;
    lc_sort_compare compare;
    void           *context;
} heap;

static inline unsigned char *element(const heap *h, size_t i) {
    return h->base + i * h->size;
}

/* Does element i go before element j? */
static inline bool before(const heap *h, size_t i, size_t j) {
    return h->compare(element(h, i), element(h, j), h->context) < 0;
}

/* Swap the size bytes at a and b, which do not overlap: eight bytes at a
 * time through two registers, then the bytes left one at a time, so an
 * element of any size, at any alignment, needs no buffer. */
static inline void swap(unsigned char *a, unsigned char *b, size_t size) {
    for (; size >= 8; size -= 8, a += 8, b += 8) {
        uint64_t x, y;
        __builtin_memcpy(&x, a, 8);
        __builtin_memcpy(&y, b, 8);
        __builtin_memcpy(a, &y, 8);
        __builtin_memcpy(b, &x, 8);
    }
    for (; size > 0; size--, a++, b++) {
        unsigned char t = *a;
        *a = *b;
        *b = t;
    }
}

/* Restore the heap of the first end elements below root, whose subtrees
 * below it are heaps already. */
static void sift(const heap *h, size_t root, size_t end) {
    /* A node below end / 2 has a child, and 2 node + 2 <= end, so no child
     * is computed that could wrap. A node from end / 2 on is a leaf. */
    if (root >= end / 2) return;

    /* The greater child of root first, as a top-down sift: when root's
     * element goes no later than it, it stays. So it does when the two
     * tie, which an array of equal elements then sorts at two
     * comparisons a sift. */
    size_t top = 2 * root + 1;
    if (top + 1 < end && before(h, top, top + 1)) top++;
    if (!before(h, root, top)) return;

    /* Down the greater child of each node from there to a leaf. */
    size_t node = top;
    while (node < end / 2) {
        size_t child = 2 * node + 1;
        if (child + 1 < end && before(h, child, child + 1)) child++;
        node = child;
    }

    /* Back up to the first node that goes after root's element: top
     * does, so the climb stops there at the latest. */
    while (node != top && !before(h, root, node))
        node = (node - 1) / 2;

    /* Move root's element down to node, and each node of the path up one
     * level. Counted from 1, the node `levels` above node + 1 is
     * (node + 1) >> levels, so the path is walked from the top. */
    size_t below = node + 1;
    unsigned levels = 0;
    while ((below >> levels) > root + 1) levels++;
    size_t hole = root;
    while (levels-- > 0) {
        size_t next = (below >> levels) - 1;
        swap(element(h, hole), element(h, next), h->size);
        hole = next;
    }
}

void lc_sort(void *base, size_t count, size_t size, lc_sort_compare compare, void *context) {
    size_t bytes;
    if (count < 2 || size == 0 || __builtin_mul_overflow(count, size, &bytes)) return;
    (void)bytes;
    heap h = { (unsigned char *)base, size, compare, context };
    for (size_t i = count / 2; i-- > 0;)
        sift(&h, i, count);
    for (size_t end = count - 1; end > 0; end--) {
        swap(element(&h, 0), element(&h, end), size);
        sift(&h, 0, end);
    }
}
