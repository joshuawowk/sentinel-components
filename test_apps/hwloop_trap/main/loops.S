/* Loops of 1000 turns each that count their own turns. The hardware loop's last instruction is a float add, a vector add or a
 * plain one. Every instruction has 4 bytes: a hardware loop needs at least 8 of them. */
    .option norvc
    .macro FN name
    .section .iram1.\name, "ax"
    .balign 16
    .global \name
    .type \name, @function
\name:
    .endm
    .macro EIGHT
    .rept 8
    addi    a5, a5, 1
    .endr
    .endm

/* int loop_float(int turns): the sum of as many ones */
FN loop_float
    li      a5, 1
    fmv.w.x fa0, zero
    fcvt.s.w fa1, a5
    esp.lp.setup 0, a0, 1f
    EIGHT
1:  fadd.s  fa0, fa0, fa1
    fcvt.w.s a0, fa0
    ret

/* the same with loop 1 of the two */
FN loop_float1
    li      a5, 1
    fmv.w.x fa0, zero
    fcvt.s.w fa1, a5
    esp.lp.setup 1, a0, 1f
    EIGHT
1:  fadd.s  fa0, fa0, fa1
    fcvt.w.s a0, fa0
    ret

/* the same with a branch: right in any case */
FN loop_float_branch
    li      a5, 1
    fmv.w.x fa0, zero
    fcvt.s.w fa1, a5
1:  EIGHT
    fadd.s  fa0, fa0, fa1
    addi    a0, a0, -1
    bnez    a0, 1b
    fcvt.w.s a0, fa0
    ret

/* int loop_vector(int turns, const int32_t ones[4], int32_t out[4]): vector add last; a1 and a2 on 16 bytes */
FN loop_vector
    esp.vld.128.ip q1, a1, 0
    esp.zero.q q0
    esp.lp.setup 0, a0, 1f
    EIGHT
1:  esp.vadd.s32 q0, q0, q1
    esp.vst.128.ip q0, a2, 0
    lw      a0, 0(a2)
    ret

/* the same with a plain instruction last: right in any case */
FN loop_vector_nop
    esp.vld.128.ip q1, a1, 0
    esp.zero.q q0
    esp.lp.setup 0, a0, 1f
    EIGHT
    esp.vadd.s32 q0, q0, q1
1:  nop
    esp.vst.128.ip q0, a2, 0
    lw      a0, 0(a2)
    ret

/* the other task's use of both units */
FN touch_units
    esp.zero.q q0
    esp.zero.q q1
    fmv.w.x fa0, zero
    fmv.w.x fa1, zero
    ret
