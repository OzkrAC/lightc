/*
 * lio-1 — lio_loop_stop must wake an idle loop, whatever thread or signal
 * handler calls it, and lio_loop_run_threaded must stop its workers without
 * connecting to its own listener.
 *
 * lio_loop_stop only cleared a flag. A loop waiting in io_uring_enter with
 * nothing to complete slept on, and saw the flag only once something
 * completed: a stop from another thread waited for the next connection, and
 * so did one from a signal handler that ran on another thread than the
 * loop's, as lc_async_wait_ex returns on a signal only in the thread it
 * interrupts. lio_loop_run_threaded looked at the flag every 100 ms, then
 * woke each worker by connecting to 127.0.0.1 at the port its listener was
 * given: on port 0, which is not the listener's, or in a network namespace
 * whose loopback is down, as in a new container, each connect failed, and
 * it waited for its workers for ever. Now each loop has an eventfd, and
 * lio_loop_run keeps an io_uring read of it in flight: lio_loop_stop sets a
 * flag and writes the eventfd, and lio_loop_run_threaded waits in read(2)
 * of its own, then stops each worker's loop the same way.
 *
 * Each test stops an idle loop 50 ms after its start, from another thread,
 * from a SIGUSR1 handler that runs on the loop's thread, and from one that
 * runs on another thread, and it must return within 100 ms of the stop.
 * Two tests run lio_loop_run and two lio_loop_run_threaded(loop, 2), on
 * port 0 and in a network namespace of the child's own: lio-stop.h says how
 * each case runs and what it checks. With the defect, every case but the
 * handler on lio_loop_run's own thread never returned, and its child died
 * of the watchdog's SIGALRM.
 */

#include "lio-stop.h"

static void idle_loop_stops(stop_mode mode, stop_place place) {
    stop_case(mode, STOP_FROM_A_THREAD, place);
    stop_case(mode, STOP_IN_A_HANDLER_ON_RUNNER, place);
    stop_case(mode, STOP_IN_A_HANDLER_ELSEWHERE, place);
}

static void test_idle_loop_stops_on_port_0(void) {
    STOP_REQUIRE(STOP_ON_PORT_0);
    idle_loop_stops(STOP_SINGLE, STOP_ON_PORT_0);
}

static void test_idle_loop_stops_in_a_netns(void) {
    STOP_REQUIRE(STOP_IN_A_NETNS);
    idle_loop_stops(STOP_SINGLE, STOP_IN_A_NETNS);
}

static void test_idle_threaded_loop_stops_on_port_0(void) {
    STOP_REQUIRE(STOP_ON_PORT_0);
    idle_loop_stops(STOP_THREADED, STOP_ON_PORT_0);
}

static void test_idle_threaded_loop_stops_in_a_netns(void) {
    STOP_REQUIRE(STOP_IN_A_NETNS);
    idle_loop_stops(STOP_THREADED, STOP_IN_A_NETNS);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    if (!stop_init()) return 2;

    TEST_RUN(test_idle_loop_stops_on_port_0);
    TEST_RUN(test_idle_loop_stops_in_a_netns);
    TEST_RUN(test_idle_threaded_loop_stops_on_port_0);
    TEST_RUN(test_idle_threaded_loop_stops_in_a_netns);
    return test_main();
}
