#ifndef LIGHTC_SORT_H
#define LIGHTC_SORT_H

#include "types.h"

/*
 * Sorting in place.
 *
 * lc_sort puts an array of elements of one size, any size, in the order
 * that a comparison of the caller's gives. It is a heapsort: it makes at
 * most 2 n log2 n + 2 n comparisons for n elements, whatever their order,
 * moves elements only by swapping them where they lie, allocates nothing,
 * uses no recursion, and makes no system call. It keeps no state, so a
 * signal handler and the child of a raw clone may call it, as may two
 * threads at once on two arrays, whenever the comparison may be called
 * there; and it cannot fail, so it returns nothing.
 */

/*
 * Compare two elements for lc_sort: return a negative number when a goes
 * before b, a positive one when a goes after b, and 0 when either order
 * will do.
 *
 * context is the one given to lc_sort, passed through untouched, for what
 * the comparison needs: the text that elements holding offsets point into,
 * a direction, or a count of calls. a and b point to two elements of size
 * bytes, which the comparison must only read.
 *
 * The answers must be of one order, a strict weak ordering: no element
 * goes before itself, a before b means b after a, a before b and b
 * before c means a before c, and elements that compare equal to one
 * another compare the same way with every other. lc_string_compare and
 * lc_bytes_compare of <lightc/string.h> give such answers, and only the
 * sign of the result counts.
 */
typedef int32_t (*lc_sort_compare)(const void *a, const void *b, void *context);

/*
 * Sort the count elements of size bytes at base in place, into the order
 * that compare gives.
 *
 * It is a heapsort, bottom-up: compare is called at most 2 n log2 n + 2 n
 * times for count n, whatever the order of the elements, and about
 * n log2 n times for most, with context as its third argument.
 *
 * It is not stable: elements that compare equal may come out in another
 * order than the one they had. For a stable order, make no two elements
 * equal: give each its index in the array before the sort, or sort an
 * array of indexes, and have compare return the order of the indexes
 * when the keys are equal.
 *
 * Elements are moved only by swapping their bytes, eight bytes at a time
 * and then one at a time for the rest, so size may be any number, and
 * lc_sort needs no alignment of base, though compare may: an element of
 * 24 bytes is three swaps of eight, one of 4096 bytes 512. Nothing is
 * allocated, and no element is copied out of the array.
 *
 * With count 0 or 1, or size 0, there is nothing to order: lc_sort reads
 * and writes nothing and does not call compare, and base may then be
 * NULL. Otherwise base points to count * size bytes that it reads and
 * writes. That product is the size of the array, which must fit in a
 * size_t, as it does for any array in memory: when it does not, the call
 * is the caller's error, and lc_sort returns at once, reading and writing
 * nothing and calling compare never. It computes no product that could
 * overflow.
 *
 * With a compare whose answers are of no one order, lc_sort still makes
 * no more calls than the bound above, reads and writes only the array,
 * and leaves it holding the same elements, in an order that is not
 * defined. compare must not be NULL.
 */
[[gnu::nonnull(4)]]
void lc_sort(void *base, size_t count, size_t size, lc_sort_compare compare, void *context);

#endif /* LIGHTC_SORT_H */
