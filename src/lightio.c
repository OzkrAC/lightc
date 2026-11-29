#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/coroutine.h>
#include <lightc/event.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/heap.h>
#include <lightc/print.h>
#include <lightc/thread.h>
#include <stdatomic.h>
#include "kernel.h"          /* IORING_OP_TIMEOUT, IORING_OP_ACCEPT, SOCK_CLOEXEC, lio_kernel_timespec */
#include "internal.h"        /* LC_SLOT_LIO_LOOP, guarded_stack_map */

/* ========================================================================
 * Constants
 * ======================================================================== */

#define LIO_MAX_SLOTS     1024
#define LIO_STACK_SIZE    (64 * 1024)   /* 64 KiB per coroutine */
#define LIO_RING_SIZE     512

/* The tags of the loop's own operations. A connection's operations carry
 * its slot's index, below LIO_MAX_SLOTS, so no completion of one has a tag
 * of these. */
#define LIO_TAG_ACCEPT    0xFFFFFFFFULL   /* the accept on the listener */
#define LIO_TAG_WAKE      0xFFFFFFFEULL   /* the read of the loop's eventfd */

/* Slot states */
#define SLOT_FREE     0
#define SLOT_READY    1
#define SLOT_RUNNING  2
#define SLOT_WAITING  3
#define SLOT_FINISHED 4

/* ========================================================================
 * Structures
 * ======================================================================== */

/* Exposed to user code */
struct lio_stream {
    lio_loop *loop;
    int32_t   slot;
    int32_t   fd;
};

/* Internal: one slot per connection */
typedef struct {
    int32_t              state;
    int32_t              fd;
    void                *stack_base;
    size_t               stack_size;     /* of the mapping, guard included */
    int32_t              pending_result;
    lc_coroutine_context context;
    lio_handler          handler;
    lio_stream           stream;
} lio_slot;

/* The event loop */
struct lio_loop {
    lc_async_ring       *ring;
    lc_coroutine_context main_context;   /* event loop's saved context */

    lio_slot             slots[LIO_MAX_SLOTS];
    int32_t              current_slot;   /* which coroutine is running (-1 = event loop) */
    uint32_t             active_count;   /* number of active coroutines */

    /* Stopping. lio_loop_stop sets stop_requested and writes wake_fd, an
     * eventfd, and touches nothing else of the loop: it may run on any
     * thread, or in a signal handler. A run returns at the first check that
     * sees the flag, and clears it as it returns, so a stop made before the
     * run is kept for it. While lio_loop_run waits, it keeps a read of the
     * eventfd in flight on the ring, tagged LIO_TAG_WAKE, so the write ends
     * the wait; wake_armed is true from its submit to its completion, and
     * the kernel writes the count it reads into wake_count. Only the thread
     * that runs the loop reads or writes those two. */
    _Atomic(bool)        stop_requested;
    int32_t              wake_fd;
    bool                 wake_armed;
    uint64_t             wake_count;

    /* TCP server */
    int32_t              server_fd;
    uint16_t             server_port;
    lio_handler          accept_handler;

    /* Timeout support — one timespec per slot (for lio_sleep) */
    lio_kernel_timespec  timeout_specs[LIO_MAX_SLOTS];

    /* The errno of the io_uring failure that stopped the loop, or 0 */
    int32_t              error;
};

/* ========================================================================
 * Assembly context switch — defined in arch/{x86_64,aarch64}/coroutine.S
 * ======================================================================== */

extern void lc_coroutine_switch(lc_coroutine_context *save,
                                lc_coroutine_context *restore);

/* ========================================================================
 * Per-thread: the trampoline needs to know which loop is current. It is in
 * the library's slot of the per-thread block, not in a TLS key, which a
 * program that took every key would have shared.
 * ======================================================================== */

static lio_loop *get_current_loop(void) {
    void **slots = lc_heap_tls_slots();
    return slots ? (lio_loop *)slots[LC_SLOT_LIO_LOOP] : NULL;
}

static void set_current_loop(lio_loop *loop) {
    void **slots = lc_heap_tls_slots();
    if (slots) slots[LC_SLOT_LIO_LOOP] = loop;
}

/* ========================================================================
 * Internal helpers
 * ======================================================================== */

/* Queue an accept on the loop's server socket. Its op flags are accept4's:
 * the accepted socket is close-on-exec, as every socket lightc makes. */
static lc_result submit_accept(lio_loop *loop) {
    return lc_async_submit_raw(loop->ring, IORING_OP_ACCEPT, loop->server_fd,
                               0, 0, 0, SOCK_CLOEXEC, LIO_TAG_ACCEPT);
}

static int32_t alloc_slot(lio_loop *loop, int32_t fd) {
    for (int32_t i = 0; i < LIO_MAX_SLOTS; i++) {
        if (loop->slots[i].state == SLOT_FREE) {
            loop->slots[i].state          = SLOT_READY;
            loop->slots[i].fd             = fd;
            loop->slots[i].pending_result = 0;
            loop->slots[i].stream.loop    = loop;
            loop->slots[i].stream.slot    = i;
            loop->slots[i].stream.fd      = fd;
            loop->slots[i].handler        = loop->accept_handler;
            loop->active_count++;
            return i;
        }
    }
    return -1;
}

/*
 * Coroutine entry point. When lc_coroutine_switch "returns" into a freshly
 * initialized context, execution begins here. We call the user handler,
 * mark the slot finished, and switch back to the event loop.
 */
static void connection_trampoline(void) {
    lio_loop *loop = get_current_loop();
    int32_t slot   = loop->current_slot;
    lio_slot *s    = &loop->slots[slot];

    /* Run the user's handler */
    s->handler(&s->stream);

    /* Mark finished and return to event loop */
    s->state = SLOT_FINISHED;
    lc_coroutine_switch(&s->context, &loop->main_context);
    __builtin_unreachable();
}

static void init_coroutine_for_slot(lio_loop *loop, int32_t slot) {
    lio_slot *s = &loop->slots[slot];

    /* A stack with a guard page below it, as coroutine.c's: an overflow
     * faults instead of running into the mapping below. */
    s->stack_base = guarded_stack_map(LIO_STACK_SIZE, &s->stack_size);
    if (s->stack_base == NULL) {
        /* Roll the slot fully back to FREE. Marking it SLOT_FINISHED would
         * strand it: the event loop only cleans up FINISHED slots on the path
         * out of a RUNNING coroutine, which this slot never entered — so the
         * client fd, the slot, and its active_count would all leak, and the
         * phantom count would keep the loop from ever going idle. */
        if (s->fd >= 0) {
            lc_kernel_close_file(s->fd);
            s->fd = -1;
        }
        s->state = SLOT_FREE;
        loop->active_count--;
        return;
    }

    /* Enter connection_trampoline on it, aligned as after a call. */
    coroutine_context_init(&s->context, s->stack_base, s->stack_size, connection_trampoline);
}

/* ========================================================================
 * Public API: Event Loop
 * ======================================================================== */

lc_result_ptr lio_loop_create_ex(void) {
    lc_result_ptr loop_alloc = lc_heap_allocate(sizeof(lio_loop));
    if (lc_ptr_is_err(loop_alloc)) return lc_err_ptr(loop_alloc.error);
    lio_loop *loop = loop_alloc.value;

    lc_bytes_fill(loop, 0, sizeof(*loop));

    lc_result_ptr ring_alloc = lc_async_ring_create(LIO_RING_SIZE);
    if (lc_ptr_is_err(ring_alloc)) {
        lc_heap_free(loop);
        return lc_err_ptr(ring_alloc.error);
    }
    loop->ring = ring_alloc.value;

    /* The eventfd lio_loop_stop wakes the loop with. It blocks: io_uring
     * completes a read of a non-blocking fd at once with -EAGAIN when there
     * is nothing to read, where it waits for a blocking fd to be readable.
     * After the ring, so the ring's fd is the lowest free one, as before. */
    lc_result wake = lc_event_fd_create(0, 0);
    if (lc_is_err(wake)) {
        lc_async_ring_destroy(loop->ring);
        lc_heap_free(loop);
        return lc_err_ptr(wake.error);
    }
    loop->wake_fd = (int32_t)wake.value;
    loop->wake_armed = false;
    atomic_init(&loop->stop_requested, false);

    /* Initialize all slots as free */
    for (int32_t i = 0; i < LIO_MAX_SLOTS; i++) {
        loop->slots[i].state      = SLOT_FREE;
        loop->slots[i].fd         = -1;
        loop->slots[i].stack_base = NULL;
    }

    loop->current_slot  = -1;
    loop->active_count  = 0;
    loop->server_fd     = -1;
    loop->accept_handler = NULL;

    return lc_ok_ptr(loop);
}

lio_loop *lio_loop_create(void) {
    lc_result_ptr created = lio_loop_create_ex();
    return lc_ptr_is_ok(created) ? created.value : NULL;
}

void lio_loop_destroy(lio_loop *loop) {
    if (!loop) return;

    /* Close server socket */
    if (loop->server_fd >= 0) {
        lc_kernel_close_file(loop->server_fd);
    }

    /* Free all active slot stacks */
    for (int32_t i = 0; i < LIO_MAX_SLOTS; i++) {
        if (loop->slots[i].state != SLOT_FREE && loop->slots[i].stack_base) {
            lc_kernel_unmap_memory(loop->slots[i].stack_base, loop->slots[i].stack_size);
        }
    }

    /* The eventfd before the ring. lio_loop_run returns with no read of it
     * in flight, unless the ring failed; with no fd of it left, such a read
     * cannot complete into the loop while the ring's teardown cancels it. */
    lc_kernel_close_file(loop->wake_fd);
    lc_async_ring_destroy(loop->ring);
    lc_heap_free(loop);
}

/* lio_loop_stop runs in signal handlers, which may interrupt anything, so
 * the flag it sets must not be one that a lock stands in for. */
_Static_assert(ATOMIC_BOOL_LOCK_FREE == 2, "lio_loop_stop's flag must be lock-free");

/* Async-signal-safe, so a handler may call it whatever the thread it
 * interrupts was doing, even running this loop:
 *   - the store is to a lock-free atomic, one instruction or an LL/SC loop,
 *     which takes no lock and cannot be torn by the handler;
 *   - lc_event_fd_write makes one write(2) of the eventfd and touches no
 *     state of lightc's: no lock, no allocation, no errno;
 *   - the write cannot block: an eventfd's write waits only when it would
 *     take the counter past UINT64_MAX - 1, and each stop adds 1 to a
 *     counter the loop's read empties.
 * The flag comes first, so a run that is woken by the write sees it. When
 * the write fails, as when the program closed the fd, the flag still holds,
 * and the loop sees it at its next completion or signal. */
void lio_loop_stop(lio_loop *loop) {
    atomic_store(&loop->stop_requested, true);
    (void)lc_event_fd_write(loop->wake_fd, 1);
}

static bool lio_stop_requested(lio_loop *loop) {
    return atomic_load(&loop->stop_requested);
}

int32_t lio_loop_error(const lio_loop *loop) {
    return loop->error;
}

/* An io_uring error the loop waits out: EINTR, and EAGAIN and EBUSY, which
 * clear as completions are reaped. Any other, such as EBADF, recurs on every
 * enter, so the loop stops instead of spinning. */
static bool lio_can_retry(int32_t error) {
    return error == 0 || error == LC_ERR_INTR || error == LC_ERR_AGAIN || error == LC_ERR_BUSY;
}

/* Keep a read of the loop's eventfd in flight, so that the write of
 * lio_loop_stop ends the loop's wait. It is staged here and goes to the
 * kernel with the flush after. With the queue full, a flush makes room, as
 * for a connection's read. Should the second try fail too, the kernel is
 * refusing what is queued, and then the wait returns that error at once
 * instead of sleeping, and the next pass arms it. */
static void lio_wake_arm(lio_loop *loop) {
    if (loop->wake_armed) return;
    lc_result r = lc_async_submit_read(loop->ring, loop->wake_fd, &loop->wake_count,
                                       sizeof loop->wake_count, 0, LIO_TAG_WAKE);
    if (lc_is_err(r)) {
        lc_async_flush(loop->ring);
        r = lc_async_submit_read(loop->ring, loop->wake_fd, &loop->wake_count,
                                 sizeof loop->wake_count, 0, LIO_TAG_WAKE);
    }
    loop->wake_armed = lc_is_ok(r);
}

/* Take the completions a wait returned. An accept's starts a coroutine for
 * the connection, and arms the next accept unless the loop is stopping; a
 * connection's makes its coroutine READY to resume; the eventfd read's says
 * it is no longer in flight, so the loop arms another before it waits
 * again. Returns the errno a read of the eventfd failed with, as when the
 * program closed the fd, or 0: the loop stops on one, as nothing could
 * wake it any more. EINTR is not one. */
static int32_t lio_take_completions(lio_loop *loop, const lc_async_result *results, uint32_t n) {
    int32_t wake_error = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (results[i].tag == LIO_TAG_WAKE) {
            loop->wake_armed = false;
            int32_t got = results[i].result;
            if (got < 0 && got != -LC_ERR_INTR && wake_error == 0) wake_error = -got;
        } else if (results[i].tag == LIO_TAG_ACCEPT) {
            /* New connection accepted */
            int32_t client_fd = results[i].result;
            if (client_fd >= 0) {
                int32_t slot = alloc_slot(loop, client_fd);
                if (slot >= 0) {
                    init_coroutine_for_slot(loop, slot);
                } else {
                    lc_kernel_close_file(client_fd);
                }
            }
            /* Re-submit accept for next connection */
            if (!lio_stop_requested(loop)) {
                (void)submit_accept(loop);
            }
        } else {
            /* I/O completion — resume the waiting coroutine */
            uint32_t slot = (uint32_t)results[i].tag;
            if (slot < LIO_MAX_SLOTS &&
                loop->slots[slot].state == SLOT_WAITING) {
                loop->slots[slot].pending_result = results[i].result;
                loop->slots[slot].state = SLOT_READY;
            }
        }
    }
    return wake_error;
}

/* Leave no read of the eventfd in flight, so that the kernel writes
 * wake_count no more once lio_loop_run has returned, and so that
 * lio_loop_run_threaded's read(2) of the eventfd gets every write. A write
 * of 1 completes the read, unless a stop's write has already; the wait
 * reaps it, and takes what completes with it as the loop does, for the
 * next run. It gives up when the ring fails, as the loop does, and when
 * the write fails, as when the program closed the fd, which nothing could
 * then complete the read through. */
static void lio_wake_disarm(lio_loop *loop) {
    if (!loop->wake_armed) return;
    if (lc_is_err(lc_event_fd_write(loop->wake_fd, 1))) return;
    while (loop->wake_armed) {
        lc_async_result results[64];
        lc_result waited = lc_async_wait_ex(loop->ring, results, 64);
        (void)lio_take_completions(loop, results, (uint32_t)waited.value);
        if (!lio_can_retry(waited.error)) return;
    }
}

void lio_loop_run(lio_loop *loop) {
    loop->error = 0;
    set_current_loop(loop);
    bool stopped = false;

    for (;;) {
        /* A stop: one made before the run, on entry, and then after each
         * wait, which a stop's write to the eventfd ends, as does the
         * signal whose handler stopped the loop on this thread. */
        if (lio_stop_requested(loop)) {
            stopped = true;
            break;
        }

        /* 1. Run all READY coroutines */
        for (int32_t i = 0; i < LIO_MAX_SLOTS; i++) {
            if (loop->slots[i].state == SLOT_READY) {
                loop->current_slot = i;
                set_current_loop(loop);
                loop->slots[i].state = SLOT_RUNNING;
                lc_coroutine_switch(&loop->main_context, &loop->slots[i].context);

                /* Back from coroutine — it either yielded (WAITING) or finished */
                if (loop->slots[i].state == SLOT_FINISHED) {
                    if (loop->slots[i].fd >= 0) {
                        lc_kernel_close_file(loop->slots[i].fd);
                        loop->slots[i].fd = -1;
                    }
                    if (loop->slots[i].stack_base) {
                        lc_kernel_unmap_memory(loop->slots[i].stack_base, loop->slots[i].stack_size);
                        loop->slots[i].stack_base = NULL;
                    }
                    loop->slots[i].state = SLOT_FREE;
                    loop->active_count--;
                }
            }
        }

        /* A connection's handler, or a signal's, may have stopped the loop */
        if (lio_stop_requested(loop)) {
            stopped = true;
            break;
        }

        /* Nothing left to do */
        if (loop->active_count == 0 && loop->server_fd < 0) break;

        /* 2. Keep the eventfd's read in flight, and flush io_uring submissions */
        lio_wake_arm(loop);
        lc_result flushed = lc_async_flush_ex(loop->ring);
        if (!lio_can_retry(flushed.error)) {
            loop->error = flushed.error;
            break;
        }

        /* 3. Wait for completions. A signal ends the wait too, with error 0. */
        lc_async_result results[64];
        lc_result waited = lc_async_wait_ex(loop->ring, results, 64);

        /* 4. Process completions */
        int32_t wake_error = lio_take_completions(loop, results, (uint32_t)waited.value);

        /* After the completions the wait returned, so none is lost */
        if (!lio_can_retry(waited.error)) {
            loop->error = waited.error;
            break;
        }
        if (wake_error != 0) {
            loop->error = wake_error;
            break;
        }
    }

    lio_wake_disarm(loop);

    /* Cleared as the run returns: a stop made until now is the one it
     * returns for, and one made after is kept for the next run. */
    if (stopped) atomic_store(&loop->stop_requested, false);
}

/* ========================================================================
 * Public API: TCP Server
 * ======================================================================== */

lc_result lio_tcp_serve(lio_loop *loop, uint16_t port, lio_handler handler) {
    /* Create server socket */
    lc_result r = lc_socket_open(LC_AF_INET, LC_SOCK_STREAM, 0);
    if (lc_is_err(r)) return r;
    int32_t fd = (int32_t)r.value;

    /* Set reuse address */
    lc_socket_set_reuse_address(fd);

    /* Bind to port */
    lc_socket_address addr = lc_socket_address_any(port);
    lc_result bind_r = lc_socket_bind(fd, &addr);
    if (lc_is_err(bind_r)) {
        lc_socket_close(fd);
        return bind_r;
    }

    /* Listen */
    lc_result listen_r = lc_socket_listen(fd, 128);
    if (lc_is_err(listen_r)) {
        lc_socket_close(fd);
        return listen_r;
    }

    loop->server_fd      = fd;
    loop->server_port    = port;
    loop->accept_handler = handler;

    /* Submit initial accept via io_uring */
    (void)submit_accept(loop);

    return lc_ok(0);
}

/* ========================================================================
 * Public API: Async I/O (called from within a handler coroutine)
 * ======================================================================== */

/*
 * Stage an SQE and, if the submission queue is full, flush the ring (publishing
 * queued SQEs to the kernel to free room) and retry once. Returns true on a
 * successful stage. If it still fails we must NOT suspend: no SQE was queued, so
 * no completion will ever arrive, and the coroutine would wait forever — a hang
 * plus a slot/stack/fd leak. The caller reports the error instead.
 */
static bool lio_try_submit_read(lio_loop *loop, int32_t fd, void *buf,
                                uint32_t count, uint32_t slot, int32_t *err) {
    lc_result r = lc_async_submit_receive(loop->ring, fd, buf, count, 0, (uint64_t)slot);
    if (lc_is_err(r)) {
        lc_async_flush(loop->ring);
        r = lc_async_submit_receive(loop->ring, fd, buf, count, 0, (uint64_t)slot);
        if (lc_is_err(r)) { *err = -(int32_t)r.error; return false; }
    }
    return true;
}

/* A send, not a write: a write to a socket whose peer has reset the
 * connection raises SIGPIPE, which ends the process, as one client could
 * make it. The send has MSG_NOSIGNAL, and completes with -EPIPE instead. */
static bool lio_try_submit_write(lio_loop *loop, int32_t fd, const void *buf,
                                 uint32_t count, uint32_t slot, int32_t *err) {
    lc_result r = lc_async_submit_send(loop->ring, fd, buf, count, 0, (uint64_t)slot);
    if (lc_is_err(r)) {
        lc_async_flush(loop->ring);
        r = lc_async_submit_send(loop->ring, fd, buf, count, 0, (uint64_t)slot);
        if (lc_is_err(r)) { *err = -(int32_t)r.error; return false; }
    }
    return true;
}

int32_t lio_read(lio_stream *stream, void *buf, uint32_t count) {
    lio_loop *loop = stream->loop;
    int32_t slot   = stream->slot;

    /* Submit read to io_uring (offset -1 = current position / no offset) */
    int32_t err = 0;
    if (!lio_try_submit_read(loop, stream->fd, buf, count, (uint32_t)slot, &err)) {
        return err;  /* fail fast rather than suspend forever */
    }

    /* Suspend this coroutine */
    loop->slots[slot].state = SLOT_WAITING;
    lc_coroutine_switch(&loop->slots[slot].context, &loop->main_context);

    /* Resumed — return the result */
    return loop->slots[slot].pending_result;
}

int32_t lio_write(lio_stream *stream, const void *buf, uint32_t count) {
    uint32_t written = 0;

    while (written < count) {
        lio_loop *loop = stream->loop;
        int32_t slot   = stream->slot;

        int32_t err = 0;
        if (!lio_try_submit_write(loop, stream->fd,
                                  (const uint8_t *)buf + written,
                                  count - written, (uint32_t)slot, &err)) {
            /* Nothing was queued; report the error rather than hang. If some
             * bytes were already written, return that partial count instead. */
            return written > 0 ? (int32_t)written : err;
        }

        loop->slots[slot].state = SLOT_WAITING;
        lc_coroutine_switch(&loop->slots[slot].context, &loop->main_context);

        int32_t result = loop->slots[slot].pending_result;
        if (result <= 0) return result;  /* error or EOF */
        written += (uint32_t)result;
    }
    return (int32_t)written;
}

void lio_close(lio_stream *stream) {
    if (stream->fd >= 0) {
        lc_kernel_close_file(stream->fd);
        stream->fd = -1;
        /* Also update the slot's fd so the event loop doesn't double-close */
        stream->loop->slots[stream->slot].fd = -1;
    }
}

int32_t lio_stream_fd(const lio_stream *stream) {
    return stream->fd;
}

/* ========================================================================
 * Public API: Timer
 * ======================================================================== */

void lio_sleep(lio_stream *stream, int64_t milliseconds) {
    lio_loop *loop = stream->loop;
    int32_t slot   = stream->slot;

    /* Set up timeout spec */
    loop->timeout_specs[slot].tv_sec  = milliseconds / 1000;
    loop->timeout_specs[slot].tv_nsec = (milliseconds % 1000) * 1000000;

    /*
     * IORING_OP_TIMEOUT SQE layout:
     *   opcode = 11 (IORING_OP_TIMEOUT)
     *   fd     = -1 (unused)
     *   addr   = pointer to kernel_timespec
     *   len    = 1 (required by kernel)
     *   off    = 0 (pure timeout, no completion count)
     *   rw_flags = 0 (relative timeout)
     *
     * The CQE result will be -62 (ETIME) — that's normal for a timeout.
     */
    lc_result sr = lc_async_submit_raw(loop->ring, IORING_OP_TIMEOUT, -1,
                                       (uint64_t)(uintptr_t)&loop->timeout_specs[slot],
                                       1, 0, 0, (uint64_t)slot);
    if (lc_is_err(sr)) {
        lc_async_flush(loop->ring);
        sr = lc_async_submit_raw(loop->ring, IORING_OP_TIMEOUT, -1,
                                 (uint64_t)(uintptr_t)&loop->timeout_specs[slot],
                                 1, 0, 0, (uint64_t)slot);
        /* If the timeout still can't be queued, no completion will wake us.
         * Return immediately (a zero-length sleep) rather than block forever. */
        if (lc_is_err(sr)) return;
    }

    loop->slots[slot].state = SLOT_WAITING;
    lc_coroutine_switch(&loop->slots[slot].context, &loop->main_context);
    /* Resumed after timeout */
}

/* ========================================================================
 * Public API: Multi-threaded event loop
 *
 * Each worker thread runs a lio_loop of its own, with its own io_uring ring.
 * lio_loop_run_threaded creates those loops in the calling thread, before it
 * starts the workers, so a worker that cannot get one is known before any
 * thread runs, and the caller holds every worker's loop from before its
 * start to after its join. All workers share the same server fd and call
 * IORING_OP_ACCEPT on it. The kernel distributes incoming connections
 * across workers.
 *
 * A worker runs its loop with lio_loop_run, and stops as any loop does:
 * the caller waits for its own loop's stop in read(2) of that loop's
 * eventfd, then calls lio_loop_stop on each worker's loop, whose write to
 * that loop's eventfd ends the worker's wait.
 * ======================================================================== */

#define LIO_MAX_WORKERS 16

/* Free a worker's loop once its thread has been joined, or did not start.
 * The server fd is the caller's, which stays open. */
static void lio_worker_loop_free(lio_loop *loop) {
    loop->server_fd = -1;
    lc_kernel_close_file(loop->wake_fd);
    lc_async_ring_destroy(loop->ring);
    loop->ring = NULL;
    lc_heap_free(loop);
}

/* A worker: its loop, which the caller made, accepts on the shared server
 * fd until the caller stops it, or until its ring fails, with the errno
 * kept in the loop. The loop is the caller's, which frees it after the
 * join. */
static int32_t lio_worker_thread(void *arg) {
    lio_loop *loop = (lio_loop *)arg;
    (void)submit_accept(loop);
    lio_loop_run(loop);
    return 0;
}

lc_result lio_loop_run_threaded(lio_loop *loop, uint32_t thread_count) {
    /* Without a listener a worker would accept on fd -1 and re-arm the
     * failed accept for ever, at full CPU; lio_loop_run returns at once. */
    if (loop->server_fd < 0) {
        loop->error = LC_ERR_BADF;
        return lc_err(LC_ERR_BADF);
    }

    if (thread_count == 0) thread_count = 4;  /* default */
    if (thread_count > LIO_MAX_WORKERS) thread_count = LIO_MAX_WORKERS;

    /* Each worker's loop, and its thread */
    lio_loop *workers[LIO_MAX_WORKERS];
    lc_thread threads[LIO_MAX_WORKERS];

    /* Create each worker's loop here, then start its thread (all share the
     * same server fd). A worker whose loop or thread cannot be made is left
     * out, and the first errno kept. The workers that start are packed at
     * the front: each goes into the next unused handle, so workers and
     * threads[0 .. created_count) are exactly the live ones, the ones joined
     * below. A create that fails reuses its handle for the next try. */
    uint32_t created_count = 0;
    int32_t first_error = 0;
    for (uint32_t i = 0; i < thread_count; i++) {
        lc_result_ptr created = lio_loop_create_ex();
        if (lc_ptr_is_err(created)) {
            if (first_error == 0) first_error = created.error;
            continue;
        }
        lio_loop *worker = created.value;
        /* Share the server fd — don't create a new socket */
        worker->server_fd      = loop->server_fd;
        worker->server_port    = loop->server_port;
        worker->accept_handler = loop->accept_handler;

        workers[created_count] = worker;
        lc_result started = lc_thread_create(&threads[created_count], lio_worker_thread, worker);
        if (lc_is_err(started)) {
            if (first_error == 0) first_error = started.error;
            lio_worker_loop_free(worker);
            continue;
        }
        created_count++;
    }

    /* No worker started: say why at once, instead of waiting for a stop
     * with nothing serving. */
    if (created_count == 0) {
        loop->error = first_error;
        return lc_err(first_error);
    }

    /* Wait for the stop, kept if it came before the call: lio_loop_stop
     * sets the flag, then writes the eventfd, which ends the read. So does
     * a signal, after which the flag is looked at again. No io_uring read
     * of the eventfd takes the write instead: lio_loop_run leaves none in
     * flight, and the disarm reaps one a run that failed may have left. A
     * read that fails otherwise, as when the program closed the fd, ends
     * the wait, with its errno for lio_loop_error. */
    lio_wake_disarm(loop);
    int32_t wait_error = 0;
    while (!lio_stop_requested(loop)) {
        lc_result woken = lc_event_fd_read(loop->wake_fd, NULL);
        if (lc_is_err(woken) && woken.error != LC_ERR_INTR) {
            wait_error = woken.error;
            break;
        }
    }

    /* Stop every worker first, so that they wind down together: each write
     * ends that worker's wait, and a worker that has not yet begun its run
     * returns on entry. */
    for (uint32_t i = 0; i < created_count; i++) {
        lio_loop_stop(workers[i]);
    }

    /* Join only the threads that were actually created. The join orders each
     * worker's write of its error before the read here. */
    int32_t error = wait_error;
    for (uint32_t i = 0; i < created_count; i++) {
        lc_thread_join(&threads[i]);
        if (error == 0) error = workers[i]->error;
        lio_worker_loop_free(workers[i]);
    }
    loop->error = error;

    /* Cleared as the call returns, as lio_loop_run clears it. */
    if (wait_error == 0) atomic_store(&loop->stop_requested, false);
    return lc_ok(created_count);
}
