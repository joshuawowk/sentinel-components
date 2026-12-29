/*
 * ESP32-P4 up to revision v1.x: a hardware loop (esp.lp.setup) loses a turn when its last instruction needs a vector unit
 * (PIE) or FPU that is switched off. The loop's counter goes down as soon as that instruction starts. The instruction then
 * traps (or an interrupt comes first), runs again later, and the counter goes down a second time. The loop ends one turn
 * early and nothing reports it.
 *
 * ESP-IDF switches both units off for every interrupt. Afterwards the vector unit stays off when another task has run, and
 * the FPU in any case, until the next instruction that needs it traps (rtos_int_enter and rtos_int_exit in FreeRTOS's
 * portasm.S). So a loop that ends in a float instruction lost a turn in nearly every interrupt, and one that ends in a
 * vector instruction, as esp-dl's do, now and then when the task was preempted: a neural network then gave another answer for
 * the same picture. Test: test_apps/hwloop_trap.
 *
 * Only with CONFIG_SAPP_HWLOOP_FIX, and only for ESP-IDF 6.1 and 6.1.1 (CMakeLists.txt compares portasm.S and vectors.S). Not for
 * 5.4.1: its rtos_int_enter leaves the loop state CLEAN, so the first part would never see a loop, and it loses loop registers
 * by itself. Not tested on chips from v3.0 on.
 *
 * Two parts, both linked with --wrap:
 *  - rtos_int_exit: a task gets its units back switched on when they still hold its registers. If another task has used them
 *    since, they stay off as before, unless the task is inside a hardware loop: then its registers come back at once, not at
 *    the next trap. So nothing traps inside a loop that has used the unit before.
 *  - _panic_handler: what still traps at the end address of a loop (the task's very first use of the unit) gets the turn
 *    counted back. Outside a loop that does no harm: the counter goes from 0 to 1, and the repeated instruction takes it back
 *    to 0 without a jump.
 *
 * What remains: an interrupt that arrives exactly at the loop's last instruction, when that instruction would have been the
 * task's first use of the unit since it was switched off outside the loop. The chip has counted the turn and nothing has
 * trapped, so one turn is still lost. A loop whose unit was used just before it, as in esp-dl, doesn't meet this.
 */
#include "sdkconfig.h"

#if CONFIG_SAPP_HWLOOP_FIX && CONFIG_ESP32P4_REV_MIN_FULL < 300

#include "riscv/rvruntime-frames.h"

    .equ HWLP_STATE, 0x7F1      /* bits 0-1: 0 off (the loop registers cannot be read then) */
    .equ HWLP_DIRTY, 3          /* the task has used them */
    .equ PIE_STATE, 0x7F2       /* 0 off, 1 on */
    .equ LOOP0_END, 0x7C7
    .equ LOOP0_COUNT, 0x7C8
    .equ LOOP1_END, 0x7CA
    .equ LOOP1_COUNT, 0x7CB
    .equ ILLEGAL_INSTRUCTION, 2
    .equ MSTATUS_FPU_ON, 1 << 13

    .section .iram1.hwloop_trap, "ax"
    .balign 4

/* a0: mstatus for the return, a1: ESP-IDF's note of the units; returns the mstatus to use. sp is the resumed task's afterwards.
 * Interrupts are off. This changes s0, s2 to s4 and s6 to s8, and relies on the caller, _interrupt_handler in ESP-IDF's vectors.S: after this call it
 * needs only s1 (mcause) and s5 (the interrupt threshold) and takes all other registers from the task's frame. */
    .global __wrap_rtos_int_exit
    .type __wrap_rtos_int_exit, @function
__wrap_rtos_int_exit:
    mv      s3, ra
    call    __real_rtos_int_exit
    mv      s2, a0
    csrr    t0, mhartid
    slli    t0, t0, 2
    la      t1, port_xSchedulerRunning
    add     t1, t1, t0
    lw      t1, 0(t1)
    beqz    t1, 9f
    la      t1, port_uxInterruptNesting
    add     t1, t1, t0
    lw      t1, 0(t1)
    bnez    t1, 9f              /* back into another interrupt: the units stay off */
    la      t1, pxCurrentTCBs
    add     t1, t1, t0
    lw      s4, 0(t1)           /* the task */
    la      s0, port_uxCoprocOwner
    slli    t1, t0, 1
    add     t1, t1, t0
    add     s0, s0, t1          /* the owners of this core's three units: FPU, hardware loop, PIE */

    lw      t1, FPU_COPROC_IDX * 4(s0)
    bne     t1, s4, 1f
    li      t1, MSTATUS_FPU_ON
    or      s2, s2, t1
1:  lw      t1, PIE_COPROC_IDX * 4(s0)
    bne     t1, s4, 2f
    csrwi   PIE_STATE, 1

    /* Inside a loop? Only when the state says that the loop registers are this task's: otherwise they still hold those of the
     * task before. That matters beyond the time lost: pxPortGetCoprocArea is in flash, and the cache is off while the task that
     * waits for a flash operation of the other core is interrupted. */
2:  csrr    t1, HWLP_STATE
    andi    t1, t1, 3
    addi    t1, t1, -HWLP_DIRTY
    bnez    t1, 9f
    csrr    t1, LOOP0_COUNT
    csrr    t2, LOOP1_COUNT
    or      t1, t1, t2
    beqz    t1, 9f              /* not inside a loop: ESP-IDF's way, the next trap brings the registers */
    mv      a0, s4
    li      a1, 0
    li      a2, PIE_COPROC_IDX
    call    pxPortGetCoprocArea
    lw      s6, RV_COPROC_ENABLE(a0)    /* the units that the task has used so far */
    mv      s7, s1
    andi    t1, s6, 1 << PIE_COPROC_IDX
    beqz    t1, 3f
    lw      t1, PIE_COPROC_IDX * 4(s0)
    beq     t1, s4, 3f
    mv      s8, s0              /* ESP-IDF's routine uses s0 and s1 */
    call    rtos_save_pie_coproc
    mv      s0, s8
3:  andi    t1, s6, 1 << FPU_COPROC_IDX
    beqz    t1, 4f
    lw      t1, FPU_COPROC_IDX * 4(s0)
    beq     t1, s4, 4f
    call    rtos_save_fpu_coproc
    li      t1, MSTATUS_FPU_ON
    or      s2, s2, t1
4:  mv      s1, s7
9:  mv      a0, s2
    mv      ra, s3
    ret
    .size __wrap_rtos_int_exit, .-__wrap_rtos_int_exit

    .global __wrap__panic_handler
    .type __wrap__panic_handler, @function
    .balign 4
__wrap__panic_handler:
    addi    sp, sp, -16
    sw      t0, 0(sp)
    sw      t1, 4(sp)
    csrr    t0, mcause
    bltz    t0, 9f              /* an interrupt */
    slli    t0, t0, 20          /* the low 12 bits are the reason */
    srli    t0, t0, 20
    li      t1, ILLEGAL_INSTRUCTION
    bne     t0, t1, 9f
    csrr    t0, HWLP_STATE
    andi    t0, t0, 3
    beqz    t0, 9f
    /* Two nested loops may end at the same instruction. The chip then counts loop 1 only in the last turn of loop 0, so loop 1
     * gets a turn back only when loop 0 is at 0 now. */
    csrr    t0, mepc
    csrr    t1, LOOP0_END
    bne     t0, t1, 1f
    csrr    t1, LOOP0_COUNT
    addi    t1, t1, 1
    csrw    LOOP0_COUNT, t1
    addi    t1, t1, -1
    bnez    t1, 9f
1:  csrr    t1, LOOP1_END
    bne     t0, t1, 9f
    csrr    t1, LOOP1_COUNT
    addi    t1, t1, 1
    csrw    LOOP1_COUNT, t1
9:  lw      t0, 0(sp)
    lw      t1, 4(sp)
    addi    sp, sp, 16
    j       __real__panic_handler
    .size __wrap__panic_handler, .-__wrap__panic_handler

#endif
