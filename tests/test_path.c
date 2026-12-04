/*
 * test_path.c: the lexical paths of <lightc/path.h>.
 *
 * Each writing call is made into a guarded buffer: a larger area filled
 * with a canary byte, of which the call is given only the first `size`
 * bytes, so a write past its size shows. expect_path() makes a call with
 * every size from 0 to the result's length + 1: all but the last miss it,
 * by one byte at the end, and must give LC_ERR_NAMETOOLONG with the length
 * and an empty buffer; the last fits it exactly. So every case of the
 * tables below is also a case of a fit and of a miss by one byte.
 *
 * test_index runs each function under a seccomp filter that allows no
 * system call, with the program's data read-only and no thread pointer:
 * that they make none and touch no state is checked there.
 */

#include "test.h"
#include <lightc/path.h>

/* --- The guarded buffer --- */

#define AREA   512
#define CANARY 0x5a

typedef enum { OP_JOIN, OP_NORMALIZE, OP_PARENT } path_op;

static const char *op_name(path_op op) {
    switch (op) {
    case OP_JOIN:      return "lc_path_join";
    case OP_NORMALIZE: return "lc_path_normalize";
    default:           return "lc_path_parent";
    }
}

static lc_result call(path_op op, char *buf, size_t size, const char *x, const char *y) {
    switch (op) {
    case OP_JOIN:      return lc_path_join(buf, size, x, y);
    case OP_NORMALIZE: return lc_path_normalize(buf, size, x);
    default:           return lc_path_parent(buf, size, x);
    }
}

static void fill(char *area) {
    lc_bytes_fill(area, CANARY, AREA);
}

/* Are the bytes of area from `from` on all the canary? */
static bool untouched(const char *area, size_t from) {
    for (size_t i = from; i < AREA; i++)
        if ((unsigned char)area[i] != CANARY) return false;
    return true;
}

static bool same_text(const char *a, const char *b) {
    return lc_string_equal(a, lc_string_length(a), b, lc_string_length(b));
}

static void print_quoted(const char *s) {
    if (s == NULL) {
        _test_print_text("NULL");
        return;
    }
    _test_print_text("\"");
    _test_print_text(s);
    _test_print_text("\"");
}

/* The call, printed before a FAIL line so that it says which case failed. */
static void print_call(path_op op, const char *x, const char *y, size_t size) {
    _test_print_text("  ");
    _test_print_text(op_name(op));
    _test_print_text("(");
    print_quoted(x);
    if (op == OP_JOIN) {
        _test_print_text(", ");
        print_quoted(y);
    }
    _test_print_text(") with size ");
    lc_print_unsigned(TEST_FD, size);
    _test_print_text(":\n");
}

/*
 * op on x (and y, for a join) gives `expected`. With every size below its
 * length + 1 the call gives LC_ERR_NAMETOOLONG, with the length as .value
 * and the empty string in buf when it has a byte, and with size 0 and buf
 * NULL the same; with length + 1 it gives the path. No call writes past
 * its size.
 */
static void expect_path(path_op op, const char *x, const char *y, const char *expected) {
    size_t length = lc_string_length(expected);
    char area[AREA];
    for (size_t size = 0; size <= length + 1; size++) {
        fill(area);
        lc_result r = call(op, area, size, x, y);
        bool fits = size == length + 1;
        bool good = untouched(area, size) && r.value == (int64_t)length &&
                    (fits ? r.error == 0 && same_text(area, expected)
                          : r.error == LC_ERR_NAMETOOLONG && (size == 0 || area[0] == '\0'));
        if (!good) {
            print_call(op, x, y, size);
            _test_print_text("    expected ");
            print_quoted(expected);
            _test_print_text(", got error ");
            _test_print_text(lc_error_name(r.error));
            _test_print_text(", value ");
            lc_print_signed(TEST_FD, r.value);
            if (r.error == 0) {
                _test_print_text(", text ");
                print_quoted(area);
            }
            _test_print_text(untouched(area, size) ? "\n" : ", and it wrote past its size\n");
        }
        TEST_ASSERT(good);
    }
    lc_result measured = call(op, NULL, 0, x, y);
    TEST_ASSERT_EQ(measured.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(measured.value, (int64_t)length);
}

/*
 * op on x (and y) is refused with LC_ERR_INVAL, whatever the size, with
 * the empty string in buf and nothing past its size written.
 */
static void expect_invalid(path_op op, const char *x, const char *y) {
    static const size_t sizes[] = { 0, 1, 2, 3, 8, AREA - 1 };
    char area[AREA];
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        size_t size = sizes[i];
        fill(area);
        lc_result r = call(op, area, size, x, y);
        bool good = r.error == LC_ERR_INVAL && r.value == 0 && untouched(area, size) &&
                    (size == 0 || area[0] == '\0');
        if (!good) {
            print_call(op, x, y, size);
            _test_print_text("    expected LC_ERR_INVAL and an empty buffer, got error ");
            _test_print_text(lc_error_name(r.error));
            if (r.error == 0) {
                _test_print_text(", text ");
                print_quoted(area);
            }
            _test_print_text("\n");
        }
        TEST_ASSERT(good);
    }
    TEST_ASSERT_EQ(call(op, NULL, 0, x, y).error, LC_ERR_INVAL);
}

/* lc_path_is_under(path, root) gives `place`, with error 0. */
static void expect_place(const char *path, const char *root, lc_path_place place) {
    lc_result r = lc_path_is_under(path, root);
    bool good = r.error == 0 && r.value == place;
    if (!good) {
        _test_print_text("  lc_path_is_under(");
        print_quoted(path);
        _test_print_text(", ");
        print_quoted(root);
        _test_print_text("): expected ");
        lc_print_signed(TEST_FD, place);
        _test_print_text(", got error ");
        _test_print_text(lc_error_name(r.error));
        _test_print_text(", value ");
        lc_print_signed(TEST_FD, r.value);
        _test_print_text("\n");
    }
    TEST_ASSERT(good);
}

/* lc_path_is_under(path, root) is refused with LC_ERR_INVAL. */
static void expect_place_invalid(const char *path, const char *root) {
    lc_result r = lc_path_is_under(path, root);
    if (r.error != LC_ERR_INVAL) {
        _test_print_text("  lc_path_is_under(");
        print_quoted(path);
        _test_print_text(", ");
        print_quoted(root);
        _test_print_text("): expected LC_ERR_INVAL, got error ");
        _test_print_text(lc_error_name(r.error));
        _test_print_text(", value ");
        lc_print_signed(TEST_FD, r.value);
        _test_print_text("\n");
    }
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
}

/* ===== lc_path_join ===== */

static void test_join_puts_one_slash_between(void) {
    expect_path(OP_JOIN, "a", "b", "a/b");
    expect_path(OP_JOIN, "/a", "b", "/a/b");
    expect_path(OP_JOIN, "/a/", "b", "/a/b");
    expect_path(OP_JOIN, "/a//", "//b", "/a/b");
    expect_path(OP_JOIN, "/", "b", "/b");
    expect_path(OP_JOIN, "//", "b", "/b");
    expect_path(OP_JOIN, "///", "///b", "/b");
    expect_path(OP_JOIN, ".", "b", "./b");
    expect_path(OP_JOIN, "./", "b", "./b");
    expect_path(OP_JOIN, "a/b", "c/d", "a/b/c/d");
}

/* Only the slashes where the two meet are folded: the rest is as written. */
static void test_join_keeps_the_rest_as_written(void) {
    expect_path(OP_JOIN, "a", "b/", "a/b/");
    expect_path(OP_JOIN, "a", "b//", "a/b//");
    expect_path(OP_JOIN, "a", "b//./c", "a/b//./c");
    expect_path(OP_JOIN, "a//./b", "c", "a//./b/c");
    expect_path(OP_JOIN, "a", ".", "a/.");
    expect_path(OP_JOIN, "a", "./", "a/./");
    expect_path(OP_JOIN, "a", "...", "a/...");
    expect_path(OP_JOIN, "a", "..b/b..", "a/..b/b..");
}

/* POSIX's rule makes an absolute second part replace the first. lightc's
 * join takes it under the first, as RESOLVE_IN_ROOT takes it under its
 * root, so a container's path joined to its root stays there. */
static void test_join_takes_an_absolute_second_part_under_the_first(void) {
    expect_path(OP_JOIN, "/srv/root", "/etc/passwd", "/srv/root/etc/passwd");
    expect_path(OP_JOIN, "/srv/root/", "///etc", "/srv/root/etc");
    expect_path(OP_JOIN, "rootfs", "/dev/null", "rootfs/dev/null");

    char buf[64];
    lc_result r = lc_path_join(buf, sizeof buf, "/srv/root", "/etc/passwd");
    TEST_REQUIRE_EQ(r.error, 0);
    expect_place(buf, "/srv/root", LC_PATH_BELOW_ROOT);
}

/* A second part of slashes only names the first itself. */
static void test_join_of_slashes_only_is_the_first(void) {
    expect_path(OP_JOIN, "/srv/root", "/", "/srv/root");
    expect_path(OP_JOIN, "/srv/root/", "//", "/srv/root");
    expect_path(OP_JOIN, "/", "/", "/");
    expect_path(OP_JOIN, "//", "///", "/");
    expect_path(OP_JOIN, "a//", "/", "a");
    expect_path(OP_JOIN, ".", "/", ".");
}

/* A ".." in the second part could lead out of the first: refused. */
static void test_join_refuses_dot_dot_in_the_second_part(void) {
    static const char *const refused[] = {
        "..", "../", "../x", "x/..", "x/../", "x/../y", "/..", "//../x", "./..", "x/./../y", "a/b/c/..",
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++)
        expect_invalid(OP_JOIN, "/srv/root", refused[i]);
    /* The first part is the caller's, taken as given. */
    expect_path(OP_JOIN, "../a", "b", "../a/b");
    expect_path(OP_JOIN, "/a/..", "b", "/a/../b");
}

static void test_join_refuses_an_empty_part(void) {
    expect_invalid(OP_JOIN, "", "b");
    expect_invalid(OP_JOIN, "a", "");
    expect_invalid(OP_JOIN, "", "");
    expect_invalid(OP_JOIN, NULL, "b");
    expect_invalid(OP_JOIN, "a", NULL);
}

/* A path that fits its buffer exactly, and one that misses it by a byte. */
static void test_join_fits_exactly_or_misses_by_one(void) {
    char area[AREA];
    fill(area);
    lc_result r = lc_path_join(area, 8, "/abc", "de");      /* "/abc/de": 7 and a NUL */
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, (int64_t)7);
    TEST_ASSERT(same_text(area, "/abc/de"));
    TEST_ASSERT(untouched(area, 8));

    fill(area);
    r = lc_path_join(area, 7, "/abc", "de");
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(r.value, (int64_t)7);
    TEST_ASSERT_EQ(area[0], '\0');
    TEST_ASSERT(untouched(area, 7));

    /* No cut where the parts meet either: a fits, a and its slash fit. */
    fill(area);
    r = lc_path_join(area, 6, "/abc", "de");
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(area[0], '\0');
    TEST_ASSERT(untouched(area, 6));
}

/* buf may be a itself; on an error it holds the empty string. */
static void test_join_in_place(void) {
    char buf[24] = "/srv/root/";
    lc_result r = lc_path_join(buf, sizeof buf, buf, "etc");
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(same_text(buf, "/srv/root/etc"));
    r = lc_path_join(buf, sizeof buf, buf, "/passwd");
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, (int64_t)20);
    TEST_ASSERT(same_text(buf, "/srv/root/etc/passwd"));
    r = lc_path_join(buf, sizeof buf, buf, "/");
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(same_text(buf, "/srv/root/etc/passwd"));
    r = lc_path_join(buf, sizeof buf, buf, "more");          /* 25 bytes and a NUL */
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(r.value, (int64_t)25);
    TEST_ASSERT_EQ(buf[0], '\0');
}

/* ===== lc_path_normalize ===== */

static void test_normalize_absolute(void) {
    expect_path(OP_NORMALIZE, "/", "", "/");
    expect_path(OP_NORMALIZE, "//", "", "/");
    expect_path(OP_NORMALIZE, "///", "", "/");
    expect_path(OP_NORMALIZE, "/.", "", "/");
    expect_path(OP_NORMALIZE, "/./", "", "/");
    expect_path(OP_NORMALIZE, "/././/.", "", "/");
    expect_path(OP_NORMALIZE, "/a", "", "/a");
    expect_path(OP_NORMALIZE, "/a/", "", "/a");
    expect_path(OP_NORMALIZE, "/a///", "", "/a");
    expect_path(OP_NORMALIZE, "//a//b/", "", "/a/b");
    expect_path(OP_NORMALIZE, "/./a/./b/.", "", "/a/b");
    expect_path(OP_NORMALIZE, "/a/b/c", "", "/a/b/c");
}

static void test_normalize_relative(void) {
    expect_path(OP_NORMALIZE, ".", "", ".");
    expect_path(OP_NORMALIZE, "./", "", ".");
    expect_path(OP_NORMALIZE, ".//.", "", ".");
    expect_path(OP_NORMALIZE, "a", "", "a");
    expect_path(OP_NORMALIZE, "a/", "", "a");
    expect_path(OP_NORMALIZE, "a//", "", "a");
    expect_path(OP_NORMALIZE, "./a/./b", "", "a/b");
    expect_path(OP_NORMALIZE, "a//b", "", "a/b");
    expect_path(OP_NORMALIZE, "a/./b/", "", "a/b");
    /* Names that only look like "." or "..". */
    expect_path(OP_NORMALIZE, "...", "", "...");
    expect_path(OP_NORMALIZE, ".a/b./..c/c..", "", ".a/b./..c/c..");
}

static void test_normalize_refuses_dot_dot_anywhere(void) {
    static const char *const refused[] = {
        "..", "../", "../a", "a/..", "a/../", "a/../b", "a/b/..", "./..",
        "/..", "/../", "/../a", "/a/..", "/a/../", "/a/../b", "//..//", "/a/./../b",
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++)
        expect_invalid(OP_NORMALIZE, refused[i], NULL);
}

static void test_normalize_refuses_an_empty_path(void) {
    expect_invalid(OP_NORMALIZE, "", NULL);
    expect_invalid(OP_NORMALIZE, NULL, NULL);
}

static void test_normalize_in_place(void) {
    char a[] = "//a/./b//c/";
    lc_result r = lc_path_normalize(a, sizeof a, a);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, (int64_t)6);
    TEST_ASSERT(same_text(a, "/a/b/c"));

    char b[] = "./x/./y/";
    r = lc_path_normalize(b, sizeof b, b);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(same_text(b, "x/y"));

    char c[] = "///";
    r = lc_path_normalize(c, sizeof c, c);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(same_text(c, "/"));

    char d[] = "./";
    r = lc_path_normalize(d, sizeof d, d);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(same_text(d, "."));

    char e[] = "/a/../b";
    r = lc_path_normalize(e, sizeof e, e);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(e[0], '\0');
}

/* The normal form of a normal form is itself. */
static void test_normalize_is_idempotent(void) {
    static const char *const paths[] = {
        "/", "//a//b/", ".", "./", "a/./b/", "/./x/./y/.", "...", ".a/b.",
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        char once[64], twice[64];
        lc_result r = lc_path_normalize(once, sizeof once, paths[i]);
        TEST_REQUIRE_EQ(r.error, 0);
        lc_result s = lc_path_normalize(twice, sizeof twice, once);
        TEST_REQUIRE_EQ(s.error, 0);
        TEST_ASSERT_EQ(r.value, s.value);
        TEST_ASSERT(same_text(once, twice));
    }
}

/* ===== lc_path_parent ===== */

static void test_parent_of_each_shape(void) {
    expect_path(OP_PARENT, "/", NULL, "/");
    expect_path(OP_PARENT, "///", NULL, "/");
    expect_path(OP_PARENT, "a", NULL, ".");
    expect_path(OP_PARENT, "a/", NULL, ".");
    expect_path(OP_PARENT, "a//", NULL, ".");
    expect_path(OP_PARENT, "/a", NULL, "/");
    expect_path(OP_PARENT, "/a/", NULL, "/");
    expect_path(OP_PARENT, "//a", NULL, "/");
    expect_path(OP_PARENT, "/a/b", NULL, "/a");
    expect_path(OP_PARENT, "/a/b/", NULL, "/a");
    expect_path(OP_PARENT, "/a//b//", NULL, "/a");
    expect_path(OP_PARENT, "a/b", NULL, "a");
    expect_path(OP_PARENT, "a//b", NULL, "a");
    expect_path(OP_PARENT, "./a", NULL, ".");
    expect_path(OP_PARENT, "a/b/c", NULL, "a/b");
    expect_path(OP_PARENT, "...", NULL, ".");
}

/* Before the last component the text is kept, "." and ".." in it too: the
 * kernel finds the last component in the directory that text names. */
static void test_parent_keeps_what_comes_before_the_last_component(void) {
    expect_path(OP_PARENT, "../a", NULL, "..");
    expect_path(OP_PARENT, "../../a", NULL, "../..");
    expect_path(OP_PARENT, "a/../b", NULL, "a/..");
    expect_path(OP_PARENT, "a/./b", NULL, "a/.");
    expect_path(OP_PARENT, "/a//./b", NULL, "/a//.");
}

/* A last component of "." or ".." is not in the directory the text before
 * it names. */
static void test_parent_refuses_dot_and_dot_dot_last(void) {
    static const char *const refused[] = {
        ".", "./", ".//", "/.", "/./", "a/.", "a/./", "..", "../", "/..", "/../", "a/..", "a/b/../", "../..",
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++)
        expect_invalid(OP_PARENT, refused[i], NULL);
}

static void test_parent_refuses_an_empty_path(void) {
    expect_invalid(OP_PARENT, "", NULL);
    expect_invalid(OP_PARENT, NULL, NULL);
}

static void test_parent_in_place(void) {
    char a[] = "/srv/root/etc/";
    lc_result r = lc_path_parent(a, sizeof a, a);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, (int64_t)9);
    TEST_ASSERT(same_text(a, "/srv/root"));
    r = lc_path_parent(a, sizeof a, a);
    TEST_ASSERT(same_text(a, "/srv"));
    r = lc_path_parent(a, sizeof a, a);
    TEST_ASSERT(same_text(a, "/"));
    r = lc_path_parent(a, sizeof a, a);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(same_text(a, "/"));

    char b[] = "a";
    r = lc_path_parent(b, sizeof b, b);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(same_text(b, "."));
    r = lc_path_parent(b, sizeof b, b);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(b[0], '\0');
}

/* ===== Buffers of all three ===== */

/* A NULL buffer measures with a size of 0, and is refused with any other. */
static void test_null_buffer_only_with_size_zero(void) {
    TEST_ASSERT_EQ(lc_path_join(NULL, 0, "a", "b").error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(lc_path_join(NULL, 0, "a", "b").value, (int64_t)3);
    TEST_ASSERT_EQ(lc_path_join(NULL, 4, "a", "b").error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_path_normalize(NULL, 0, "//a/").value, (int64_t)2);
    TEST_ASSERT_EQ(lc_path_normalize(NULL, 3, "//a/").error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_path_parent(NULL, 0, "/a/b").value, (int64_t)2);
    TEST_ASSERT_EQ(lc_path_parent(NULL, 3, "/a/b").error, LC_ERR_INVAL);
}

/* ===== lc_path_is_under ===== */

/* "/a/bc" starts with "/a/b", but is not under it. */
static void test_is_under_compares_whole_components(void) {
    expect_place("/a/bc", "/a/b", LC_PATH_NOT_UNDER);
    expect_place("/a/b", "/a/bc", LC_PATH_NOT_UNDER);
    expect_place("/a/bc/d", "/a/b", LC_PATH_NOT_UNDER);
    expect_place("/ab", "/a", LC_PATH_NOT_UNDER);
    expect_place("/a", "/a/b", LC_PATH_NOT_UNDER);
    expect_place("/b", "/a", LC_PATH_NOT_UNDER);
    expect_place("/a/b/c", "/a/b", LC_PATH_BELOW_ROOT);
    expect_place("/a/b/c/d", "/a", LC_PATH_BELOW_ROOT);
    expect_place("bc", "b", LC_PATH_NOT_UNDER);
    expect_place("b/c", "b", LC_PATH_BELOW_ROOT);
}

/* A path with root's components and no more is root itself, however it is
 * spelled. */
static void test_is_under_root_equal_to_path(void) {
    expect_place("/a/b", "/a/b", LC_PATH_IS_ROOT);
    expect_place("/a/b/", "/a/b", LC_PATH_IS_ROOT);
    expect_place("/a/b", "/a/b/", LC_PATH_IS_ROOT);
    expect_place("/a//b/./", "/a/b", LC_PATH_IS_ROOT);
    expect_place("//a/b", "/a/./b//", LC_PATH_IS_ROOT);
    expect_place("a", "a", LC_PATH_IS_ROOT);
    expect_place("./a/", "a", LC_PATH_IS_ROOT);
    expect_place(".", ".", LC_PATH_IS_ROOT);
    expect_place("./", ".", LC_PATH_IS_ROOT);
}

/* "/" holds every absolute path, and "." every relative one. */
static void test_is_under_root_slash(void) {
    expect_place("/", "/", LC_PATH_IS_ROOT);
    expect_place("//", "/", LC_PATH_IS_ROOT);
    expect_place("/.", "/", LC_PATH_IS_ROOT);
    expect_place("/", "//", LC_PATH_IS_ROOT);
    expect_place("/a", "/", LC_PATH_BELOW_ROOT);
    expect_place("/a/b/", "/", LC_PATH_BELOW_ROOT);
    expect_place("a", ".", LC_PATH_BELOW_ROOT);
    expect_place("a/b", "./", LC_PATH_BELOW_ROOT);
    expect_place_invalid("a", "/");
    expect_place_invalid("/a", ".");
}

static void test_is_under_refuses_dot_dot_anywhere(void) {
    expect_place_invalid("/a/..", "/a");
    expect_place_invalid("/a/b/..", "/a");
    expect_place_invalid("/a/../b", "/");
    expect_place_invalid("/..", "/");
    expect_place_invalid("/proc/../proc", "/proc");
    expect_place_invalid("/proc/../etc", "/proc");
    expect_place_invalid("/x", "/a/..");
    expect_place_invalid("/a/b", "/a/../a");
    expect_place_invalid("../a", ".");
    expect_place_invalid("..", ".");
    expect_place_invalid("a", "..");
    /* Past where the two part ways too. */
    expect_place_invalid("/b/..", "/a");
    /* Names that only look like "..". */
    expect_place("/a/.../b", "/a", LC_PATH_BELOW_ROOT);
    expect_place("/a/..b", "/a", LC_PATH_BELOW_ROOT);
}

static void test_is_under_refuses_empty_and_mixed_paths(void) {
    expect_place_invalid("", "/");
    expect_place_invalid("/", "");
    expect_place_invalid("", "");
    expect_place_invalid(NULL, "/");
    expect_place_invalid("/", NULL);
    expect_place_invalid("a", "/a");
    expect_place_invalid("/a", "a");
    expect_place_invalid("./a", "/");
}

/* The checks of a deny list, as a container runtime makes them before it
 * mounts a volume: an error is a refusal, so ".." cannot get by. */
static bool denied(const char *destination) {
    static const char *const deny[] = { "/proc", "/sys", "/dev" };
    for (size_t i = 0; i < sizeof deny / sizeof deny[0]; i++) {
        lc_result r = lc_path_is_under(destination, deny[i]);
        if (r.error != 0 || r.value != LC_PATH_NOT_UNDER) return true;
    }
    return false;
}

static void test_is_under_as_a_deny_list(void) {
    TEST_ASSERT(denied("/proc"));
    TEST_ASSERT(denied("/proc/"));
    TEST_ASSERT(denied("//proc//1"));
    TEST_ASSERT(denied("/./sys/fs"));
    TEST_ASSERT(denied("/dev/null"));
    TEST_ASSERT(denied("/srv/../proc"));
    TEST_ASSERT(denied("/proc/.."));
    TEST_ASSERT(denied("proc"));
    TEST_ASSERT(!denied("/procfs"));
    TEST_ASSERT(!denied("/srv/proc"));
    TEST_ASSERT(!denied("/devices"));
    TEST_ASSERT(!denied("/"));
    /* Below /dev, not /dev itself. */
    TEST_ASSERT_EQ(lc_path_is_under("/dev/null", "/dev").value, (int64_t)LC_PATH_BELOW_ROOT);
    TEST_ASSERT_EQ(lc_path_is_under("/dev/", "/dev").value, (int64_t)LC_PATH_IS_ROOT);
}

/* ===== Generated paths ===== */

static uint64_t rng_state = 0x9e3779b97f4a7c15u;

static uint64_t next_random(void) {
    uint64_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

/* A path of up to 5 components of a small set, with runs of slashes,
 * "." and "..", absolute or relative, with or without a slash at the
 * end; empty at times. Returns its length. */
static size_t random_path(char *out, bool allow_dot_dot) {
    static const char *const parts[] = { "a", "b", "bc", "b.", "...", "..b", ".", "..", "" };
    size_t count = sizeof parts / sizeof parts[0];
    size_t n = 0;
    uint64_t r = next_random();
    if (r & 1) out[n++] = '/';
    if (r & 2) out[n++] = '/';
    size_t components = (size_t)((r >> 2) % 6);
    for (size_t i = 0; i < components; i++) {
        const char *part;
        do part = parts[next_random() % count];
        while (!allow_dot_dot && same_text(part, ".."));
        size_t pl = lc_string_length(part);
        lc_bytes_copy(out + n, part, pl);
        n += pl;
        if (i + 1 < components || (r & 0x100)) {
            out[n++] = '/';
            if (r & 0x200) out[n++] = '/';
        }
    }
    out[n] = '\0';
    return n;
}

/* The components of path, without "" and ".", into parts; false on a "..". */
static bool split(const char *path, const char *parts[], size_t lengths[], size_t *count) {
    *count = 0;
    size_t i = 0;
    while (path[i]) {
        while (path[i] == '/') i++;
        size_t s = i;
        while (path[i] && path[i] != '/') i++;
        size_t n = i - s;
        if (n == 0 || (n == 1 && path[s] == '.')) continue;
        if (n == 2 && path[s] == '.' && path[s + 1] == '.') return false;
        parts[*count] = path + s;
        lengths[*count] = n;
        (*count)++;
    }
    return true;
}

/* The normal form, written the plain way: the model lc_path_normalize is
 * held to. False where it must refuse the path. */
static bool model_normalize(const char *path, char *out) {
    const char *parts[64];
    size_t lengths[64], count;
    if (path[0] == '\0' || !split(path, parts, lengths, &count)) return false;
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (path[0] == '/' || i > 0) out[n++] = '/';
        lc_bytes_copy(out + n, parts[i], lengths[i]);
        n += lengths[i];
    }
    if (count == 0) out[n++] = path[0] == '/' ? '/' : '.';
    out[n] = '\0';
    return true;
}

/*
 * Over many generated paths, the four functions agree with the model of
 * the normal form and with each other, and no call writes past its size.
 */
static void test_generated_paths_agree(void) {
    char area[AREA];
    int failures = 0;
    for (int round = 0; round < 20000 && failures < 5; round++) {
        char p[128], q[128], model[128], normal[128], again[128];
        size_t pl = random_path(p, true);
        random_path(q, round & 1);

        /* lc_path_normalize matches the model, with a size that may miss. */
        bool ok = model_normalize(p, model);
        size_t size = (size_t)(next_random() % (pl + 3));
        fill(area);
        lc_result r = lc_path_normalize(area, size, p);
        bool good = untouched(area, size) && (size == 0 || r.error == 0 || area[0] == '\0');
        if (!ok) good = good && r.error == LC_ERR_INVAL;
        else if (lc_string_length(model) < size) good = good && r.error == 0 && same_text(area, model);
        else good = good && r.error == LC_ERR_NAMETOOLONG && r.value == (int64_t)lc_string_length(model);
        if (!good) {
            print_call(OP_NORMALIZE, p, NULL, size);
            failures++;
        }
        TEST_ASSERT(good);
        if (!ok) continue;

        /* Idempotent, and the same place as path, both ways round. */
        TEST_REQUIRE_EQ(lc_path_normalize(normal, sizeof normal, p).error, 0);
        TEST_REQUIRE_EQ(lc_path_normalize(again, sizeof again, normal).error, 0);
        TEST_ASSERT(same_text(normal, again));
        if (p[0] != '\0') {
            TEST_ASSERT_EQ(lc_path_is_under(p, normal).value, (int64_t)LC_PATH_IS_ROOT);
            TEST_ASSERT_EQ(lc_path_is_under(normal, p).value, (int64_t)LC_PATH_IS_ROOT);
        }

        /* The parent holds the path, one component up. */
        char parent[128];
        r = lc_path_parent(parent, sizeof parent, p);
        if (r.error == 0 && !same_text(normal, "/")) {
            lc_result u = lc_path_is_under(p, parent);
            if (u.error != 0 || u.value != LC_PATH_BELOW_ROOT) {
                print_call(OP_PARENT, p, NULL, sizeof parent);
                failures++;
            }
            TEST_ASSERT_EQ(u.value, (int64_t)LC_PATH_BELOW_ROOT);
        } else if (r.error != 0) {
            /* Refused only for a last component of "." or nothing at all. */
            TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
        }

        /* A join stays under its first part, and normalizes as the two
         * parts written one after the other. */
        char joined[300], both[300], model_joined[300];
        r = lc_path_join(joined, sizeof joined, p, q);
        const char *parts[64];
        size_t lengths[64], count;
        bool q_ok = q[0] != '\0' && split(q, parts, lengths, &count);
        if (!q_ok) {
            TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
            continue;
        }
        TEST_REQUIRE_EQ(r.error, 0);
        lc_result u = lc_path_is_under(joined, p);
        TEST_ASSERT_EQ(u.error, 0);
        TEST_ASSERT_EQ(u.value, (int64_t)(count == 0 ? LC_PATH_IS_ROOT : LC_PATH_BELOW_ROOT));
        size_t n = lc_string_length(p);
        lc_bytes_copy(both, p, n);
        both[n++] = '/';
        lc_bytes_copy(both + n, q, lc_string_length(q) + 1);
        TEST_REQUIRE(model_normalize(both, model_joined));
        TEST_REQUIRE_EQ(lc_path_normalize(again, sizeof again, joined).error, 0);
        TEST_ASSERT(same_text(again, model_joined));
    }
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    TEST_RUN(test_join_puts_one_slash_between);
    TEST_RUN(test_join_keeps_the_rest_as_written);
    TEST_RUN(test_join_takes_an_absolute_second_part_under_the_first);
    TEST_RUN(test_join_of_slashes_only_is_the_first);
    TEST_RUN(test_join_refuses_dot_dot_in_the_second_part);
    TEST_RUN(test_join_refuses_an_empty_part);
    TEST_RUN(test_join_fits_exactly_or_misses_by_one);
    TEST_RUN(test_join_in_place);

    TEST_RUN(test_normalize_absolute);
    TEST_RUN(test_normalize_relative);
    TEST_RUN(test_normalize_refuses_dot_dot_anywhere);
    TEST_RUN(test_normalize_refuses_an_empty_path);
    TEST_RUN(test_normalize_in_place);
    TEST_RUN(test_normalize_is_idempotent);

    TEST_RUN(test_parent_of_each_shape);
    TEST_RUN(test_parent_keeps_what_comes_before_the_last_component);
    TEST_RUN(test_parent_refuses_dot_and_dot_dot_last);
    TEST_RUN(test_parent_refuses_an_empty_path);
    TEST_RUN(test_parent_in_place);

    TEST_RUN(test_null_buffer_only_with_size_zero);

    TEST_RUN(test_is_under_compares_whole_components);
    TEST_RUN(test_is_under_root_equal_to_path);
    TEST_RUN(test_is_under_root_slash);
    TEST_RUN(test_is_under_refuses_dot_dot_anywhere);
    TEST_RUN(test_is_under_refuses_empty_and_mixed_paths);
    TEST_RUN(test_is_under_as_a_deny_list);

    TEST_RUN(test_generated_paths_agree);
    return test_main();
}
