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

/* Create an event loop with its own io_uring ring. */
lio_loop *lio_loop_create(void);

/* Create an event loop as lio_loop_create does, and say why one cannot be
 * made, where lio_loop_create returns NULL. .error is LC_ERR_NOMEM, or the
 * errno of io_uring_setup: LC_ERR_NOSYS or LC_ERR_PERM where io_uring is
 * not available or not allowed, and LC_ERR_MFILE at the fd limit, as
 * lc_async_ring_create gives them. */
[[nodiscard]] lc_result_ptr lio_loop_create_ex(void);

/* Destroy the loop and free what it holds. */
void lio_loop_destroy(lio_loop *loop);

/* Run the loop until lio_loop_stop, or until io_uring fails with an error it
 * cannot wait out, such as EBADF; lio_loop_error then gives the errno. */
void lio_loop_run(lio_loop *loop);

/* Ask the loop to stop. */
void lio_loop_stop(lio_loop *loop);

/* Return the errno that made the last lio_loop_run or lio_loop_run_threaded
 * return, or 0 when it returned because the loop was stopped or had no work.
 * EINTR, EAGAIN and EBUSY never stop it. For lio_loop_run_threaded it is the
 * errno of the first worker joined that stopped on one; that worker stops
 * alone, and the call still returns only after lio_loop_stop. */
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
 * not called or failed. lio_loop_error then gives that errno too. */
[[nodiscard]] lc_result lio_loop_run_threaded(lio_loop *loop, uint32_t thread_count);

/* --- TCP Server --- */

/* Listen on port and call handler for each connection (one coroutine each). */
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
