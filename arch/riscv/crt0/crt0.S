#include <asm.h>

.section ".entry_function","ax"
ENTRY(_start)
    /* Setup C runtime environment for the user program */
    /* eg. 2048's entry point is 0x52000000, so sp is set to (0x52010000 - 16) */
    la  t3, _start
    srli t4, t3, 16
    slli t4, t4, 16
    li  t5, 0x10000
    add t4, t4, t5
    addi sp, t4, -16

    /* Clear .bss */
    la  t0, __bss_start
    la  t1, __BSS_END__
bss_init_loop:
    bge t0, t1, bss_init_done
    sw  zero, 0(t0)
    addi t0, t0, 4
    j   bss_init_loop

bss_init_done:

    /* Call main without clobbering ra so user can return to kernel. */
    la  t0, main
    jalr x0, t0, 0

    /************************************************************/
	/* Do not touch this comment. Reserved for future projects. */
	/************************************************************/
// while(1) loop, unreachable here
loop:
    wfi
    j loop

END(_start)
