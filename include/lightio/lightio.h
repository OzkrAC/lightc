#ifndef LIGHTIO_H
#define LIGHTIO_H

#include <lightc/types.h>

/*
 * lightio — ultrafast async I/O framework.
 *
 * Coroutines + io_uring. User code looks synchronous but runs fully async.
 * Each connection gets its own coroutine. Read/write suspend the coroutine.
 * The event loop drives io_uring and resumes coroutines on completion.
 *
 *   void handle(lio_stream *s) {
 *       char buf[4096];
 *       int32_t n = lio_read(s, buf, sizeof(buf));
 *       lio_write(s, response, len);
 *   }
 *
 *   lio_loop *loop = lio_loop_create();
 *   lio_tcp_serve(loop, 8080, handle);
 *   lio_loop_run(loop);
 */

/* Forward declarations */
typedef struct lio_loop lio_loop;
typedef struct lio_stream lio_stream;

/* Connection handler — called in its own coroutine */
typedef void (*lio_handler)(lio_stream *stream);

/* --- Event Loop --- */

/* Create an event loop with its own io_uring ring, and an eventfd by which
 * lio_loop_stop wakes it. Both fds are close-on-exec. Returns NULL when one
 * cannot be made, as where io_uring is not available. lightio takes one of
 * the LC_TLS_MAX_KEYS keys of <lightc/thread.h>, for each thread's current
 * loop, which the first create of the process makes: when every key is
 * taken by then, no loop can be made, and every create returns NULL. */
lio_loop *lio_loop_create(void);

/* Create an event loop as lio_loop_create does, and say why one cannot be
 * made, where lio_loop_create returns NULL. .error is LC_ERR_NOMEM, or the
 * errno of io_uring_setup: LC_ERR_NOSYS or LC_ERR_PERM where io_uring is
 * not available or not allowed, and LC_ERR_MFILE at the fd limit, as
 * lc_async_ring_create gives them. The eventfd can meet the fd limit too,
 * with LC_ERR_MFILE or LC_ERR_NFILE. It is LC_ERR_AGAIN when lightio's TLS
 * key could not be made, as every key was taken. */
[[nodiscard]] lc_result_ptr lio_loop_create_ex(void);

/* Destroy the loop and free what it holds.
 *
 * Nothing it holds outlives it in the kernel. Its teardown cancels each
 * operation in flight on its ring, with IORING_OP_ASYNC_CANCEL: the accept
 * a run leaves armed, and each connection's lio_read, lio_write or
 * lio_sleep; a cancel that finds one running gets shutdown(2) on its
 * socket. It reaps them until none is in flight, then closes each
 * connection's socket, unmaps each coroutine's stack and destroys the
 * ring, then closes the listener, so that its port binds again at once,
 * and the eventfd. A handler suspended in lio_read, lio_write or lio_sleep
 * is not resumed: it never returns from the call, and what it allocated
 * stays allocated. A connection accepted meanwhile is closed unserved.
 *
 * The wait is bounded, by 1 s: a request still in flight then, or when
 * io_uring fails, gets shutdown(2) on its socket, and the stack it may
 * write into stays mapped, unused, as does the loop's memory if its
 * eventfd's read is among them. In a child of fork, whose copy of the loop
 * shares the parent's ring, the requests are the parent's: there it closes
 * its copies of the fds and unmaps its copies of the stacks, and cancels
 * none. Call it from the loop's thread, or once the run has returned. */
void lio_loop_destroy(lio_loop *loop);

/* Run the loop until lio_loop_stop, or until io_uring fails with an error it
 * cannot wait out, such as EBADF; lio_loop_error then gives the errno. It
 * returns at once for a stop made before it, and soon after one made while
 * it runs, idle or not, from any thread or signal handler.
 *
 * It also returns once an error of its listener's has stopped its
 * accepting and its connections have finished, as lio_tcp_serve says. A
 * stop ends a run whose accept is backing off as soon as any other: the
 * run cancels the backoff's timeout, and returns with none in flight,
 * unless io_uring has failed. */
void lio_loop_run(lio_loop *loop);

/* Ask the loop to stop, from any thread or from a signal handler. The loop's
 * run, of lio_loop_run or lio_loop_run_threaded, returns soon after: the
 * stop writes the loop's eventfd, which ends its wait. Made while no run is
 * going, the stop is kept for the next, which returns at once; a run clears
 * it as it returns, so it stops one run only. It sets an atomic flag and
 * makes one write(2), taking no lock and allocating nothing, so a signal
 * handler may call it whatever the thread it interrupts was doing, even
 * running this loop. */
void lio_loop_stop(lio_loop *loop);

/* Return the errno that made the last lio_loop_run or lio_loop_run_threaded
 * return, or 0 when it returned because the loop was stopped or had no work.
 * EINTR, EAGAIN and EBUSY never stop it. For lio_loop_run_threaded it is the
 * errno of the first worker joined that stopped on one; that worker stops
 * alone, and the call still returns only after lio_loop_stop. The one
 * exception: lio_loop_run_threaded also returns, its workers stopped, when
 * the read of the eventfd it waits in fails, as when the program closed that
 * fd, and this is then that read's errno.
 *
 * When an error stopped the loop's accepting, as lio_tcp_serve says, it is
 * that errno, however the run then returned, unless io_uring failed too;
 * and so it is for each later run of the loop, until lio_tcp_serve gives it
 * a new listener. */
int32_t lio_loop_error(const lio_loop *loop);

/* Run the loop's listener on thread_count worker threads until lio_loop_stop,
 * and return how many started. Each worker gets a loop, an io_uring ring and
 * a coroutine pool of its own, and the kernel distributes connections across
 * workers. Call lio_tcp_serve() first, then this instead of lio_loop_run().
 * thread_count 0 means 4, and more than 16 means 16.
 *
 * It creates each worker's loop in the calling thread, then starts the
 * worker's thread; a worker whose loop or thread cannot be made is left out.
 * Once stopped, it returns the number of workers that started in .value.
 * When none starts it returns at once, with the errno of the first that
 * failed, such as LC_ERR_MFILE for a loop or LC_ERR_AGAIN for a thread, and
 * with LC_ERR_BADF when the loop has no listener, as when lio_tcp_serve was
 * not called or failed. lio_loop_error then gives that errno too.
 *
 * The calling thread waits for the stop in read(2) of the loop's eventfd,
 * which lio_loop_stop writes, then stops each worker's loop the same way,
 * and joins the workers: it returns soon after the stop, with no connection
 * to its own listener, so on port 0 too, and in a network namespace whose
 * loopback is down. A stop made before the call is kept: the workers start,
 * stop at once and are joined, and the call returns their number.
 *
 * Each worker, as its run returns, tears its loop down as lio_loop_destroy
 * does, but for the listener, which is the caller's: its connections are
 * closed, their handlers not resumed, its coroutines' stacks unmapped, and
 * nothing is left in flight on its ring, no accept on the listener either.
 * So the process holds the fds and memory once the call returns that it
 * held before, and the listener's port binds again at once after
 * lio_loop_destroy. When a worker finds the listener's fd closed or another
 * file's, as EBADF or ENOTSOCK say, the loop drops it, as lio_tcp_serve
 * says, and a later call fails at once with that errno. */
[[nodiscard]] lc_result lio_loop_run_threaded(lio_loop *loop, uint32_t thread_count);

/* --- TCP Server --- */

/* Listen on port and call handler for each connection (one coroutine each).
 *
 * The loop keeps one accept in flight on the listener, and an accept that
 * fails is dealt with by its errno:
 *   - ECONNABORTED and EINTR end that try: the loop accepts again at once.
 *   - EMFILE, ENFILE, ENOBUFS and ENOMEM last until an fd or memory is
 *     freed: the loop waits before it tries again, with an IORING_OP_TIMEOUT
 *     of 10 ms after the first such failure, twice as long after each next
 *     one up to 100 ms, and 10 ms again once an accept succeeds. Any other
 *     errno backs off the same. It serves its connections meanwhile, and a
 *     connection that comes waits in the listener's backlog, so at the fd
 *     limit the loop serves the next one within 100 ms of an fd's freeing,
 *     without spinning.
 *   - EINVAL, EBADF and ENOTSOCK are the listener's own, as when it was
 *     shut down, closed or replaced by a file that is no socket: the loop
 *     stops accepting, serves its connections until they finish, and then
 *     its run returns, with that errno for lio_loop_error. A worker of
 *     lio_loop_run_threaded so ends alone, as on an io_uring error. The
 *     loop stops accepting so too should a backoff's timeout fail, with
 *     the timeout's errno, rather than try again at once.
 *
 * EBADF and ENOTSOCK say that the listener's fd number is not the
 * listener's any more: the program closed it, or made it another file. The
 * loop then drops the number, and closes it neither in lio_loop_destroy
 * nor in a later lio_tcp_serve, as it may be the program's file by then.
 *
 * A loop has one listener. While it has one that accepts, a second call
 * fails with LC_ERR_BUSY and makes no socket. Once an error has stopped
 * the accepting, a call gives the loop a new listener, and closes the old
 * one if the loop still holds it. The listener has SO_REUSEADDR, so that
 * the port binds again at once after the loop, past the loop's own closed
 * connections in TIME_WAIT; the call fails with the errno of setsockopt,
 * as of socket, bind and listen, when it cannot be set. */
[[nodiscard]] lc_result lio_tcp_serve(lio_loop *loop, uint16_t port, lio_handler handler);

/* --- Async I/O (call from within a handler coroutine) --- */

/* Read up to count bytes. Returns bytes read, 0 on EOF, negative on error. */
int32_t lio_read(lio_stream *stream, void *buf, uint32_t count);

/* Write count bytes. Returns bytes written or negative on error. A peer
 * that has closed gives -EPIPE or -ECONNRESET, not a SIGPIPE: it is a send
 * with MSG_NOSIGNAL. */
int32_t lio_write(lio_stream *stream, const void *buf, uint32_t count);

/* Close the stream. */
void lio_close(lio_stream *stream);

/* Get the file descriptor (e.g., for logging). */
int32_t lio_stream_fd(const lio_stream *stream);

/* --- Timer --- */

/* Sleep for the given number of milliseconds. Suspends the coroutine. */
void lio_sleep(lio_stream *stream, int64_t milliseconds);

#endif /* LIGHTIO_H */
