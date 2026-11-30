#ifndef LIGHTC_IO_H
#define LIGHTC_IO_H

#include "types.h"

/*
 * Buffered I/O — readers, writers, file utilities, directory listing.
 *
 * Writers buffer output and flush to the kernel in batches.
 * Readers buffer input and refill from the kernel when exhausted.
 * File utilities handle common whole-file operations.
 * Opening in a root confines a path to a directory with openat2.
 * File status comes from the statx syscall.
 * Directory listing wraps the getdents64 syscall, and the directory walk
 * goes through a tree with it, one fd per level, following no symlink.
 * Mapped files map a whole file into memory, read-only, with mmap.
 */

/* ========================================================================
 * Buffered Writer
 *
 * Each put returns an lc_result whose value is the number of bytes it
 * accepted, buffered or written, on error too. Its error is:
 *   0             every byte was accepted.
 *   LC_ERR_AGAIN  the fd is non-blocking and would block: put the bytes
 *                 not accepted again once it is writable. It is not
 *                 sticky. A number put can stop partway through its
 *                 digits, so on a non-blocking fd format a number into
 *                 a string first and put that.
 *   any other     a write failed (ENOSPC, EPIPE, EIO, ...). The error is
 *                 sticky: it stays in `error`, and every later put, flush
 *                 and destroy returns it and writes nothing.
 * On a blocking fd only a sticky error stops a put, so checking the result
 * of the last flush or of destroy is enough there.
 * ======================================================================== */

typedef struct {
    int32_t  fd;
    int32_t  error;        /* sticky write error (errno), 0 = none */
    uint8_t *buffer;
    size_t   capacity;
    size_t   used;
} lc_writer;

/* Create a buffered writer for the given file descriptor.
 * Allocates an internal buffer of `buffer_size` bytes. With a size of 0, or
 * if the allocation fails, the writer is unbuffered: each put writes to the
 * fd at once. */
lc_writer lc_writer_create(int32_t fd, size_t buffer_size);

/* Destroy a writer, flushing any remaining data and freeing the buffer.
 * Returns the result of that flush: on an error, the bytes it did not write
 * are lost. On a non-blocking fd, flush until it succeeds first. */
[[nodiscard]] lc_result lc_writer_destroy(lc_writer *writer);

/* Flush all buffered data to the file descriptor. value = bytes written.
 * On LC_ERR_AGAIN the bytes not written stay buffered: flush again once the
 * fd is writable. */
[[nodiscard]] lc_result lc_writer_flush(lc_writer *writer);

/* Write a single byte. */
lc_result lc_writer_put_byte(lc_writer *writer, uint8_t byte);

/* Write `length` bytes of `str`. */
lc_result lc_writer_put_string(lc_writer *writer, const char *str, size_t length);

/* Write a single character. */
lc_result lc_writer_put_char(lc_writer *writer, char c);

/* Write `length` bytes of `str`, followed by a newline. value counts the
 * newline too. */
lc_result lc_writer_put_line(lc_writer *writer, const char *str, size_t length);

/* Write a signed integer in decimal. */
lc_result lc_writer_put_signed(lc_writer *writer, int64_t value);

/* Write an unsigned integer in decimal. */
lc_result lc_writer_put_unsigned(lc_writer *writer, uint64_t value);

/* Write an unsigned integer in hexadecimal with 0x prefix. */
lc_result lc_writer_put_hex(lc_writer *writer, uint64_t value);

/* Write a newline character. */
lc_result lc_writer_put_newline(lc_writer *writer);

/* ========================================================================
 * Buffered Reader
 *
 * When a read finds no byte to give, `error` says why:
 *   0             end of file: lc_reader_is_end is true.
 *   LC_ERR_AGAIN  the fd is non-blocking and has no data yet. The stream
 *                 has not ended: read again once the fd is readable.
 *   any other     a read failed. That ends the stream, so the error is
 *                 sticky, and lc_reader_is_end is true.
 * ======================================================================== */

typedef struct {
    int32_t  fd;
    uint8_t *buffer;
    size_t   capacity;
    size_t   filled;       /* how many bytes currently in buffer */
    size_t   position;     /* current read position in buffer */
    bool     end_of_file;  /* the stream ended, at EOF or on an error */
    int32_t  error;        /* last read error (errno), 0 = none */
} lc_reader;

/* Create a buffered reader for the given file descriptor.
 * Allocates an internal buffer of `buffer_size` bytes, or of 4096 for a size
 * of 0. If the allocation fails, the stream ends at once, with that error. */
lc_reader lc_reader_create(int32_t fd, size_t buffer_size);

/* Destroy a reader, freeing the buffer. */
void lc_reader_destroy(lc_reader *reader);

/* Read a single byte. Returns -1 when there is none (see `error`). */
int32_t lc_reader_read_byte(lc_reader *reader);

/* Read up to `count` bytes into `buf`. Returns the number of bytes actually
 * read: fewer than `count` when there were no more (see `error`). */
size_t lc_reader_read_bytes(lc_reader *reader, void *buf, size_t count);

/* Read a line (up to '\n' or EOF) into `buf`. Stores at most `buf_size - 1`
 * bytes plus a null terminator, and skips the rest of a longer line. The
 * newline is NOT included.
 * Returns the line length, or -1 if no byte was left (see `error`). A line
 * that LC_ERR_AGAIN cut short returns what came, and the next call the
 * rest. When LC_ERR_AGAIN cuts short the skip of a longer line, the next
 * call returns what is left of it as a line of its own. */
int64_t lc_reader_read_line(lc_reader *reader, char *buf, size_t buf_size);

/* Check if the reader has reached the end of the stream: EOF, or a read
 * error when `error` is not 0. */
bool lc_reader_is_end(const lc_reader *reader);

/* ========================================================================
 * File Utilities
 * ======================================================================== */

/* Read an entire file into a heap-allocated buffer, up to EOF: the size the
 * file reports is not trusted, so /proc and /sys files, and files that grow
 * or shrink meanwhile, read whole.
 * Caller must lc_heap_free(*out_data) when done.
 * value = bytes read on success. */
[[nodiscard]] lc_result lc_file_read_all(const char *path, uint8_t **out_data, size_t *out_size);

/* Write a buffer to a file (creates or truncates).
 * value = bytes written on success. */
[[nodiscard]] lc_result lc_file_write_all(const char *path, const void *data, size_t size);

/* Get the size of a file in bytes, from statx, without opening it: a FIFO
 * does not block it, and it needs no read permission. For a device node it
 * is st_size, usually 0, not the capacity of the device.
 * value = size on success. */
[[nodiscard]] lc_result lc_file_get_size(const char *path);

/* ========================================================================
 * Safe File Writes
 *
 * lc_file_write_all_flags writes a whole file as lc_file_write_all does,
 * with a mode the caller gives and these flags, which are lightc's own and
 * never reach the kernel:
 *
 *   LC_FILE_WRITE_NOFOLLOW  a symlink at the end of path gives LC_ERR_LOOP,
 *                           and nothing is written. Without it a plain
 *                           write follows the symlink and writes the file it
 *                           points to, and an atomic one replaces the
 *                           symlink itself, as a rename does: it never
 *                           writes through one. Symlinks on the way to the
 *                           last component are followed either way.
 *   LC_FILE_WRITE_EXISTING  the file must be there already: it is opened
 *                           without O_CREAT, so a missing path, such as the
 *                           file of a cgroup controller that is not enabled,
 *                           gives LC_ERR_NOENT and makes no plain file in its
 *                           place. It is for the files of /proc, /sys and
 *                           cgroups, whose write sets a value of the
 *                           kernel's. mode is not used, but is checked.
 *   LC_FILE_WRITE_ATOMIC    replace the file in one step, so a process that
 *                           opens path finds the old file or the new one,
 *                           whole, never part of either, and never finds
 *                           path missing.
 *   LC_FILE_WRITE_NO_SYNC   with LC_FILE_WRITE_ATOMIC, make neither fsync:
 *                           readers still find the old file or the new, but
 *                           after a power cut path can hold either, or an
 *                           empty file. For what no reboot outlives, such as
 *                           the records of what runs. A plain write makes
 *                           no fsync with it or without it.
 *   LC_FILE_WRITE_IN_ROOT   look path up in a root, as lc_openat_in does
 *                           (see Opening in a Root below): with
 *                           lc_file_write_all_at, the directory dirfd is
 *                           open on, and with lc_file_write_all_flags the
 *                           current one. "/", ".." and symlinks, the one at
 *                           the end of path too, then never lead out of it.
 *                           A plain write opens the file so; an atomic one
 *                           opens the directory that holds path so, and its
 *                           steps then name single entries of it, which
 *                           follow no symlink. Without openat2 it fails as
 *                           lc_openat_in does, with LC_ERR_NOSYS or
 *                           LC_ERR_PERM, and writes nothing: it never falls
 *                           back to a lookup that could leave the root.
 *
 * mode is the permission bits of a file the call makes, from 0 to 07777,
 * and the umask takes bits out of it, as open(2) does: 0600 makes a file of
 * 0600 under any umask that leaves the owner's bits, as 022 and 077 do. A
 * plain write to a file that is there keeps that file's mode, as open(2)
 * does; an atomic one makes a new file, whose mode is mode less the umask,
 * whose owner is the caller, and which has no link but path: a hard link
 * to the old file keeps the old content.
 *
 * An atomic write works in the directory that holds path, which must let
 * the caller write it and search it, and read it unless the call has
 * LC_FILE_WRITE_NO_SYNC: only step 5's fsync needs the directory open to
 * read, so with that flag it opens the directory O_PATH, which needs no
 * read permission. It opens that directory and:
 *   1. with LC_FILE_WRITE_NOFOLLOW, looks at path's last component without
 *      following it, and stops with LC_ERR_LOOP at a symlink, or
 *      LC_ERR_ISDIR at a directory. A symlink made there after that look
 *      is replaced, as without the flag: nothing is written through it.
 *   2. makes the temporary file ".NAME.tmp.TID.N" there with O_CREAT and
 *      O_EXCL, where NAME is the last component, cut to its first 200
 *      bytes, TID the calling thread's id in decimal, and N a number from 0,
 *      the next while the name is taken. No two live threads of a pid
 *      namespace have one id, and O_EXCL never opens a file that is there,
 *      so two writers at once, threads or processes, never share one: a
 *      name left by a writer that died, or taken by one in another pid
 *      namespace, makes the next N be tried, up to 63: 64 names.
 *   3. writes the data to it, fsyncs it and closes it;
 *   4. renames it over path with renameat2; and
 *   5. fsyncs the directory, so that the new content and its name are both
 *      on the disk when the call returns.
 * When step 1, 2, 3 or 4 fails, the call removes the temporary file, so
 * path and the directory are as they were. Step 5 comes after the rename:
 * its error means the new file is in place and readers see it, but it may
 * not outlast a power cut. A temporary file stays only when the process
 * dies between its creation and its rename, or when its removal fails
 * too; a program that owns the directory can remove the ".NAME.tmp." names
 * it finds there when it starts.
 *
 * Either write uses no memory of lightc's, only the caller's stack, some
 * 4.5 KiB of it for an atomic one, so a signal handler, and the child of a
 * raw clone, can call it.
 *
 * value = size on success. The errors:
 *   LC_ERR_INVAL  a flag lightc does not know, LC_FILE_WRITE_EXISTING with
 *                 LC_FILE_WRITE_ATOMIC, or a mode outside 07777, before any
 *                 system call. The pair is refused as no file can be both:
 *                 a new file cannot take the place of one of the kernel's,
 *                 and for any other a check that path is there could not
 *                 be one step with the rename.
 *   with LC_FILE_WRITE_IN_ROOT: LC_ERR_NOSYS or LC_ERR_PERM where openat2
 *                 is not there, and lc_openat_in's errors, such as
 *                 LC_ERR_LOOP for a magic link, before anything is made.
 *   a plain write's: the errno of the open, such as LC_ERR_NOENT,
 *                 LC_ERR_LOOP, LC_ERR_ISDIR or LC_ERR_ACCES, or of the
 *                 write, such as LC_ERR_NOSPC, LC_ERR_FBIG or LC_ERR_IO; a
 *                 write that takes no byte gives LC_ERR_IO. A write that
 *                 fails partway leaves the file with part of the data, as
 *                 lc_file_write_all does.
 *   an atomic write's: LC_ERR_NOENT for an empty path; LC_ERR_ISDIR for a
 *                 path that ends in a slash, or in "." or "..", which name
 *                 a directory; LC_ERR_NAMETOOLONG for a directory part of
 *                 4096 bytes or more; and then the errno of the step that
 *                 failed: the directory's open (LC_ERR_NOENT, LC_ERR_NOTDIR,
 *                 LC_ERR_ACCES), step 1's, step 2's (LC_ERR_ACCES,
 *                 LC_ERR_NOSPC, LC_ERR_ROFS, or LC_ERR_EXIST when all 64
 *                 names are taken), step 3's write, fsync or close (as a
 *                 plain write's, or LC_ERR_IO), step 4's rename (LC_ERR_ISDIR
 *                 where path is a directory, LC_ERR_BUSY where it is a mount
 *                 point) or step 5's fsync (LC_ERR_IO).
 * ======================================================================== */

#define LC_FILE_WRITE_NOFOLLOW  0x1
#define LC_FILE_WRITE_EXISTING  0x2
#define LC_FILE_WRITE_ATOMIC    0x4
#define LC_FILE_WRITE_NO_SYNC   0x8
#define LC_FILE_WRITE_IN_ROOT   0x10

/* Write a buffer to a file, as lc_file_write_all does, with a mode and the
 * LC_FILE_WRITE_* flags: refusing a symlink, only to a file that is there,
 * or replacing the file in one step. lc_file_write_all(path, data, size)
 * is lc_file_write_all_flags(path, data, size, 0644, 0), and this call is
 * lc_file_write_all_at(AT_FDCWD, path, ...). The section above says the
 * rest. value = size on success. */
[[nodiscard]] lc_result lc_file_write_all_flags(const char *path, const void *data, size_t size,
                                                int32_t mode, int32_t flags);

/*
 * Write a buffer to the file at path, relative to the directory dirfd is
 * open on, as lc_file_write_all_flags does with the same mode and flags:
 * an absolute path is looked up as is, and AT_FDCWD is the current
 * directory. dirfd may be an O_PATH fd. With LC_FILE_WRITE_IN_ROOT, dirfd
 * is a root that path never leads out of, as lc_openat_in has it: so
 * lc_file_write_all_at(root, "etc/hosts", data, size, 0644,
 * LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_IN_ROOT) replaces a container's
 * etc/hosts, whatever symlinks its etc holds. value = size on success.
 */
[[nodiscard]] lc_result lc_file_write_all_at(int32_t dirfd, const char *path, const void *data, size_t size,
                                             int32_t mode, int32_t flags);

/*
 * Fsync the directory that holds path, so that a change of its entries,
 * such as a file made, renamed or removed there, outlasts a power cut.
 * The directory is path's as POSIX dirname gives it, slashes at the end
 * dropped first: "a/b/c" syncs "a/b", a path with no slash, such as "c",
 * syncs ".", the current directory, one that ends in a slash, such as
 * "a/b/", syncs the directory that holds what it names, "a", and "/"
 * syncs "/", which holds itself. path itself need not exist.
 * value = 0. The errors: LC_ERR_NOENT for an empty path or a missing
 * directory, LC_ERR_NOTDIR where it is no directory, LC_ERR_ACCES where
 * the caller cannot read it, LC_ERR_NAMETOOLONG for a directory part of
 * 4096 bytes or more, and fsync's: LC_ERR_IO, or LC_ERR_INVAL on a
 * filesystem with no fsync, as /proc.
 */
[[nodiscard]] lc_result lc_file_sync_parent(const char *path);

/* ========================================================================
 * Opening in a Root
 *
 * lc_openat_in opens path as a process whose root directory is the one
 * root_fd is open on would find it, a container's root filesystem for
 * one. It calls openat2 with RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS:
 *   - "/" at the start of path, or of a symlink's target, is root_fd's
 *     directory, and a ".." there stays there, so neither leads out of it:
 *     "../../etc/passwd", "/etc/passwd" and a symlink to "/etc/passwd" all
 *     name root_fd's etc/passwd;
 *   - a symlink is followed, inside the root, the last component's too,
 *     unless flags has O_NOFOLLOW, which then gives LC_ERR_LOOP;
 *   - a magic link, such as /proc/self/exe or /proc/self/fd/N where the
 *     root holds a /proc, gives LC_ERR_LOOP, as it leads to its file
 *     whatever its path, outside the root too;
 *   - a mount point in the root is crossed, as the lookup of a process
 *     rooted there crosses it: a bind mount of a directory from outside
 *     leads there. lc_kernel_openat2 with RESOLVE_NO_XDEV refuses that.
 * root_fd may be AT_FDCWD, for the current directory, or an O_PATH fd.
 *
 * It fails closed. openat2 is from Linux 5.6, and a seccomp filter can
 * take it away, with ENOSYS or EPERM, as some container profiles do: the
 * call then fails with that error, LC_ERR_NOSYS or LC_ERR_PERM, and opens
 * nothing. It never falls back to openat, which would follow a symlink out
 * of the root. lc_probe_kernel(LC_KFEAT_OPENAT2) tells beforehand.
 *
 * openat2 gives EAGAIN where the lookup meets a ".." while a rename or a
 * mount is made anywhere on the machine, as the kernel cannot then tell
 * that the ".." stayed in the root. lc_openat_in tries again, up to 32
 * times in all, and then fails with LC_ERR_AGAIN, which the caller can
 * try again later: only a machine that renames without pause, or one who
 * renames to stop the call, gets that far. A path with no ".." in it, nor
 * in a symlink it meets, never gets EAGAIN. It passes openat2 the 24
 * bytes of lc_open_how, which every openat2 takes, so it never gets E2BIG.
 * It returns EINTR, as from the open of a FIFO that a signal interrupts,
 * as openat does.
 *
 * It uses no memory of lightc's, only some 50 bytes of the caller's stack,
 * so a signal handler, and the child of a raw clone, can call it.
 * ======================================================================== */

/*
 * Open path in the root that root_fd is open on, so that neither "..",
 * nor "/", nor a symlink, leads out of it, with openat2. flags are the
 * open flags, O_* as openat takes them, and the call adds O_CLOEXEC, as
 * every fd lightc's modules open is close-on-exec: lc_kernel_fcntl's
 * F_SETFD clears it. A flag openat2 does not know gives LC_ERR_INVAL.
 * mode is the permission bits of a file that O_CREAT or O_TMPFILE makes,
 * less the umask, and must be 0 without them, or LC_ERR_INVAL, as openat2
 * has it. value = the fd. The errors are openat2's, such as LC_ERR_NOENT,
 * LC_ERR_NOTDIR, LC_ERR_ACCES, LC_ERR_EXIST with O_CREAT | O_EXCL, and
 * LC_ERR_LOOP for a magic link, for a symlink at the end with O_NOFOLLOW,
 * or for too many symlinks; LC_ERR_XDEV where the file it found was moved
 * out of the root while it looked, which the kernel checks last; and
 * LC_ERR_NOSYS or LC_ERR_PERM without openat2, and LC_ERR_AGAIN after 32
 * tries. The section above says the rest.
 */
[[nodiscard]] lc_result lc_openat_in(int32_t root_fd, const char *path, int32_t flags, int32_t mode);

/* ========================================================================
 * Directory Listing
 * ======================================================================== */

/* Linux directory entry types */
#define LC_DT_UNKNOWN  0
#define LC_DT_DIR      4
#define LC_DT_REG      8
#define LC_DT_LNK      10

/* The other types of file, which lc_file_info's type gives too. Each LC_DT_*
 * is a mode's S_IFMT bits shifted right by 12, as getdents64's d_type is. */
#define LC_DT_FIFO     1
#define LC_DT_CHR      2
#define LC_DT_BLK      6
#define LC_DT_SOCK     12

/* A directory being listed. error is 0, or the errno of the read that
 * ended the listing early, as lc_reader's and lc_writer's error is: when
 * lc_directory_next returns false with error 0, every entry was listed.
 * The buffer, which getdents64 fills, is aligned to 8, as the records in it
 * are. */
typedef struct {
    int32_t fd;
    int32_t error;
    _Alignas(8) uint8_t buffer[4096];
    size_t  filled;
    size_t  position;
    bool    done;
} lc_directory;

typedef struct {
    const char *name;
    uint8_t     type;   /* LC_DT_REG, LC_DT_DIR, etc. */
} lc_directory_entry;

/* Open a directory for listing. When it fails, as for a path that is not a
 * directory, *dir has no fd (-1) and is done, so lc_directory_next returns
 * false and lc_directory_close closes nothing; dir->error is the errno. */
[[nodiscard]] lc_result lc_directory_open(lc_directory *dir, const char *path);

/* Get the next entry. Returns true if an entry was read, false when done:
 * at the end, with dir->error 0, or when a read failed, with its errno in
 * dir->error, such as EBADF for a fd closed underneath.
 * NOTE: entry->name points into the directory's internal buffer and is only
 * valid until the next lc_directory_next or lc_directory_close call — copy it
 * if you need to keep it. */
bool lc_directory_next(lc_directory *dir, lc_directory_entry *entry);

/* Close the directory. Its buffer is emptied, so lc_directory_next returns
 * false afterwards; a second close closes nothing. */
void lc_directory_close(lc_directory *dir);

/* ========================================================================
 * Directory Walk
 *
 * lc_directory_walk goes through a tree, the directory at path relative to
 * dirfd and everything below it, and calls visit for each entry. It looks
 * no path up twice: it opens each directory relative to the fd of the one
 * that holds it, by the single name getdents64 gave, with openat and
 * O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, and lists it through
 * that fd. So it never follows a symlink, the start's neither, which gives
 * LC_ERR_NOTDIR: a symlink is visited as one, LC_DT_LNK, whatever it
 * points at, and so is a symlink that takes a directory's place between
 * the listing and the open, which O_NOFOLLOW refuses; a statx of the name
 * with AT_SYMLINK_NOFOLLOW then gives what is there. It never goes up by
 * "..": it leaves a directory by closing its fd and going on with the
 * parent's, so a directory that is renamed while the walk is in it is
 * walked where it is.
 *
 * The visits, by entry->visit:
 *   LC_WALK_PRE    a directory, before its entries, with entry->fd open on
 *                  it. The first visit is the start's, at depth 0.
 *   LC_WALK_POST   the same directory after its entries, fd still open.
 *                  The start's is the last visit. The order is depth
 *                  first, so a removal of a tree removes each directory at
 *                  its LC_WALK_POST, after what it held.
 *   LC_WALK_LEAF   an entry the walk does not enter: what is no directory,
 *                  a symlink to one too, and, with LC_WALK_SAME_MOUNT, a
 *                  directory on another mount. fd is -1: the walk opens no
 *                  such file, so a FIFO or a device sees no open.
 *   LC_WALK_ERROR  a step failed, and entry->error is its errno: the
 *                  errors below say which and what entry names then.
 * A directory's entries come in getdents64's order, which is no order of
 * names, and "." and ".." are never visited.
 *
 * What visit returns:
 *   0             go on, after any visit but LC_WALK_ERROR, which it ends
 *                 with entry->error: a visit that does not look at errors
 *                 stops at the first.
 *   LC_WALK_SKIP  after LC_WALK_PRE, do not enter the directory: none of
 *                 its entries is visited, nor its LC_WALK_POST. After
 *                 LC_WALK_ERROR, pass over what failed and go on. After
 *                 any other, go on.
 *   LC_WALK_STOP  end the walk now, with error 0.
 *   above 0       end the walk now, with that error: an LC_ERR_* or a
 *                 code of the caller's own.
 * Any other value ends it with LC_ERR_INVAL. A walk that ends early makes
 * no LC_WALK_POST for the directories it was in, and closes their fds.
 *
 * The entry:
 *   parent_fd  the directory that holds it, open: with name, it is what
 *              the *at calls take, such as unlinkat, lc_file_stat_at with
 *              AT_SYMLINK_NOFOLLOW, or openat with O_NOFOLLOW. For the
 *              start it is dirfd.
 *   name       its name there, one component; for the start, path.
 *   fd         the directory itself, at LC_WALK_PRE and LC_WALK_POST, and
 *              at an LC_WALK_ERROR of its listing: for fstat, fgetxattr or
 *              fsync. -1 otherwise.
 *   type       its LC_DT_*, as getdents64 gave it at the listing. Where
 *              that is LC_DT_UNKNOWN, as some filesystems give for every
 *              entry, the walk asks statx, with AT_SYMLINK_NOFOLLOW and
 *              AT_NO_AUTOMOUNT: one system call more per entry. Only an
 *              LC_WALK_ERROR of that statx, or of the start's open, has
 *              LC_DT_UNKNOWN.
 *   depth      0 for the start, 1 for its entries, 2 for theirs.
 *   error      the errno of an LC_WALK_ERROR, 0 for the other visits.
 * The fds are the walk's: visit may use them, and must not close them.
 * The entry, name and the walk's fds are valid only during the visit, and
 * lc_directory_walk_path gives the entry's path from the start then.
 *
 * The errors, each an LC_WALK_ERROR of the entry it names first:
 *   - the start's open, at depth 0 with fd -1, as LC_ERR_NOTDIR for a
 *     start that is a symlink or no directory;
 *   - a directory's open, with fd -1, as LC_ERR_ACCES for one the caller
 *     may not read, or LC_ERR_MFILE at the limit of fds;
 *   - getdents64's, which ends the listing of a directory: its
 *     LC_WALK_ERROR, with fd open, takes the place of its LC_WALK_POST,
 *     after the entries it listed;
 *   - LC_ERR_FULL for a directory below LC_WALK_DEPTH_MAX, which is not
 *     opened, and LC_ERR_NOMEM where the walk gets no memory for a level;
 *   - the statx of an entry of type LC_DT_UNKNOWN, or LC_ERR_NODATA where
 *     statx gives no type either;
 *   - with LC_WALK_SAME_MOUNT, the statx of a directory, or of the start.
 * An entry that is gone by its open or statx (LC_ERR_NOENT) is passed
 * over with no visit, as a listing made a moment later would not have it.
 *
 * Mounts: the walk crosses mount points, as a lookup does, unless flags
 * has LC_WALK_SAME_MOUNT: a directory on another mount than the start is
 * then an LC_WALK_LEAF, of LC_DT_DIR, which the walk does not enter. A
 * directory is on another mount where statx of its fd says it is the root
 * of a mount (LC_STATX_ATTR_MOUNT_ROOT), or gives another mount id or
 * device than the start's, so a bind mount of a directory of the start's
 * own filesystem counts too. That costs a statx per directory.
 *
 * Bounds: each level the walk is in holds an fd and a buffer of 4 KiB,
 * from lightc's heap, made as the walk first gets that deep and kept to
 * the end of the call. It enters directories down to depth
 * LC_WALK_DEPTH_MAX, so it holds at most LC_WALK_DEPTH_MAX + 1 fds and
 * about 1 MiB; a directory deeper than that is an LC_WALK_ERROR of
 * LC_ERR_FULL, which visit can skip to go on with the rest, or walk with
 * a walk of its own. It goes in a loop, with no recursion, on some 2.5 KiB
 * of the caller's stack whatever the depth. It uses the heap, so neither
 * a signal handler nor the child of a raw clone may call it.
 *
 * Races: a listing is of its moment, as getdents64's is. An entry made
 * after it may not be visited, and type is what the listing saw, so an
 * entry can be another file by the time visit looks: an *at call with
 * O_NOFOLLOW or AT_SYMLINK_NOFOLLOW checks what is there.
 * ======================================================================== */

/* What a visit is of: lc_directory_walk_entry's visit. */
#define LC_WALK_PRE    1
#define LC_WALK_POST   2
#define LC_WALK_LEAF   3
#define LC_WALK_ERROR  4

/* What visit returns, besides 0 and an error above 0. */
#define LC_WALK_SKIP   (-1)
#define LC_WALK_STOP   (-2)

/* lc_directory_walk's flag: enter no directory on another mount. */
#define LC_WALK_SAME_MOUNT  0x1

/* The deepest that lc_directory_walk enters: the start is at depth 0. */
#define LC_WALK_DEPTH_MAX   256

/* The state of a walk, which only lc_directory_walk_path reads. */
struct lc_directory_walker;

/* An entry that lc_directory_walk visits. The section above says what
 * each field holds. */
typedef struct {
    int32_t     visit;      /* LC_WALK_PRE, LC_WALK_POST, LC_WALK_LEAF or LC_WALK_ERROR */
    int32_t     error;      /* LC_WALK_ERROR's errno, else 0 */
    int32_t     parent_fd;  /* the directory that holds it, open */
    int32_t     fd;         /* a directory's own fd, open, or -1 */
    const char *name;       /* its name in parent_fd */
    uint8_t     type;       /* LC_DT_* */
    uint32_t    depth;      /* 0 for the start */
    const struct lc_directory_walker *walker;   /* the walk's, for lc_directory_walk_path */
} lc_directory_walk_entry;

/* What lc_directory_walk calls for each entry, with the arg it was given:
 * 0 to go on, or LC_WALK_SKIP, LC_WALK_STOP or an error above 0. */
typedef int32_t (*lc_directory_walk_fn)(const lc_directory_walk_entry *entry, void *arg);

/*
 * Walk the tree at path, relative to dirfd, calling visit(entry, arg) for
 * the directory and each entry below it, depth first, and never following
 * a symlink. dirfd is AT_FDCWD for the current directory, and may be an
 * O_PATH fd; path "." walks dirfd's own directory. flags is 0 or
 * LC_WALK_SAME_MOUNT. value = the number of LC_WALK_PRE and LC_WALK_LEAF
 * visits made, on an error too. error is 0 when the walk went through, or
 * ended with LC_WALK_STOP, or the error that ended it: that of an
 * LC_WALK_ERROR whose visit returned 0, or what visit returned.
 * LC_ERR_INVAL for a flag lightc does not know or a NULL visit or path,
 * before any system call. The section above says the rest.
 */
[[nodiscard]] lc_result lc_directory_walk(int32_t dirfd, const char *path, int32_t flags,
                                          lc_directory_walk_fn visit, void *arg);

/*
 * Write the path of entry from the walk's start into buf, of size bytes,
 * with a NUL: "." for the start, the name for an entry of it, and the
 * names of the directories between before it, each with a "/" after it,
 * as "a/b/name", deeper. value = its length. LC_ERR_NAMETOOLONG when it
 * does not fit, with buf then "" where size is not 0. Only during the
 * visit of entry, whose walk the names belong to.
 */
[[nodiscard]] lc_result lc_directory_walk_path(const lc_directory_walk_entry *entry, char *buf, size_t size);

/* ========================================================================
 * File Status
 *
 * lc_file_stat, lc_file_stat_at and lc_file_stat_fd fill an lc_file_info
 * from statx, which opens nothing: a FIFO does not block them, a file needs
 * no read permission, and a device sees no open. They ask statx for the
 * fields of LC_STATX_BASIC_STATS and LC_STATX_MNT_ID.
 *
 * mask has the LC_STATX_* bit of each of those fields that the kernel
 * filled. A filesystem can leave one out, as one that keeps no access
 * times leaves out LC_STATX_ATIME, and that field then holds 0 or a
 * stand-in value. type is LC_DT_UNKNOWN when mask has no LC_STATX_TYPE.
 * The other fields have no bit, as the kernel always fills them:
 * rdev_major and rdev_minor are 0 but for a device node.
 *
 * lc_file_info ends in reserved space, 0 today, so that a later release
 * can add fields, such as the birth time or the subvolume, without
 * changing its size. Each field added there comes with a new LC_STATX_*
 * bit in mask: a caller tells that it was filled by that bit, never by a
 * value that is not 0.
 * ======================================================================== */

/* The bits of lc_file_info's mask, statx's STATX_*: each names the field
 * that the kernel filled. */
#define LC_STATX_TYPE         0x00000001U   /* type */
#define LC_STATX_MODE         0x00000002U   /* mode */
#define LC_STATX_NLINK        0x00000004U   /* links */
#define LC_STATX_UID          0x00000008U   /* uid */
#define LC_STATX_GID          0x00000010U   /* gid */
#define LC_STATX_ATIME        0x00000020U   /* accessed */
#define LC_STATX_MTIME        0x00000040U   /* modified */
#define LC_STATX_CTIME        0x00000080U   /* changed */
#define LC_STATX_INO          0x00000100U   /* inode */
#define LC_STATX_SIZE         0x00000200U   /* size */
#define LC_STATX_BLOCKS       0x00000400U   /* blocks */
#define LC_STATX_BASIC_STATS  0x000007ffU   /* the eleven above */
#define LC_STATX_MNT_ID       0x00001000U   /* mount_id */

/* The bits of lc_file_info's attributes, statx's STATX_ATTR_*. A bit that
 * attributes_mask lacks is one the file's filesystem cannot report, so its
 * being clear in attributes says nothing. */
#define LC_STATX_ATTR_COMPRESSED  0x00000004   /* the filesystem compresses the file */
#define LC_STATX_ATTR_IMMUTABLE   0x00000010   /* the file cannot be changed */
#define LC_STATX_ATTR_APPEND      0x00000020   /* the file can only be appended to */
#define LC_STATX_ATTR_NODUMP      0x00000040   /* backups by dump leave the file out */
#define LC_STATX_ATTR_ENCRYPTED   0x00000800   /* reading the file needs a key */
#define LC_STATX_ATTR_AUTOMOUNT   0x00001000   /* reaching the directory mounts a filesystem */
#define LC_STATX_ATTR_MOUNT_ROOT  0x00002000   /* the root of a mount */
#define LC_STATX_ATTR_VERITY      0x00100000   /* fs-verity guards the file's contents */
#define LC_STATX_ATTR_DAX         0x00200000   /* its I/O bypasses the page cache (DAX) */

/* A time of a file: seconds since the Unix epoch, and the nanoseconds past
 * them, 0 to 999999999. */
typedef struct {
    int64_t seconds;
    int64_t nanoseconds;
} lc_file_time;

/* The status of a file, from statx. type and mode split the file's mode:
 * (uint32_t)type << 12 | mode puts it back together. */
typedef struct {
    uint32_t     mask;             /* the LC_STATX_* of the fields filled */
    uint8_t      type;             /* LC_DT_*, as an lc_directory_entry's */
    uint16_t     mode;             /* the permission bits, 07777 */
    uint32_t     links;            /* the number of hard links */
    uint32_t     uid;              /* the owner */
    uint32_t     gid;              /* the group */
    uint32_t     block_size;       /* the size of I/O the filesystem prefers */
    uint64_t     inode;
    uint64_t     size;             /* in bytes */
    uint64_t     blocks;           /* the 512-byte blocks allocated to it */
    uint64_t     attributes;       /* the LC_STATX_ATTR_* the file has */
    uint64_t     attributes_mask;  /* the LC_STATX_ATTR_* its filesystem reports */
    lc_file_time accessed;         /* the last read */
    lc_file_time modified;         /* the last change of the contents */
    lc_file_time changed;          /* the last change of the contents or the status */
    uint32_t     rdev_major;       /* the device that a device node is */
    uint32_t     rdev_minor;
    uint32_t     dev_major;        /* the device of the filesystem that holds the file */
    uint32_t     dev_minor;
    uint64_t     mount_id;         /* the mount that holds it: the first field of
                                    * its line in /proc/self/mountinfo */
    uint64_t     reserved[4];      /* 0: a later release may fill it, each new
                                    * field with a new LC_STATX_* bit in mask,
                                    * which tells whether it was filled */
} lc_file_info;

/* Get the status of the file at `path` into *info, following a symlink at
 * its end. value = 0 on success. On an error *info is all zero, so its
 * type is LC_DT_UNKNOWN. */
[[nodiscard]] lc_result lc_file_stat(const char *path, lc_file_info *info);

/* Get the status of the file at `path`, relative to the directory `dirfd`
 * (AT_FDCWD for the current one), into *info. flags go to statx unchanged:
 * AT_SYMLINK_NOFOLLOW gives the status of a symlink at the end of path
 * rather than of its target, and statx's other flags, AT_NO_AUTOMOUNT,
 * AT_EMPTY_PATH and the AT_STATX_* sync flags, do what statx(2) says. A
 * flag statx does not take fails with LC_ERR_INVAL, from the kernel.
 * value = 0 on success. On an error *info is all zero. */
[[nodiscard]] lc_result lc_file_stat_at(int32_t dirfd, const char *path, int32_t flags, lc_file_info *info);

/* Get the status of the file that `fd` is open on into *info, from statx
 * with AT_EMPTY_PATH. fd can be any, such as a pipe's, a socket's or one
 * opened O_PATH. value = 0 on success. On an error *info is all zero. */
[[nodiscard]] lc_result lc_file_stat_fd(int32_t fd, lc_file_info *info);

/* ========================================================================
 * File Helpers
 *
 * Questions about a path, a directory made with each one above it, and a
 * file removed for good. They keep no state of lightc's and allocate
 * nothing: each uses only the caller's stack, some 4.5 KiB of it for
 * lc_directory_is_empty, lc_directory_create_all and
 * lc_file_remove_durable, which hold a directory's buffer or a path, and
 * under 0.5 KiB for the other two, so a signal handler, and the child of a
 * raw clone, can call them.
 *
 * lc_file_exists, lc_file_is_directory and lc_directory_is_empty answer in
 * value, 1 for yes and 0 for no, with error 0. An error means that the
 * call could not tell, and value is then 0, so a caller that reads value
 * alone takes "could not tell" for "no": check error first. For the first
 * two, "no" is what the kernel's lookup of path proves:
 *   LC_ERR_NOENT   no file is at path, nor at the target of a symlink at
 *                  its end, so a dangling symlink is no file; or
 *   LC_ERR_NOTDIR  a file that is no directory stands where path needs
 *                  one, as "file/x" or "file/" has it, so nothing can be
 *                  there.
 * Any other failure of the lookup proves nothing, and is the call's error:
 * LC_ERR_ACCES for a directory of the path that the caller may not search,
 * LC_ERR_LOOP for too many symlinks, LC_ERR_NAMETOOLONG, LC_ERR_NOMEM or
 * LC_ERR_IO. They follow a symlink at the end of path, as stat(2) does, so
 * a symlink to a directory is a directory; lc_file_stat_at with
 * AT_SYMLINK_NOFOLLOW asks about the symlink itself. Each makes one statx,
 * with the caller's effective ids, as stat(2) does, where access(2) uses
 * the real ones: it opens nothing, so a FIFO does not block it, needs no
 * permission on the file itself, and mounts no automount point at the end
 * of path (AT_NO_AUTOMOUNT), as stat(2) mounts none.
 *
 * Each answer is that of the moment of the call: another process can make,
 * remove or replace the file right after it. A program that goes on to use
 * the file does what it means to and checks what that returns, as an open
 * with O_CREAT | O_EXCL fails when a file is there, rather than acting on
 * an answer it got before.
 * ======================================================================== */

/* Tell whether a file of any type is at path, following a symlink at its
 * end. value = 1 when one is, 0 when the lookup gives LC_ERR_NOENT or
 * LC_ERR_NOTDIR, with error 0; any other failure is the error, with value
 * 0. The section above says the rest. */
[[nodiscard]] lc_result lc_file_exists(const char *path);

/* Tell whether path names a directory, following a symlink at its end.
 * value = 1 when it does, 0 when no file is there (LC_ERR_NOENT or
 * LC_ERR_NOTDIR from the lookup) or the file is no directory, with error 0;
 * any other failure of the lookup is the error, with value 0, as is
 * LC_ERR_NODATA when the filesystem does not report the file's type, which
 * statx allows. The section above says the rest. */
[[nodiscard]] lc_result lc_file_is_directory(const char *path);

/*
 * Tell whether the directory at path holds no entry but "." and "..".
 * value = 1 when it is empty, 0 when it holds an entry, a dot-file such as
 * ".keep" too, with error 0.
 *
 * It opens path as lc_directory_open does, with O_DIRECTORY, following a
 * symlink at its end, and reads entries until the first that is not "."
 * or "..". So it needs read permission on the directory, as a listing
 * does, and a file of any other type, such as a FIFO or a device, gives
 * LC_ERR_NOTDIR without being opened. Each error means that it could not
 * tell, with value 0: the open's, such as LC_ERR_NOENT, LC_ERR_NOTDIR,
 * LC_ERR_ACCES or LC_ERR_MFILE, or that of the read, as lc_directory_next
 * gives it, such as LC_ERR_IO. The answer is that of the moment of the
 * read, as the section above says.
 */
[[nodiscard]] lc_result lc_directory_is_empty(const char *path);

/*
 * Make the directory at path, with each directory above it that is
 * missing, as mkdir -p does. value = the number of directories the call
 * made, on an error too: 0 when path is a directory already, which is no
 * error.
 *
 * Each directory it makes gets mode, from 0 to 07777, less the umask, as
 * mkdir(2) gives it, so 0755 makes 0755 under a umask of 022; a mode
 * outside 07777 gives LC_ERR_INVAL before any system call. A mode without
 * the owner's write and search bits, 0300, makes a directory that the call
 * cannot make the next one in, so it then fails with LC_ERR_ACCES, unless
 * the caller may write any directory, as root may.
 *
 * It makes one mkdirat of the whole path first, which is all it takes when
 * the directory is there or only the last component is missing. When a
 * directory above it is missing, it walks path from its first component to
 * its last, in a loop, with one mkdirat of each:
 *   - A component that is there, a directory or a symlink to one, is gone
 *     through: mkdirat's EEXIST is no error. So a component that another
 *     process or thread makes meanwhile is taken as made, and calls that
 *     make one path at once all succeed, each counting in value only the
 *     directories it made itself.
 *   - Where a file that is no directory stands in the path, as its last
 *     component or before it, the call fails with LC_ERR_NOTDIR and leaves
 *     the file as it is. As the last component, the kernel's error is
 *     EEXIST, which the call turns into LC_ERR_NOTDIR after a statx of path
 *     finds no directory there; before it, the next mkdirat gives ENOTDIR.
 *   - A symlink in the path is followed, as the last component too, so one
 *     to a directory counts as that directory. A dangling one gives
 *     LC_ERR_NOENT, as the call makes no symlink's target; so does a
 *     directory of the path that another process removes while the call
 *     goes through it.
 * Repeated slashes are one, and slashes at the end are dropped: "a//b/"
 * makes "a" and "a/b". "/", "." and ".." are directories already, so they
 * give value 0. An empty path gives LC_ERR_NOENT, as mkdir(2) does, and one
 * of 4096 bytes or more LC_ERR_NAMETOOLONG. The other errors are those of
 * mkdirat, such as LC_ERR_ACCES, LC_ERR_ROFS, LC_ERR_NOSPC, LC_ERR_DQUOT or
 * LC_ERR_NAMETOOLONG for a component of more than 255 bytes, and of the
 * statx. The directories it made before an error stay.
 */
[[nodiscard]] lc_result lc_directory_create_all(const char *path, int32_t mode);

/*
 * Remove the file at path, then fsync the directory that holds it with
 * lc_file_sync_parent, so that the removal outlasts a power cut.
 *
 * path is unlinked as unlink(2) does it: a symlink at its end is removed,
 * not the file it points to, and a directory is not removed, with
 * LC_ERR_ISDIR. When no file is at path there is nothing to remove, which
 * is no error: the directory is still synced, so that a call made again
 * after one whose sync failed finishes the work, as does one after another
 * process removed the file without an fsync. value = 1 when this call
 * removed the file, 0 when none was there, with error 0.
 *
 * When the unlink fails, as with LC_ERR_ACCES, LC_ERR_PERM, LC_ERR_ISDIR,
 * LC_ERR_NOTDIR, LC_ERR_BUSY or LC_ERR_ROFS, the file stays, nothing is
 * synced, and value is 0. When the unlink works and the sync fails, the
 * call returns the sync's error, as lc_file_sync_parent gives it, such as
 * LC_ERR_IO, or LC_ERR_ACCES for a directory the caller may not read, with
 * value 1: the file is gone, for every process from then on, but a power
 * cut can bring it back. Calling again retries the sync. A directory that
 * is not there gives LC_ERR_NOENT, from the sync, with value 0.
 */
[[nodiscard]] lc_result lc_file_remove_durable(const char *path);

/* ========================================================================
 * Mapped Files
 *
 * lc_file_map maps a whole file into memory, read-only, as a model loader
 * maps its weights: nothing is copied, a page is read from the file when it
 * is first touched, and the processes that map one file share its pages
 * through the page cache. It:
 *   1. opens path with openat and O_RDONLY | O_CLOEXEC | O_NONBLOCK |
 *      O_NOCTTY, following a symlink, the last component's too: O_NONBLOCK
 *      so that the open of a FIFO returns at once, and O_NOCTTY so that a
 *      terminal's does not become the caller's;
 *   2. takes the file's type and size from statx of that fd, not of path,
 *      so that both are the file's that it opened, whatever is renamed to
 *      path meanwhile;
 *   3. maps size bytes of it from offset 0 with mmap, PROT_READ and
 *      MAP_PRIVATE, and MAP_POPULATE with LC_FILE_MAP_POPULATE;
 *   4. closes the fd, which the map does not need; and
 *   5. with LC_FILE_MAP_WILLNEED, advises MADV_WILLNEED on the map.
 * Whichever step fails, the fd is closed before the call returns, and the
 * map is empty.
 *
 * The map: data points at the file's first byte, and size is its size as
 * statx gave it, so data[0] to data[size - 1] are the file. data is aligned
 * to the page size, so a byte at an offset in the file that is a multiple
 * of 64 is at an address that is too. The bytes after size, to the end of
 * its page, read as 0, and nothing is mapped past them. The map is
 * read-only: a store to it is killed by SIGSEGV. An empty map, data NULL
 * and size 0, is what a zero-length file gives, with no error and no mmap,
 * which fails for 0 bytes; and what a failed call and lc_file_unmap leave.
 *
 * Only a regular file maps. A directory gives LC_ERR_ISDIR, and a FIFO or
 * a character or block device LC_ERR_NODEV, mmap's errno for a file it
 * cannot map, with nothing read: each is opened before statx gives its
 * type, so a device's driver sees an open and a close. A socket gives
 * LC_ERR_NXIO, from the open. The size is statx's, so a file whose size is
 * not its contents does not map whole: one of /proc, of size 0, gives an
 * empty map, and a sysfs attribute LC_ERR_NODEV, from mmap. Read those
 * with lc_file_read_all.
 *
 * The size of a file is at most 2^63 - 1, which a size_t holds on x86_64
 * and aarch64, so none is above SIZE_MAX. A file larger than the address
 * space the process has left, as a sparse file can be, gives LC_ERR_NOMEM,
 * from mmap. A sparse file below that maps whole, its holes reading as 0,
 * and costs address space, not memory: a page takes memory once it is
 * read, as in any map.
 *
 * The file under a live map: the map holds the file it opened, not path.
 *   - A file renamed over path, the way to update one, or path removed,
 *     leaves the map with the old file whole: the next lc_file_map of path
 *     maps the new one.
 *   - A write into the file in place shows in the map, on a local
 *     filesystem, as both are the page cache's pages of the file.
 *   - A file truncated under the map reads as 0 from its new end to the end
 *     of that page, and a read of a page wholly past the new end is killed
 *     by SIGBUS.
 * So a program that maps a file that others may change has them replace it
 * by rename, never rewrite or truncate it in place.
 *
 * The flags:
 *   LC_FILE_MAP_WILLNEED  advise MADV_WILLNEED, so that the kernel starts
 *                         reading the file in, in the background: the call
 *                         does not wait. It is a hint, and a small one:
 *                         Linux, 6.12 among others, reads ahead no further
 *                         than the device's readahead window from the start
 *                         of the map, read_ahead_kb, often 128 KiB, so of a
 *                         larger file only its start. LC_FILE_MAP_POPULATE
 *                         reads it all. The advice's own error, as EPERM
 *                         from a seccomp filter, is not the call's: the map
 *                         is whole either way.
 *   LC_FILE_MAP_POPULATE  map with MAP_POPULATE: mmap reads the whole file
 *                         in and maps each page before it returns, so that
 *                         no later read waits for the disk. It takes as
 *                         long as reading the file, and memory for all of
 *                         it, the holes of a sparse file too. A page it
 *                         cannot read in, as when memory is short, is read
 *                         when first touched, as without the flag: mmap
 *                         does not fail for it.
 * Any other bit gives LC_ERR_INVAL, before any system call.
 *
 * lc_file_map and lc_file_unmap use no memory of lightc's, only under 1 KiB
 * of the caller's stack, so a signal handler, and the child of a raw clone,
 * can call them. A map is the process's: any thread may read it,
 * and a child of fork has it too, at the same address.
 * ======================================================================== */

/* A file that lc_file_map mapped: data[0] to data[size - 1] are its bytes,
 * read-only. Empty, data NULL and size 0, for a zero-length file, after a
 * failed lc_file_map, and after lc_file_unmap. */
typedef struct {
    const uint8_t *data;   /* the file's first byte, aligned to the page size; NULL when empty */
    size_t         size;   /* its size in bytes, as statx gave it */
} lc_file_mapping;

/* lc_file_map's flags: the section above says what each does. */
#define LC_FILE_MAP_WILLNEED  0x1   /* advise MADV_WILLNEED: start reading it in */
#define LC_FILE_MAP_POPULATE  0x2   /* MAP_POPULATE: read it all in before returning */

/*
 * Map the whole of the regular file at path into memory, read-only and
 * private, into *map, and close it. flags is 0, or LC_FILE_MAP_WILLNEED
 * and LC_FILE_MAP_POPULATE. value = the size, 0 for the empty map of a
 * zero-length file. The errors: LC_ERR_INVAL for a NULL path or map, or a
 * flag lightc does not know, before any system call; the open's, such as
 * LC_ERR_NOENT, LC_ERR_ACCES, LC_ERR_LOOP or LC_ERR_NXIO for a socket;
 * statx's; LC_ERR_ISDIR for a directory, LC_ERR_NODEV for another file
 * that is not regular, and LC_ERR_NODATA where statx gives no type or no
 * size; and mmap's: LC_ERR_NODEV for a filesystem that cannot map the file,
 * and LC_ERR_NOMEM for a file larger than the address space left. On an
 * error *map is empty and no fd is left open. The section above says the
 * rest.
 */
[[nodiscard]] lc_result lc_file_map(const char *path, int32_t flags, lc_file_mapping *map);

/* Unmap a map that lc_file_map made, and leave it empty. An empty map is
 * left as it is, with no system call, so a second unmap is safe. */
void lc_file_unmap(lc_file_mapping *map);

#endif /* LIGHTC_IO_H */
