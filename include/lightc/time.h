#ifndef LIGHTC_TIME_H
#define LIGHTC_TIME_H

#include "types.h"

/*
 * Date and time — built on clock_gettime syscall.
 *
 * All times are UTC. No timezone support (timezones are a libc mess).
 */

/* Broken-down date and time (UTC) */
typedef struct {
    int32_t year;        /* e.g., 2026 */
    int32_t month;       /* 1-12 */
    int32_t day;         /* 1-31 */
    int32_t hour;        /* 0-23 */
    int32_t minute;      /* 0-59 */
    int32_t second;      /* 0-59 */
    int32_t day_of_week; /* 0=Sunday, 6=Saturday */
    int32_t day_of_year; /* 0-365 */
} lc_date_time;

/* Duration in seconds + nanoseconds */
typedef struct {
    int64_t seconds;
    int64_t nanoseconds;
} lc_duration;

/* --- Getting the current time --- */

/* Get current UTC date and time. */
lc_date_time lc_time_now(void);

/* Get seconds since Unix epoch (Jan 1, 1970). */
int64_t lc_time_now_unix(void);

/* Get a monotonic timestamp in nanoseconds (for measuring elapsed time). */
int64_t lc_time_now_monotonic(void);

/* Read the clock `clock_id`, LC_CLOCK_REALTIME, LC_CLOCK_MONOTONIC or
 * LC_CLOCK_BOOTTIME, in nanoseconds. 0 when the clock cannot be read. */
int64_t lc_time_now_ns(int32_t clock_id);

/*
 * Milliseconds: lc_time_monotonic_ms and lc_time_boottime_ms read their
 * clock as lc_time_now_ns does, in whole milliseconds, rounded down, for a
 * program that keeps its timeouts in milliseconds:
 *
 *   int64_t deadline = lc_time_monotonic_ms() + 1500;
 *   while (!done() && lc_time_monotonic_ms() < deadline) ...
 *
 * Both count from boot, and setting the wall clock moves neither.
 * CLOCK_MONOTONIC stops while the machine is suspended, and CLOCK_BOOTTIME
 * goes on: it is CLOCK_MONOTONIC plus the time spent suspended, so it runs
 * ahead of it after a suspend, and level with it before one. A lifetime
 * that a suspend must not stretch, such as a time to live, is counted on
 * CLOCK_BOOTTIME; a wait for work on this machine, which a suspend stops
 * too, on CLOCK_MONOTONIC, as the deadlines below are. A time namespace
 * adds an offset of its own to each clock, so there either can be ahead
 * of the other by any amount.
 *
 * The result is an int64_t of milliseconds, which would last 292 million
 * years: the kernel keeps each clock in signed 64-bit nanoseconds, which
 * no clock passes until 292 years after boot, so neither ever wraps.
 *
 * Each gives 0 when its clock cannot be read, as lc_time_now_ns does:
 * neither clock fails on the kernels lightc runs on, but a seccomp filter
 * can refuse clock_gettime, and a caller that must tell the two apart
 * calls lc_kernel_get_clock. Each makes one clock_gettime system call and
 * touches no state, so a signal handler and the child of a raw clone can
 * call it.
 */

/* Read CLOCK_MONOTONIC in whole milliseconds: the time since boot, less
 * the time spent suspended. 0 when the clock cannot be read. */
int64_t lc_time_monotonic_ms(void);

/* Read CLOCK_BOOTTIME in whole milliseconds: the time since boot, the time
 * spent suspended included. 0 when the clock cannot be read. */
int64_t lc_time_boottime_ms(void);

/* --- Conversion --- */

/* Convert Unix epoch seconds to broken-down date/time (UTC). */
[[gnu::const]]
lc_date_time lc_time_from_unix(int64_t epoch_seconds);

/* Convert broken-down date/time to Unix epoch seconds. */
[[gnu::pure, gnu::nonnull(1)]]
int64_t lc_time_to_unix(const lc_date_time *dt);

/* --- Measuring elapsed time --- */

/* Start a timer (returns monotonic timestamp). */
int64_t lc_time_start_timer(void);

/* Get elapsed time since a timer start, in nanoseconds. */
int64_t lc_time_elapsed_nanoseconds(int64_t start);

/* Get elapsed time in microseconds. */
int64_t lc_time_elapsed_microseconds(int64_t start);

/* Get elapsed time in milliseconds. */
int64_t lc_time_elapsed_milliseconds(int64_t start);

/* --- Formatting --- */

/* YYYY is the year zero-padded to four digits, with a minus sign first for a
 * year before 0: 0042, 2026, 10000, -0001, -10000.
 *
 * Each formatter returns the length of the whole text, as lc_format_finish
 * does: when buf_size is too small, that is more than buf holds. buf holds
 * at most buf_size - 1 bytes of the text and a NUL after them, so write or
 * print the smaller of the return and buf_size - 1, never the return
 * alone. A return of buf_size or more says the text was cut. */

/* Format date/time as "YYYY-MM-DD HH:MM:SS" into buf. Returns the text's whole length. */
[[gnu::nonnull(1, 2)]]
size_t lc_time_format(const lc_date_time *dt, char *buf, size_t buf_size);

/* Format date only as "YYYY-MM-DD". Returns the text's whole length. */
[[gnu::nonnull(1, 2)]]
size_t lc_time_format_date(const lc_date_time *dt, char *buf, size_t buf_size);

/* Format time only as "HH:MM:SS". Returns the text's whole length. */
[[gnu::nonnull(1, 2)]]
size_t lc_time_format_time(const lc_date_time *dt, char *buf, size_t buf_size);

/* Format as ISO 8601: "2026-03-15T21:30:00Z". Returns the text's whole length. */
[[gnu::nonnull(1, 2)]]
size_t lc_time_format_iso8601(const lc_date_time *dt, char *buf, size_t buf_size);

/* --- Deadlines --- */

/*
 * A deadline is a time of CLOCK_MONOTONIC in nanoseconds, as
 * lc_time_now_ns(LC_CLOCK_MONOTONIC) gives it, so that time plus
 * 50000000 is 50 ms from now. lc_time_sleep_until sleeps to one, and
 * <lightc/event.h>'s lc_poll and lc_wait_fd wait on descriptors until one.
 * A wait that a signal handler ends early can wait again to the same
 * deadline, so that signals do not put its end off. A deadline that has
 * passed, as 0 or any negative one has, ends a wait at once: lc_poll and
 * lc_wait_fd then look once without waiting.
 */

/* The deadline that never comes, for a wait with no time limit: the
 * largest int64_t, which CLOCK_MONOTONIC reaches 292 years after boot. */
#define LC_DEADLINE_NEVER  INT64_MAX

/* --- Sleep --- */

/* Sleep until CLOCK_MONOTONIC reaches `deadline_ns`, a time of
 * lc_time_now_ns(LC_CLOCK_MONOTONIC). A signal handler that interrupts the
 * sleep only delays its end by its own run, as the deadline stays where it
 * was. A deadline that has passed returns at once. */
void lc_time_sleep_until(int64_t deadline_ns);

/* Sleep for the given number of milliseconds, until a deadline that far
 * ahead, as lc_time_sleep_until; 0 or less returns at once. */
void lc_time_sleep_milliseconds(int64_t ms);

/* Sleep for the given number of microseconds, until a deadline that far
 * ahead, as lc_time_sleep_until; 0 or less returns at once. */
void lc_time_sleep_microseconds(int64_t us);

/* --- Timers read from a descriptor: timerfd --- */

/* Flags for lc_timer_fd_create. LC_TIMER_FD_NONBLOCK is the kernel's
 * TFD_NONBLOCK. LC_TIMER_FD_INHERIT is lightc's own and never reaches the
 * kernel: the fd is then not close-on-exec, for a program that hands it
 * to one it execs. */
#define LC_TIMER_FD_NONBLOCK  04000
#define LC_TIMER_FD_INHERIT   0x40000000

/* lc_timer_fd_set's flag: the first expiration is a time on the timer's
 * clock, as lc_time_now_ns gives it, instead of a time from now. The
 * kernel's TFD_TIMER_ABSTIME. */
#define LC_TIMER_FD_ABSOLUTE  1

/*
 * Create a timer descriptor on the clock clock_id. value = fd. The clock
 * is LC_CLOCK_MONOTONIC, for intervals, or LC_CLOCK_REALTIME, the wall
 * clock, which <lightc/syscall.h> defines; the kernel also takes
 * LC_CLOCK_BOOTTIME, which goes on during a suspend. Its timer is
 * disarmed until lc_timer_fd_set arms it. It is close-on-exec unless flags
 * has LC_TIMER_FD_INHERIT, and its reads wait for an expiration unless
 * flags has LC_TIMER_FD_NONBLOCK. Another clock or flag gives LC_ERR_INVAL.
 */
[[nodiscard]] lc_result lc_timer_fd_create(int32_t clock_id, int32_t flags);

/*
 * Arm the timer of the timer fd fd to expire first_ns nanoseconds from
 * now, then every interval_ns. value = 0. With LC_TIMER_FD_ABSOLUTE in
 * flags, first_ns is instead the time on the timer's clock at which it
 * first expires. An interval_ns of 0 expires only once, and a first_ns of
 * 0 disarms the timer, whatever interval_ns is; a time that has passed
 * expires at once. Each call replaces the setting before and drops its
 * expirations not yet read. A negative time gives LC_ERR_INVAL, with no
 * system call made. With LC_TIMER_FD_ABSOLUTE on an LC_CLOCK_REALTIME
 * timer, flags may also have <lightc/syscall.h>'s TFD_TIMER_CANCEL_ON_SET:
 * a read then gives LC_ERR_CANCELED once the clock is set.
 */
[[nodiscard]] lc_result lc_timer_fd_set(int32_t fd, int64_t first_ns, int64_t interval_ns, int32_t flags);

/*
 * Read how many times the timer of the timer fd fd has expired since it
 * was set or last read, and start that count again from 0. value = the
 * count. While it is 0 the read waits, or on a non-blocking fd it gives 0
 * at once, so value is 0 only then. A disarmed timer never expires, so a
 * read of one waits until another thread arms it. A handler that
 * interrupts the wait, unless lc_signal_action installed it with
 * LC_SIGNAL_RESTART, ends it with LC_ERR_INTR, and the caller decides
 * whether to wait again.
 */
[[nodiscard]] lc_result lc_timer_fd_read(int32_t fd);

#endif /* LIGHTC_TIME_H */
