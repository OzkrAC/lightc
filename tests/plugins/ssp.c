/*
 * ssp.c — a plugin with a function built with the stack protector, as
 * every plugin of the tree is (configure's cc_shared), and as one built
 * with lightc.pc's Cflags is wherever the compiler defaults to it.
 *
 * plugin_ssp_fill has an array, so -fstack-protector-strong instruments
 * it: it keeps a copy of the canary in its frame, read at %fs:0x28 on
 * x86_64 and from __stack_chk_guard on aarch64, and calls
 * __stack_chk_fail when the copy changed by its return. The plugin so
 * imports __stack_chk_fail, and on aarch64 __stack_chk_guard, undefined
 * and not weak, which lc_library_open resolves to the program's own, in
 * its tcb.o.
 *
 * It writes `length` bytes of `byte` into an array of 16 of its frame,
 * through a pointer the compiler cannot bound, and returns the sum of the
 * 16: a length over 16 overruns the array, over the canary's copy, and
 * ends the program through its __stack_chk_fail.
 */

int plugin_ssp_fill(unsigned char byte, unsigned long length) {
    unsigned char array[16];
    unsigned char *p = array;
    __asm__ volatile("" : "+r"(p) : : "memory");
    for (unsigned long i = 0; i < length; i++) p[i] = byte;
    __asm__ volatile("" : : "r"(p) : "memory");
    int sum = 0;
    for (unsigned long i = 0; i < sizeof array; i++) sum += array[i];
    return sum;
}
