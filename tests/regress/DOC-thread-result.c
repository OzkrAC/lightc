/*
 * DOC-thread-result — the joiner must be able to get what a thread's
 * function returned.
 *
 * docs/threads.html said that the function's int32_t return is the
 * thread's result, available to the joiner, but nothing gave it: the
 * trampoline passed it to SYS_exit, whose status nothing collects for a
 * thread, and lc_thread_join returns nothing. The thread entry now keeps
 * it in the start block at the top of the thread's stack mapping, and
 * lc_thread_join_result reads it there once the kernel has cleared the
 * handle's alive, before it unmaps the mapping.
 *
 * At fddb4cb this program does not build, as lc_thread_join_result does
 * not exist. Each thread returns a value of its own, which the join must
 * give back: a thread of lc_thread_create returns 42, and others, of both
 * creates and at stack sizes that are and are not whole pages, return
 * values from INT32_MIN to INT32_MAX.
 */

#include "test.h"
#include <lightc/thread.h>

static int32_t return_arg(void *arg) {
    return (int32_t)(intptr_t)arg;
}

static void test_join_result_returns_42(void) {
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, return_arg, (void *)(intptr_t)42));
    lc_result r = lc_thread_join_result(&t);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 42);
}

static void test_join_result_of_each_create(void) {
    static const int32_t values[] = { 0, 1, -1, 1000000, INT32_MAX, INT32_MIN };
    const size_t sizes[] = { 0, LC_THREAD_MIN_STACK_SIZE, 20001, 256 * 1024 };
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        for (size_t v = 0; v < sizeof values / sizeof values[0]; v++) {
            lc_thread t;
            void *arg = (void *)(intptr_t)values[v];
            if (sizes[s] == 0)
                TEST_REQUIRE_OK(lc_thread_create(&t, return_arg, arg));
            else
                TEST_REQUIRE_OK(lc_thread_create_with_stack(&t, return_arg, arg, sizes[s]));
            lc_result r = lc_thread_join_result(&t);
            TEST_ASSERT_OK(r);
            TEST_ASSERT_EQ(r.value, (int64_t)values[v]);
        }
    }
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_join_result_returns_42);
    TEST_RUN(test_join_result_of_each_create);
    return test_main();
}
