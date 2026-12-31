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

/* int loop_flw(int turns, const float *one): a float load last; counts its turns without the FPU */
FN loop_flw
    li      a5, 0
    esp.lp.setup 0, a0, 1f
    EIGHT
1:  flw     fa0, 0(a1)
    srli    a0, a5, 3
    ret

/* int cold_...(int outer, int inner, int off_at, const void *data): two loops, or one, whose last instruction finds its unit switched
 * off in turn off_at (counted from 1 over all turns; 0: never). Returns the turns: the outer loop's << 16 | the inner loop's.
 * a3 on 16 bytes. Interrupts masked, so nothing but this trap comes in between. */
    .macro VECTOR_OFF           /* t0: 0 in the turn wanted, otherwise not 0 */
    snez    t0, t0
    csrw    0x7F2, t0
    nop
    nop
    .endm
    .macro FPU_OFF
    seqz    t0, t0
    neg     t0, t0
    and     t0, t0, t1
    csrc    mstatus, t0
    .endm
    .macro COLD name, loops, off, last:vararg
FN cold_\name\()_\loops
    esp.zero.q q0               /* the units are this task's */
    esp.zero.q q1
    fmv.w.x fa0, zero
    fmv.w.x fa1, zero
    li      t1, 0x6000
    li      a5, 0
    li      a6, 0
    .ifc \loops, nested         /* both end at the same instruction */
    esp.lp.setup 1, a0, 9f
    addi    a6, a6, 1
    nop
    esp.lp.setup 0, a1, 9f
    .else
    esp.lp.setup \loops, a1, 9f
    .endif
    addi    a5, a5, 1
    xor     t0, a5, a2
    nop
    \off
    nop
9:  \last
    slli    a0, a6, 16
    or      a0, a0, a5
    ret
    .endm
    .macro COLD3 name, off, last:vararg
    COLD \name, 0, \off, \last
    COLD \name, 1, \off, \last
    COLD \name, nested, \off, \last
    .endm
    COLD3 plain, VECTOR_OFF, addi a4, a4, 1
    COLD3 vector, VECTOR_OFF, esp.vadd.s32 q0, q0, q1
    COLD3 float, FPU_OFF, fadd.s fa0, fa0, fa1
    COLD3 flw, FPU_OFF, flw fa0, 0(a3)
