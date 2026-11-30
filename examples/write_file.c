/*
 * write_file: replace a file in one step, as a program replaces its
 * settings or its state, so that no reader finds it half written and a
 * power cut does not lose it.
 *
 * lc_file_write_all_flags with LC_FILE_WRITE_ATOMIC writes the data to a
 * temporary file beside the file, fsyncs it, renames it over the file and
 * fsyncs the directory that holds them: a reader finds the old file or the
 * new one, whole, never part of either and never no file, and once the
 * call returns the new one outlasts a power cut. A step before the rename
 * that fails removes the temporary file again.
 *
 * A change to a directory's entries that the program makes itself, as a
 * directory it makes, outlasts a power cut once lc_file_sync_parent has
 * synced the directory that holds it; lc_file_remove_durable does the same
 * for a file it removes.
 *
 * The example works in write_file.d, beside the program: in build/ under
 * ninja smoke.
 */
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/path.h>
#include <lightc/string.h>
#include <lightc/syscall.h>

#include "checks.h"

#define FIRST  "port 8080\n"
#define SECOND "port 8443\nworkers 4\n"

/* Print a check's name and its result, with the name of the errno that
 * failed it, if one did. Returns whether it passed. */
static bool check(const char *name, bool passed, int32_t error) {
    checks_say(name);
    if (!passed && error != 0) {
        checks_say(" (");
        checks_say(lc_error_name(error));
        checks_say(")");
    }
    say_pass_fail(passed);
    return passed;
}

/* Whether the file at path holds the length bytes at text, and no more. */
static bool holds(const char *path, const char *text, size_t length) {
    uint8_t *data = NULL;
    size_t size = 0;
    if (lc_is_err(lc_file_read_all(path, &data, &size))) return false;
    bool same = lc_string_equal((const char *)data, size, text, length);
    lc_heap_free(data);
    return same;
}

/* Remove from dir the temporary files that a write of settings left when
 * its process died before the rename: ".settings.tmp.TID.N". A program
 * that owns the directory does this when it starts, before it writes. */
static void remove_leftovers(const char *dir) {
    lc_directory listing;
    if (lc_is_err(lc_directory_open(&listing, dir))) return;
    lc_directory_entry entry;
    while (lc_directory_next(&listing, &entry))
        if (lc_string_starts_with(entry.name, lc_string_length(entry.name), ".settings.tmp.", 14))
            (void)lc_kernel_unlinkat(listing.fd, entry.name, 0);
    lc_directory_close(&listing);
}

/* Whether the directory dir holds the entry name and no other: no
 * temporary file of a write, ".NAME.tmp.TID.N", is left beside it. */
static bool holds_only(const char *dir, const char *name) {
    lc_directory listing;
    if (lc_is_err(lc_directory_open(&listing, dir))) return false;
    size_t found = 0, others = 0;
    lc_directory_entry entry;
    while (lc_directory_next(&listing, &entry)) {
        size_t length = lc_string_length(entry.name);
        if (lc_string_equal(entry.name, length, ".", 1) || lc_string_equal(entry.name, length, "..", 2))
            continue;
        if (lc_string_equal(entry.name, length, name, lc_string_length(name))) found++;
        else others++;
    }
    bool listed = listing.error == 0;   /* the listing ended at the end, not at an error */
    lc_directory_close(&listing);
    return listed && found == 1 && others == 0;
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    char dir[512], path[512];

    /* The directory, made with each one above it that is missing. One that
     * this call made is synced into the directory that holds it, so that it
     * outlasts a power cut, as the file in it will. */
    lc_result r = lc_path_parent(dir, sizeof dir, argc > 0 ? argv[0] : "write_file");
    if (lc_is_ok(r)) r = lc_path_join(dir, sizeof dir, dir, "write_file.d");
    if (lc_is_ok(r)) r = lc_path_join(path, sizeof path, dir, "settings");
    if (lc_is_ok(r)) r = lc_directory_create_all(dir, 0755);
    if (lc_is_ok(r) && r.value > 0) r = lc_file_sync_parent(dir);
    if (!check("make_the_directory", lc_is_ok(r), r.error)) return checks_summary();
    remove_leftovers(dir);

    /* The file, then a new version of it in its place. Each call makes the
     * file anew, with mode 0644 less the umask. */
    r = lc_file_write_all_flags(path, FIRST, sizeof FIRST - 1, 0644, LC_FILE_WRITE_ATOMIC);
    check("atomic_write", lc_is_ok(r) && r.value == sizeof FIRST - 1 && holds(path, FIRST, sizeof FIRST - 1),
          r.error);
    r = lc_file_write_all_flags(path, SECOND, sizeof SECOND - 1, 0644, LC_FILE_WRITE_ATOMIC);
    check("atomic_replace",
          lc_is_ok(r) && r.value == sizeof SECOND - 1 && holds(path, SECOND, sizeof SECOND - 1), r.error);
    check("no_temporary_file_left", holds_only(dir, "settings"), 0);

    /* Remove the file, durably, and the directory. */
    r = lc_file_remove_durable(path);
    if (lc_is_ok(r)) r = lc_result_from_sysret(lc_kernel_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR));
    check("remove_them", lc_is_ok(r), r.error);
    return checks_summary();
}
