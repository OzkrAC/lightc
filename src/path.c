/*
 * path.c: paths as text. No system call, no state, no allocation: each
 * function reads its arguments and writes only the caller's buffer.
 *
 * Every function checks its whole input and measures its result before it
 * writes a byte, so a refused or oversized call leaves nothing in buf but
 * the empty string, and a buffer that is also the input is read in full
 * before it is changed.
 */

#include <lightc/path.h>
#include <lightc/string.h>

static bool is_dot(const char *c, size_t length) {
    return length == 1 && c[0] == '.';
}

static bool is_dot_dot(const char *c, size_t length) {
    return length == 2 && c[0] == '.' && c[1] == '.';
}

/*
 * The next component of path from *at that is not ".": sets *start and
 * *length to it, moves *at past it and returns true, or returns false at
 * the end of path. Runs of slashes and "." components are skipped; ".."
 * is returned as any other, for the caller to refuse.
 */
static bool next_component(const char *path, size_t *at, size_t *start, size_t *length) {
    size_t i = *at;
    for (;;) {
        while (path[i] == '/') i++;
        if (path[i] == '\0') {
            *at = i;
            return false;
        }
        size_t s = i;
        while (path[i] != '\0' && path[i] != '/') i++;
        if (is_dot(path + s, i - s)) continue;
        *start = s;
        *length = i - s;
        *at = i;
        return true;
    }
}

/* Does path have a ".." component? */
static bool has_dot_dot(const char *path) {
    size_t at = 0, start, length;
    while (next_component(path, &at, &start, &length))
        if (is_dot_dot(path + start, length)) return true;
    return false;
}

/* A failure: buf holds the empty string, when it has room for one. */
static lc_result fail(char *buf, size_t size, int32_t error, size_t needed) {
    if (size > 0) buf[0] = '\0';
    return (lc_result){ .value = (int64_t)needed, .error = error };
}

/* Is buf of size usable? NULL only with a size of 0. */
static bool buffer_ok(const char *buf, size_t size) {
    return buf != NULL || size == 0;
}

lc_result lc_path_join(char *buf, size_t size, const char *a, const char *b) {
    if (!buffer_ok(buf, size)) return lc_err(LC_ERR_INVAL);
    if (a == NULL || b == NULL || a[0] == '\0' || b[0] == '\0' || has_dot_dot(b))
        return fail(buf, size, LC_ERR_INVAL, 0);

    /* a without the slashes at its end, but for the first, when it is
     * slashes only: "/" stays "/". */
    size_t a_length = lc_string_length(a);
    while (a_length > 1 && a[a_length - 1] == '/') a_length--;
    /* b from its first byte that is not a slash. */
    size_t b_start = 0;
    while (b[b_start] == '/') b_start++;
    size_t b_length = lc_string_length(b + b_start);

    /* a ends in a slash now only when it is "/", which needs none added.
     * The sum cannot wrap: a and b are both in memory, which holds far
     * fewer than SIZE_MAX bytes. */
    size_t slash = b_length > 0 && a[a_length - 1] != '/' ? 1 : 0;
    size_t length = a_length + slash + b_length;
    if (length >= size) return fail(buf, size, LC_ERR_NAMETOOLONG, length);

    /* buf may be a: its first a_length bytes are then in place already,
     * and what follows them is written only after both were measured. */
    lc_bytes_move(buf, a, a_length);
    size_t out = a_length;
    if (slash) buf[out++] = '/';
    lc_bytes_move(buf + out, b + b_start, b_length);
    out += b_length;
    buf[out] = '\0';
    return lc_ok((int64_t)out);
}

lc_result lc_path_normalize(char *buf, size_t size, const char *path) {
    if (!buffer_ok(buf, size)) return lc_err(LC_ERR_INVAL);
    if (path == NULL || path[0] == '\0') return fail(buf, size, LC_ERR_INVAL, 0);
    bool absolute = path[0] == '/';

    /* Measure, and look for "..", writing nothing. */
    size_t at = 0, start, n, length = 0, count = 0;
    while (next_component(path, &at, &start, &n)) {
        if (is_dot_dot(path + start, n)) return fail(buf, size, LC_ERR_INVAL, 0);
        length += n + (absolute || count > 0 ? 1 : 0);
        count++;
    }
    if (count == 0) length = 1;  /* "/" or "." */
    if (length >= size) return fail(buf, size, LC_ERR_NAMETOOLONG, length);

    if (count == 0) {
        buf[0] = absolute ? '/' : '.';
        buf[1] = '\0';
        return lc_ok(1);
    }
    /* Write. The text written before a component is never longer than the
     * text read before it, so when buf is path, no byte is written before
     * it has been read. */
    size_t out = 0;
    at = 0;
    while (next_component(path, &at, &start, &n)) {
        if (absolute || out > 0) buf[out++] = '/';
        lc_bytes_move(buf + out, path + start, n);
        out += n;
    }
    buf[out] = '\0';
    return lc_ok((int64_t)out);
}

lc_result lc_path_parent(char *buf, size_t size, const char *path) {
    if (!buffer_ok(buf, size)) return lc_err(LC_ERR_INVAL);
    if (path == NULL || path[0] == '\0') return fail(buf, size, LC_ERR_INVAL, 0);

    size_t end = lc_string_length(path);
    while (end > 0 && path[end - 1] == '/') end--;
    const char *parent;
    size_t length;
    if (end == 0) {
        /* Slashes only: the root, which holds itself. */
        parent = "/";
        length = 1;
    } else {
        size_t start = end;
        while (start > 0 && path[start - 1] != '/') start--;
        if (is_dot(path + start, end - start) || is_dot_dot(path + start, end - start))
            return fail(buf, size, LC_ERR_INVAL, 0);
        length = start;
        while (length > 0 && path[length - 1] == '/') length--;
        if (start == 0) {
            parent = ".";
            length = 1;
        } else if (length == 0) {
            parent = "/";
            length = 1;
        } else {
            parent = path;
        }
    }
    if (length >= size) return fail(buf, size, LC_ERR_NAMETOOLONG, length);
    /* When buf is path, the parent is a prefix of it, or "." or "/", which
     * path's first byte and its NUL have room for. */
    lc_bytes_move(buf, parent, length);
    buf[length] = '\0';
    return lc_ok((int64_t)length);
}

lc_result lc_path_is_under(const char *path, const char *root) {
    if (path == NULL || root == NULL || path[0] == '\0' || root[0] == '\0')
        return lc_err(LC_ERR_INVAL);
    if ((path[0] == '/') != (root[0] == '/')) return lc_err(LC_ERR_INVAL);
    if (has_dot_dot(path) || has_dot_dot(root)) return lc_err(LC_ERR_INVAL);

    size_t path_at = 0, root_at = 0, ps, pn, rs, rn;
    for (;;) {
        bool more_root = next_component(root, &root_at, &rs, &rn);
        bool more_path = next_component(path, &path_at, &ps, &pn);
        if (!more_root) return lc_ok(more_path ? LC_PATH_BELOW_ROOT : LC_PATH_IS_ROOT);
        if (!more_path) return lc_ok(LC_PATH_NOT_UNDER);
        if (!lc_string_equal(path + ps, pn, root + rs, rn)) return lc_ok(LC_PATH_NOT_UNDER);
    }
}
