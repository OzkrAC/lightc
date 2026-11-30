#ifndef LIGHTC_PATH_H
#define LIGHTC_PATH_H

#include "types.h"

/*
 * Paths, read as text: join two, bring one to a single spelling, find the
 * directory that holds one, and tell whether one is under another.
 *
 * Purely lexical. Each function reads only the text it is given: none
 * makes a system call, keeps state or allocates, so a signal handler and
 * the child of a raw clone may call any of them, and two threads may call
 * them at once.
 *
 * A path is read as components between slashes:
 *
 *   - a run of slashes is one separator, and Linux reads "//" at the start
 *     as "/";
 *   - slashes at the end name no component: "a/" is a, which the kernel
 *     then requires to be a directory;
 *   - "." names the directory it is in, so it adds no component: "a/./b"
 *     is a/b;
 *   - ".." names the directory above the one before it, and which that is
 *     depends on the filesystem: when a is a symlink, "a/.." is the
 *     directory above where a leads, not the one that holds a. So each
 *     function refuses a ".." it would have to see through, with
 *     LC_ERR_INVAL, rather than guess.
 *
 * An empty path, or NULL, names no file, as the kernel's ENOENT for it
 * says: each function refuses one with LC_ERR_INVAL. "." is the current
 * directory, and "/" the root.
 *
 * What the text cannot say: a symlink in a path can lead anywhere, out of
 * any root too. That "/srv/root/etc/passwd" is under "/srv/root" holds for
 * the text, not for the file the kernel finds there, if etc is a link to
 * "/etc". To open a path that stays in a directory whatever links it holds,
 * use lc_openat_in of <lightc/io.h>, which resolves it with openat2's
 * RESOLVE_IN_ROOT, as if that directory were the root.
 *
 * Buffers: lc_path_join, lc_path_normalize and lc_path_parent write a path
 * into buf, of size bytes, and never write past it:
 *
 *   - On success, buf holds the path and a NUL, and .value is the path's
 *     length, without the NUL.
 *   - When the path and its NUL need more than size bytes, nothing is cut:
 *     the error is LC_ERR_NAMETOOLONG, and .value is the length the path
 *     would have, so a buffer of .value + 1 bytes holds it.
 *   - On any error, buf holds the empty string, which each function here
 *     refuses and the kernel finds no file at, so a caller that drops the
 *     error opens nothing. .value is 0 but for LC_ERR_NAMETOOLONG.
 *   - The checks of the input come first: a path they refuse gives
 *     LC_ERR_INVAL whatever the size.
 *   - A size of 0 writes nothing, and buf may then be NULL: such a call
 *     measures. A NULL buf with any other size gives LC_ERR_INVAL.
 *
 * Each says whether buf may be one of its inputs. There is no limit on a
 * length but the buffer's: the kernel refuses a path of 4096 bytes or more
 * with ENAMETOOLONG when it is used.
 */

/* Where lc_path_is_under finds path, in its .value. */
typedef enum {
    LC_PATH_NOT_UNDER = 0,  /* path is neither root nor below it */
    LC_PATH_IS_ROOT = 1,    /* path has root's components and no more: it is root */
    LC_PATH_BELOW_ROOT = 2  /* path has root's components and more: it is below root */
} lc_path_place;

/*
 * Write into buf the path that b names inside the directory a: a, one
 * slash, and b.
 *
 * b is read as a path in a's tree, as if a were the root, so an absolute b
 * goes under a, never in place of it, as it would by POSIX's rule for a
 * join: "/srv/root" and "/etc/passwd" make "/srv/root/etc/passwd". That is
 * how openat2's RESOLVE_IN_ROOT, and so lc_openat_in, read an absolute
 * path. The slashes where the two meet become one: those at a's end and
 * those at b's start. A b of slashes only, such as "/", names a itself:
 * the result is then a without the slashes at its end, and "/" for "/".
 *
 * A ".." component in b could lead out of a, so it gives LC_ERR_INVAL.
 * The rest of both is kept as written, "//" and "." inside them too:
 * lc_path_normalize folds those. a is the caller's: a ".." in it is
 * taken as given, as is any symlink.
 *
 * So for an a without "..", lc_path_is_under(result, a) gives
 * LC_PATH_IS_ROOT or LC_PATH_BELOW_ROOT. The result stays under a as text;
 * a symlink inside a can still lead out of it when the result is opened,
 * which lc_openat_in prevents.
 *
 * An empty or NULL a or b gives LC_ERR_INVAL: "." names the current
 * directory, and "/" for b names a itself. buf may be a itself, to add to
 * a path in its own buffer, but must overlap neither b nor a in any other
 * way; on an error buf holds the empty string, so an a joined in place
 * is lost. The buffer rules are those at the top of this header.
 */
[[nodiscard]] lc_result lc_path_join(char *buf, size_t size, const char *a, const char *b);

/*
 * Write into buf the one spelling of path: its components with one slash
 * between each two, no "." component, and no slash at the end.
 *
 * An absolute path starts with one slash, and is "/" when it has no
 * component: "//a//b/" is "/a/b", and "/", "//" and "/./" are "/". A
 * relative one starts with its first component, and is "." when it has
 * none: "./a/./b" is "a/b", and ".", "./" and ".//." are ".".
 *
 * A ".." anywhere gives LC_ERR_INVAL, as folding it needs the filesystem.
 * The slash at the end that the normal form drops was a request that the
 * file be a directory, which the kernel then checks, and "a/." makes the
 * same request; open with O_DIRECTORY where that matters. That aside,
 * every spelling of one normal form names the same file.
 *
 * buf may be path itself, to normalize it in place, but must not overlap
 * it in any other way; on an error buf holds the empty string, so a path
 * normalized in place is lost. The buffer rules are those at the top of
 * this header.
 */
[[nodiscard]] lc_result lc_path_normalize(char *buf, size_t size, const char *path);

/*
 * Write into buf the path of the directory that holds path's last
 * component.
 *
 * The slashes at path's end are dropped first, and so are those between
 * the last component and what comes before it: "/a/b" gives "/a", "a/b/"
 * gives "a", "a//b" gives "a" and "//a" gives "/". A path of one
 * component has no slash before it: "a" and "a/" give ".", the current
 * directory, and "/a" gives "/". A path of slashes only is the root, which
 * holds itself: "/" gives "/".
 *
 * The last component must be a name: when it is "." or "..", as in ".",
 * "/.", "a/." or "a/..", the directory that holds what it names is not in
 * the text, and the call gives LC_ERR_INVAL. What comes before it is kept
 * as written, "//", "." and ".." inside it too: "../a" gives "..", and
 * "a/./b" gives "a/.". The result is exact whatever links that part holds:
 * the kernel looks path's last component up in the directory the result
 * names. So it is the directory to fsync after making, renaming or
 * removing that component, and the one lc_file_sync_parent syncs for each
 * path but those this refuses.
 *
 * buf may be path itself, to cut it in place, but must not overlap it in
 * any other way; on an error buf holds the empty string, so a path cut in
 * place is lost. The buffer rules are those at the top of this header.
 */
[[nodiscard]] lc_result lc_path_parent(char *buf, size_t size, const char *path);

/*
 * Tell whether path is root, or below it, by comparing their components.
 *
 * .value is an lc_path_place: LC_PATH_IS_ROOT when path has root's
 * components and no more, LC_PATH_BELOW_ROOT when it has them and more,
 * and LC_PATH_NOT_UNDER otherwise. So .value != LC_PATH_NOT_UNDER is "root
 * or something in it", and .value == LC_PATH_BELOW_ROOT is "something in
 * root, but not root".
 *
 * Whole components are compared, each run of slashes and each "." left
 * out, and the slashes at the end: "/a/bc" is not under "/a/b", and
 * "/a//b/./" is "/a/b". The root "/" holds every absolute path, "/"
 * itself as LC_PATH_IS_ROOT, and "." every relative one.
 *
 * Errors, each LC_ERR_INVAL, where the text cannot answer: path or root
 * empty or NULL; a ".." anywhere in either, as "/a/b/.." is under "/a"
 * only when b is no symlink; and one of them absolute with the other
 * relative, as the answer would depend on the current directory. A
 * question that may fail so must test .error first: a deny list that took
 * an error for "not under" would let "/proc/../proc" by.
 *
 * The answer is the text's. A symlink below root can lead out of it, so a
 * path this calls below root can name a file outside: lc_openat_in opens
 * one confined to root.
 */
[[nodiscard, gnu::pure]] lc_result lc_path_is_under(const char *path, const char *root);

#endif /* LIGHTC_PATH_H */
