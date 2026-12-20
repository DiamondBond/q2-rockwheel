/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 RockWheel
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/

/* Tape's passes for ARM (tape.c), each the same to the bit as its C there:
 * the same sums of the same products, the same shifts and clamps. Cycles
 * are the ARM7TDMI's with every access a cache hit, as the iPod Video's
 * figures for J81's C have them (J81TM): that took 530 a stereo frame for a
 * tape. */

#include "rbcodecconfig.h"

#if !defined(CPU_ARM_MICRO)
    .syntax unified
    .section .text, "ax", %progbits
    .align  2

/****************************************************************************
 * void tape_bump_arm(struct dsp_filter *f, int32_t * const buf[],
 *                    int count, unsigned int channels)
 *
 * The head bump's high-pass, as tape_biquad() makes it: b1 = -2*b0 and
 * b2 = b0 exactly. Its sum b0*x[i] + b1*x[i - 1] + b2*x[i - 2] is then
 * b0*(x[i] - 2*x[i - 1] + x[i - 2]), the same 64 bits on one multiply,
 * when the inner sum fits a word; when it doesn't, a sample takes the
 * five multiplies. The rest is
 * filter_process()'s for a shift of 4 (dsp_arm.S): the output the sum
 * shifted down by 28, the bits below it kept in frac and added on. 35
 * cycles a sample rather than 45.
 *
 * In the sample loop: r0 = buf[ch], r1 = samples left, r2-r4 = b0, a1, a2,
 * r5-r8 = the history's registers, r9 = frac, r10-r11 = the sum, r12 = the
 * inner sum, r14 = x[i]. Two samples a pass, the second with the history
 * registers the other way round, so that only x[i] is moved.
 ****************************************************************************/

    @ One sample: x[i] goes where x[i - 2] was, y[i] where y[i - 2] was
.macro TF_STEP x1, x2, y1, y2
    ldr     r14, [r0]               @ x[i]
    adds    r12, r14, \x2           @ x[i] + x[i - 2]
    subsvc  r12, r12, \x1          @ - x[i - 1], twice, each in a word
    subsvc  r12, r12, \x1          @
    bvs     .Ltf_slow\@             @
    smull   r10, r11, r2, r12       @ b0*(the inner sum)
.Ltf_back\@:
    smlal   r10, r11, r3, \y1       @ + a1*y[i - 1]
    smlal   r10, r11, r4, \y2       @ + a2*y[i - 2]
    mov     \x2, r14                @ x[i]
    mov     \y2, r11, lsl #4        @ y = sum >> 28: the upper part
    orr     \y2, \y2, r10, lsr #28  @ and the lower
    adds    r9, r9, r10, lsl #4     @ frac += the bits below y's
    adc     \y2, \y2, #0            @ y += the carry of that
    str     \y2, [r0], #4           @
    .pushsection .text, 1           @ out of the loop
.Ltf_slow\@:
    @ the five multiplies, with the coefficients as they are kept
    ldr     r12, [sp]               @ f
    smull   r10, r11, r2, r14       @ b0*x[i]
    ldr     r12, [r12, #4]          @ b1
    smlal   r10, r11, r12, \x1      @ + b1*x[i - 1]
    ldr     r12, [sp]               @
    ldr     r12, [r12, #8]          @ b2
    smlal   r10, r11, r12, \x2      @ + b2*x[i - 2]
    b       .Ltf_back\@             @
    .popsection
.endm

    @ A channel's samples, the history in r5-r8 as x1, x2, y1, y2
.macro TF_LOOP
    subs    r1, r1, #2              @ two samples or more?
    bmi     1f                      @
0:
    TF_STEP r5, r6, r7, r8     @ x[i] into r6, y[i] into r8
    TF_STEP r6, r5, r8, r7     @ and back again
    subs    r1, r1, #2              @
    bpl     0b                      @
1:
    cmn     r1, #1                  @ one more?
    bne     2f                      @
    TF_STEP r5, r6, r7, r8     @
    mov     r12, r5                 @ the history in order again
    mov     r5, r6                  @
    mov     r6, r12                 @
    mov     r12, r7                 @
    mov     r7, r8                  @
    mov     r8, r12                 @
2:
.endm

    .global tape_bump_arm
    .type   tape_bump_arm, %function
tape_bump_arm:
    @ r0 = f, r1 = buf, r2 = count, r3 = channels
    stmfd   sp!, { r4-r11, lr }     @
    sub     sp, sp, #20             @ [sp] = f, [sp, #4] = ch, [sp, #8] =
    str     r0, [sp]                @ buf, [sp, #12] = count, [sp, #16] =
    mov     r12, #0                 @ channels
    str     r12, [sp, #4]           @
    add     r12, sp, #8             @
    stmia   r12, { r1-r3 }          @
    cmp     r2, #0                  @
    ble     .Ltf_exit               @
    cmp     r3, #0                  @
    beq     .Ltf_exit               @
    mov     r1, #0                  @ ch
.Ltf_channel:
    ldr     r12, [sp]               @ f
    ldr     r2, [r12]               @ b0
    add     r3, r12, #12            @
    ldmia   r3, { r3, r4 }          @ a1, a2
    add     r14, r12, #0x14         @ history[0]
    add     r14, r14, r1, lsl #4    @ history[ch]
    ldmia   r14, { r5-r8 }          @ x1, x2, y1, y2
    add     r14, r12, #0x38         @ frac[0]
    ldr     r9, [r14, r1, lsl #2]   @ frac[ch]
    ldr     r14, [sp, #8]           @ buf
    ldr     r0, [r14, r1, lsl #2]   @ buf[ch]
    ldr     r1, [sp, #12]           @ count
    TF_LOOP
    ldr     r1, [sp, #4]            @ ch
    ldr     r12, [sp]               @ f
    add     r14, r12, #0x38         @
    str     r9, [r14, r1, lsl #2]   @ frac[ch]
    add     r14, r12, #0x14         @
    add     r14, r14, r1, lsl #4    @
    stmia   r14, { r5-r8 }          @ history[ch]
    add     r1, r1, #1              @
    str     r1, [sp, #4]            @
    ldr     r12, [sp, #16]          @ channels
    cmp     r1, r12                 @
    blo     .Ltf_channel            @
.Ltf_exit:
    add     sp, sp, #20             @
    ldmfd   sp!, { r4-r11, lr }     @
    bx      lr                      @
    .size   tape_bump_arm, .-tape_bump_arm
/****************************************************************************
 * unsigned int tape_read_arm(int32_t *x, int32_t *line,
 *                            const struct tape_run *runs, int nruns,
 *                            unsigned int w, int sh)
 *
 * tape_read() for sh 0 or 1: one channel's frames into the line, Q26, and
 * read back at the delay, linear between the two frames around it, into x
 * as Q28. Returns where the line goes on. The two frames are one load
 * where they don't wrap round the line's end, and t, under 2^16, is the
 * multiplier, which the ARM7 does in two cycles less than a full word.
 *
 * In the frame loop: r0 = x, r1 = line, r2 = w << 24 (it wraps by itself),
 * r3 = the read position, Q16 within the line's 2^24, r4 = its step a
 * frame, r5 = frames left in the run, r6 = t, r7-r12 scratch, r14 = the
 * next run; [sp] = the runs' end.
 ****************************************************************************/

.macro TR_LOOP sh
.Ltr_run\@:
    ldmia   r14!, { r3-r5 }         @ delay, ddelay, frames
    rsb     r3, r3, r2, lsr #8      @ (w << 16) - delay
    sub     r3, r3, r4              @ - ddelay: the first frame's read
    rsb     r4, r4, #0x10000        @ the step a frame
    cmp     r5, #0
    ble     .Ltr_next\@
.Ltr_frame\@:
    ldr     r7, [r0]                @ v
    mov     r8, r7, asr #(2 + \sh)  @ to Q26, in 28 bits?
    mov     r9, r7, asr #(29 + \sh) @
    teq     r9, r7, asr #31         @
    bne     .Ltr_sat\@              @
.Ltr_put\@:
    str     r8, [r1, r2, lsr #22]   @ line[w]
    add     r2, r2, #0x01000000     @ w + 1
    bic     r11, r3, #0xff000000    @ within the line
    add     r3, r3, r4              @
    mov     r12, r11, lsr #16       @ i1
    bic     r6, r11, #0x00ff0000    @ t
    cmp     r12, #254               @ i1 + 1 past the end?
    bhi     .Ltr_wrap\@             @
    add     r12, r1, r12, lsl #2    @
    ldmia   r12, { r7, r8 }         @ y1, y2
.Ltr_taps\@:
    sub     r9, r8, r7              @ y2 - y1
    smull   r10, r11, r9, r6        @ *t
    add     r7, r7, r10, lsr #16    @ v = y1 + (that >> 16)
    add     r7, r7, r11, lsl #16    @
    mov     r7, r7, lsl #2          @ Q28
    str     r7, [r0], #4            @
    subs    r5, r5, #1              @
    bne     .Ltr_frame\@            @
.Ltr_next\@:
    ldr     r12, [sp]               @ the runs' end
    cmp     r14, r12                @
    blo     .Ltr_run\@              @
    .pushsection .text, 1           @ out of the loop
.Ltr_sat\@:
    cmp     r7, #0                  @ clamped to 28 bits
    mvnge   r8, #0xf8000000         @ 2^27 - 1
    movlt   r8, #0xf8000000         @ -2^27
    b       .Ltr_put\@              @
.Ltr_wrap\@:
    ldr     r7, [r1, r12, lsl #2]   @ y1
    add     r12, r12, #1            @
    and     r12, r12, #0xff         @
    ldr     r8, [r1, r12, lsl #2]   @ y2
    b       .Ltr_taps\@             @
    .popsection
.endm

    .global tape_read_arm
    .type   tape_read_arm, %function
tape_read_arm:
    @ r0 = x, r1 = line, r2 = runs, r3 = nruns, [sp] = w, [sp, #4] = sh
    stmfd   sp!, { r4-r11, lr }     @ w now at [sp, #36], sh at [sp, #40]
    mov     r14, r2                 @ the next run
    add     r3, r3, r3, lsl #1      @
    add     r3, r2, r3, lsl #2      @ the runs' end, 12 bytes each
    ldr     r2, [sp, #36]           @
    mov     r2, r2, lsl #24         @ w << 24
    ldr     r12, [sp, #40]          @ sh
    sub     sp, sp, #4              @
    str     r3, [sp]                @
    cmp     r14, r3                 @
    bhs     .Ltr_exit               @
    cmp     r12, #0                 @
    bne     .Ltr_sh1                @
    TR_LOOP 0
    b       .Ltr_exit
.Ltr_sh1:
    TR_LOOP 1
.Ltr_exit:
    mov     r0, r2, lsr #24         @ w
    add     sp, sp, #4              @
    ldmfd   sp!, { r4-r11, lr }     @
    bx      lr                      @
    .size   tape_read_arm, .-tape_read_arm

/****************************************************************************
 * void tape_hiss_arm(int32_t *x, int32_t *end, struct tape_noise *nz,
 *                    const int32_t *k)
 * void tape_surface_arm(int32_t *x, int32_t *end, struct tape_noise *nz,
 *                       const int32_t *k)
 *
 * tape_hiss() and tape_surface_run(): one channel's noise, xorshift32
 * high-passed by one pole, at its level, into x up to end; a record's
 * through the de-emphasis' pole too. nz = { rng, h, n, l }, k = { hiss_a,
 * hiss_amp, surface_b }. Two samples a load and a store.
 ****************************************************************************/

    @ The next noise sample's high-pass into r3: r2 = rng, r3 = h, r4 = the
    @ last input, r5 = the coefficient; r7-r9 scratch
.macro TN_HISS
    eor     r2, r2, r2, lsl #13     @ xorshift32
    eor     r2, r2, r2, lsr #17     @
    eor     r2, r2, r2, lsl #5      @
    add     r9, r3, r2, asr #5      @ h + e
    sub     r9, r9, r4              @ - the last e
    mov     r4, r2, asr #5          @
    smull   r7, r8, r9, r5          @ *a
    mov     r3, r8, lsl #1          @ >> 31
    orr     r3, r3, r7, lsr #31     @
.endm

    @ A tape's hiss into the sample in \r: r6 = the level
.macro TN_ADD r
    TN_HISS
    smull   r7, r8, r3, r6          @ h*amp
    add     \r, \r, r8, lsl #1      @ x += that >> 31
    add     \r, \r, r7, lsr #31     @
.endm

    @ A record's surface noise into the sample in \r: r6 = the level, r11 =
    @ the de-emphasis' last output, r12 = its coefficient
.macro TN_SURF r
    TN_HISS
    smull   r7, r8, r3, r6          @ h*amp
    mov     r9, r8, lsl #1          @ v = that >> 31
    orr     r9, r9, r7, lsr #31     @
    sub     r9, r9, r11             @ v - l
    smull   r7, r8, r9, r12         @ *b
    add     r11, r11, r8, lsl #1    @ l += that >> 31
    add     r11, r11, r7, lsr #31   @
    add     \r, \r, r11             @ x += l
.endm

    .global tape_hiss_arm
    .type   tape_hiss_arm, %function
tape_hiss_arm:
    @ r0 = x, r1 = end, r2 = nz, r3 = k
    cmp     r0, r1                  @
    bxhs    lr                      @
    stmfd   sp!, { r4-r11, lr }     @
    ldmia   r3, { r5, r6 }          @ hiss_a, hiss_amp
    mov     r14, r2                 @
    ldmia   r14, { r2-r4 }          @ rng, h, n
    sub     r1, r1, #8              @ the last pair's start
    cmp     r0, r1                  @
    bhi     2f                      @
1:
    ldmia   r0, { r10, r11 }        @
    TN_ADD  r10
    TN_ADD  r11
    stmia   r0!, { r10, r11 }       @
    cmp     r0, r1                  @
    bls     1b                      @
2:
    add     r1, r1, #8              @ one more?
    cmp     r0, r1                  @
    bhs     3f                      @
    ldr     r10, [r0]               @
    TN_ADD  r10
    str     r10, [r0]               @
3:
    stmia   r14, { r2-r4 }          @
    ldmfd   sp!, { r4-r11, lr }     @
    bx      lr                      @
    .size   tape_hiss_arm, .-tape_hiss_arm

    .global tape_surface_arm
    .type   tape_surface_arm, %function
tape_surface_arm:
    @ r0 = x, r1 = end, r2 = nz, r3 = k
    cmp     r0, r1                  @
    bxhs    lr                      @
    stmfd   sp!, { r2, r4-r11, lr } @ nz at [sp]
    ldmia   r3, { r5, r6, r12 }     @ hiss_a, hiss_amp, surface_b
    ldmia   r2, { r2-r4, r11 }      @ rng, h, n, l
    sub     r1, r1, #8              @ the last pair's start
    cmp     r0, r1                  @
    bhi     2f                      @
1:
    ldmia   r0, { r10, r14 }        @
    TN_SURF r10
    TN_SURF r14
    stmia   r0!, { r10, r14 }       @
    cmp     r0, r1                  @
    bls     1b                      @
2:
    add     r1, r1, #8              @ one more?
    cmp     r0, r1                  @
    bhs     3f                      @
    ldr     r10, [r0]               @
    TN_SURF r10
    str     r10, [r0]               @
3:
    ldr     r7, [sp]                @ nz
    stmia   r7, { r2-r4, r11 }      @
    ldmfd   sp!, { r2, r4-r11, lr } @
    bx      lr                      @
    .size   tape_surface_arm, .-tape_surface_arm

/****************************************************************************
 * void tape_side_arm(int32_t *l, int32_t *r, int n, int32_t *k)
 *
 * tape_side(): a record's side over n frames of both channels, Q28. k =
 * { side_ha, side_hg, side_x, side_hp }, the last two its states.
 ****************************************************************************/

    .global tape_side_arm
    .type   tape_side_arm, %function
tape_side_arm:
    @ r0 = l, r1 = r, r2 = n, r3 = k
    cmp     r2, #0                  @
    bxle    lr                      @
    stmfd   sp!, { r4-r11, lr }     @
    ldmia   r3, { r5-r8 }           @ ha, hg, x, hp
1:
    ldr     r9, [r0]                @
    ldr     r10, [r1]               @
    mov     r9, r9, asr #1          @ a
    mov     r10, r10, asr #1        @ c
    sub     r14, r9, r10            @ a - c
    sub     r11, r14, r7            @ d = a - c - x
    mov     r7, r14                 @ x = a - c
    smull   r12, r14, r8, r5        @ hp*ha
    mov     r8, r14, lsl #1         @ >> 31
    orr     r8, r8, r12, lsr #31    @
    smull   r12, r14, r11, r6       @ + (d*hg >> 31)
    add     r8, r8, r14, lsl #1     @
    add     r8, r8, r12, lsr #31    @
    add     r9, r9, r10             @ a + c
    add     r10, r9, r8             @
    sub     r9, r9, r8              @
    str     r10, [r0], #4           @ l = a + c + hp
    str     r9, [r1], #4            @ r = a + c - hp
    subs    r2, r2, #1              @
    bne     1b                      @
    add     r3, r3, #8              @
    stmia   r3, { r7, r8 }          @ x, hp
    ldmfd   sp!, { r4-r11, lr }     @
    bx      lr                      @
    .size   tape_side_arm, .-tape_side_arm

/****************************************************************************
 * void tape_rumble_arm(struct dsp_filter *f, int32_t * const buf[],
 *                      int count, unsigned int channels)
 *
 * tape_rumble(): a record's rumble filter, y = a*(y + x - xp), a Q30 in
 * f->coefs[0], xp and y in each channel's history[0] and [2]. The sum is
 * taken in 32 bits when it fits, else the product is the sum of the three
 * products: the same 64 bits either way.
 ****************************************************************************/

    .global tape_rumble_arm
    .type   tape_rumble_arm, %function
tape_rumble_arm:
    @ r0 = f, r1 = buf, r2 = count, r3 = channels
    stmfd   sp!, { r4-r11, lr }     @
    cmp     r2, #0                  @
    ble     9f                      @
    cmp     r3, #0                  @
    beq     9f                      @
    mov     r7, r0                  @ f
    mov     r8, r1                  @ buf
    mov     r4, #0                  @ ch
    stmfd   sp!, { r2, r3 }         @ [sp] = count, [sp, #4] = channels
2:
    ldr     r2, [r7]                @ a
    add     r12, r7, #0x14          @
    add     r12, r12, r4, lsl #4    @ history[ch]
    ldr     r5, [r12]               @ xp
    ldr     r6, [r12, #8]           @ y
    ldr     r0, [r8, r4, lsl #2]    @ buf[ch]
    ldr     r1, [sp]                @ count
1:
    ldr     r14, [r0]               @ x
    adds    r12, r6, r14            @ y + x - xp, if it fits
    subsvc  r12, r12, r5            @
    bvs     5f                      @
    smull   r10, r11, r12, r2       @ *a
3:
    mov     r5, r14                 @ xp = x
    mov     r6, r11, lsl #2         @ y = that >> 30
    orr     r6, r6, r10, lsr #30    @
    str     r6, [r0], #4            @
    subs    r1, r1, #1              @
    bne     1b                      @
    add     r12, r7, #0x14          @
    add     r12, r12, r4, lsl #4    @
    str     r5, [r12]               @ history[ch][0] = xp
    str     r6, [r12, #8]           @ history[ch][2] = y
    add     r4, r4, #1              @
    ldr     r12, [sp, #4]           @ channels
    cmp     r4, r12                 @
    blo     2b                      @
    add     sp, sp, #8              @
9:
    ldmfd   sp!, { r4-r11, lr }     @
    bx      lr                      @
5:
    smull   r10, r11, r6, r2        @ y*a + x*a - xp*a
    smlal   r10, r11, r14, r2       @
    smull   r12, r9, r5, r2         @
    subs    r10, r10, r12           @
    sbc     r11, r11, r9            @
    b       3b                      @
    .size   tape_rumble_arm, .-tape_rumble_arm

/****************************************************************************
 * void tape_loss_arm(struct dsp_filter *f, int32_t * const buf[],
 *                    int count, unsigned int channels, const int32_t *k)
 *
 * tape_loss(): the loss' low-pass on the 15-bit b0, a1, a2 of k, with
 * f's states, b0's sum on one multiply as the bump's (b1 = 2*b0, b2 = b0),
 * the output the sum shifted down by 15 and the bits below it kept in
 * frac and added on. The coefficients are the multipliers, 16 bits.
 *
 * In the sample loop as tape_bump_arm's, r2-r4 = b0, a1, a2.
 ****************************************************************************/

    @ One sample, as TF_STEP
.macro TL_STEP x1, x2, y1, y2
    ldr     r14, [r0]               @ x[i]
    adds    r12, r14, \x2           @ x[i] + x[i - 2]
    addsvc  r12, r12, \x1           @ + x[i - 1], twice, each in a word
    addsvc  r12, r12, \x1           @
    bvs     .Ltl_slow\@             @
    smull   r10, r11, r12, r2       @ b0*(the inner sum)
.Ltl_back\@:
    smlal   r10, r11, \y1, r3       @ + a1*y[i - 1]
    smlal   r10, r11, \y2, r4       @ + a2*y[i - 2]
    mov     \x2, r14                @ x[i]
    mov     \y2, r11, lsl #17       @ y = sum >> 15: the upper part
    orr     \y2, \y2, r10, lsr #15  @ and the lower
    adds    r9, r9, r10, lsl #17    @ frac += the bits below y's
    adc     \y2, \y2, #0            @ y += the carry of that
    str     \y2, [r0], #4           @
    .pushsection .text, 1           @ out of the loop
.Ltl_slow\@:
    smull   r10, r11, r14, r2       @ b0 times each term in 64 bits
    smlal   r10, r11, \x2, r2       @
    smlal   r10, r11, \x1, r2       @
    smlal   r10, r11, \x1, r2       @
    b       .Ltl_back\@             @
    .popsection
.endm

    .global tape_loss_arm
    .type   tape_loss_arm, %function
tape_loss_arm:
    @ r0 = f, r1 = buf, r2 = count, r3 = channels, [sp] = k
    stmfd   sp!, { r4-r11, lr }     @
    sub     sp, sp, #20             @ [sp] = f, [sp, #4] = ch, [sp, #8] =
    str     r0, [sp]                @ buf, [sp, #12] = count, [sp, #16] =
    mov     r12, #0                 @ channels; k at [sp, #56]
    str     r12, [sp, #4]           @
    add     r12, sp, #8             @
    stmia   r12, { r1-r3 }          @
    cmp     r2, #0                  @
    ble     .Ltl_exit               @
    cmp     r3, #0                  @
    beq     .Ltl_exit               @
    mov     r1, #0                  @ ch
.Ltl_channel:
    ldr     r12, [sp, #56]          @ k
    ldmia   r12, { r2-r4 }          @ b0, a1, a2
    ldr     r12, [sp]               @ f
    add     r14, r12, #0x14         @ history[0]
    add     r14, r14, r1, lsl #4    @ history[ch]
    ldmia   r14, { r5-r8 }          @ x1, x2, y1, y2
    add     r14, r12, #0x38         @ frac[0]
    ldr     r9, [r14, r1, lsl #2]   @ frac[ch]
    ldr     r14, [sp, #8]           @ buf
    ldr     r0, [r14, r1, lsl #2]   @ buf[ch]
    ldr     r1, [sp, #12]           @ count
    subs    r1, r1, #2              @ two samples or more?
    bmi     1f                      @
0:
    TL_STEP r5, r6, r7, r8          @ x[i] into r6, y[i] into r8
    TL_STEP r6, r5, r8, r7          @ and back again
    subs    r1, r1, #2              @
    bpl     0b                      @
1:
    cmn     r1, #1                  @ one more?
    bne     2f                      @
    TL_STEP r5, r6, r7, r8          @
    mov     r12, r5                 @ the history in order again
    mov     r5, r6                  @
    mov     r6, r12                 @
    mov     r12, r7                 @
    mov     r7, r8                  @
    mov     r8, r12                 @
2:
    ldr     r1, [sp, #4]            @ ch
    ldr     r12, [sp]               @ f
    add     r14, r12, #0x38         @
    str     r9, [r14, r1, lsl #2]   @ frac[ch]
    add     r14, r12, #0x14         @
    add     r14, r14, r1, lsl #4    @
    stmia   r14, { r5-r8 }          @ history[ch]
    add     r1, r1, #1              @
    str     r1, [sp, #4]            @
    ldr     r12, [sp, #16]          @ channels
    cmp     r1, r12                 @
    blo     .Ltl_channel            @
.Ltl_exit:
    add     sp, sp, #20             @
    ldmfd   sp!, { r4-r11, lr }     @
    bx      lr                      @
    .size   tape_loss_arm, .-tape_loss_arm

/****************************************************************************
 * void tape_shape_arm(int32_t *x, int32_t *end, const int32_t *k, int sh)
 *
 * tape_shape() for sh 0 or 1: one channel's frames through the curve, x in
 * place, from Q28 back to the samples' format. k = { knee, width,
 * inv_width }; tape_curve[] from the literal pool. Four samples a load;
 * one is out of [-knee, knee] where it plus the knee is, unsigned, over
 * twice the knee: the loss' output is within 2^30 either way, so never
 * -2^31, whose |u| tape_shape() would take as under the knee. A sample
 * within it is the curve's own, so for sh 0 only those past the knee are
 * written back.
 *
 * In the loop: r0 = x, r1 = the last group's start, r2 = knee, r4-r7 the
 * samples, r8 = width, r9 = inv_width, r10 = tape_curve, r3 and r11-r12,
 * r14 scratch.
 ****************************************************************************/

    @ One sample in \r, \off bytes into the group, through the curve if it
    @ is past the knee: for sh 0 written back there, for 1 left in \r
.macro TS_ONE r, off, sh
    add     r12, \r, r2             @ u + knee, unsigned
    cmp     r12, r2, lsl #1         @ over 2*knee: past it
    bhi     .Lts_curve\@            @
.Lts_back\@:
    .pushsection .text, 1           @ out of the loop
.Lts_curve\@:
    eor     r11, \r, \r, asr #31    @
    sub     r11, r11, \r, asr #31   @ a = |u|
    sub     r11, r11, r2            @ a - knee
    smull   r12, r14, r9, r11       @ *inv_width, >> 32
    cmp     r14, #0x01000000        @ at most 4 (Q22)
    movhi   r14, #0x01000000        @
    mov     r12, r14, lsr #16       @ j
    add     r12, r10, r12, lsl #2   @
    ldmia   r12, { r11, r12 }       @ tape_curve[j], [j + 1]
    sub     r12, r12, r11           @
    mov     r14, r14, lsl #16       @
    mov     r14, r14, lsr #19       @ f, Q13
    mul     r3, r12, r14            @
    add     r11, r11, r3, asr #13   @ c, Q24
    smull   r12, r14, r8, r11       @ width*c
    mov     r12, r12, lsr #24       @ >> 24
    orr     r12, r12, r14, lsl #8   @
    add     r12, r12, r2            @ a = knee + that
    eor     r12, r12, \r, asr #31   @ u's sign
    sub     \r, r12, \r, asr #31    @
    .if \sh == 0
    str     \r, [r0, #\off]         @
    .endif
    b       .Lts_back\@             @
    .popsection
.endm

    @ The samples from r0 up to r1 + 16: groups of four, then one by one
.macro TS_LOOP sh
    cmp     r0, r1                  @ a whole group?
    bhi     .Lts_tail\@             @
.Lts_group\@:
    ldmia   r0, { r4-r7 }           @
    TS_ONE  r4, 0, \sh
    TS_ONE  r5, 4, \sh
    TS_ONE  r6, 8, \sh
    TS_ONE  r7, 12, \sh
    .if \sh
    mov     r4, r4, lsl #\sh        @
    mov     r5, r5, lsl #\sh        @
    mov     r6, r6, lsl #\sh        @
    mov     r7, r7, lsl #\sh        @
    stmia   r0!, { r4-r7 }          @
    .else
    add     r0, r0, #16             @
    .endif
    cmp     r0, r1                  @
    bls     .Lts_group\@            @
.Lts_tail\@:
    add     r1, r1, #16             @ the end
    cmp     r0, r1                  @
    bhs     .Lts_done               @
.Lts_one\@:
    ldr     r4, [r0]                @
    TS_ONE  r4, 0, \sh
    .if \sh
    mov     r4, r4, lsl #\sh        @
    str     r4, [r0]                @
    .endif
    add     r0, r0, #4              @
    cmp     r0, r1                  @
    blo     .Lts_one\@              @
    b       .Lts_done               @
.endm

    .global tape_shape_arm
    .type   tape_shape_arm, %function
tape_shape_arm:
    @ r0 = x, r1 = end, r2 = k, r3 = sh
    cmp     r0, r1                  @
    bxhs    lr                      @
    stmfd   sp!, { r4-r11, lr }     @
    add     r8, r2, #4              @
    ldmia   r8, { r8, r9 }          @ width, inv_width
    ldr     r2, [r2]                @ knee
    ldr     r10, .Lts_curve_addr    @
    sub     r1, r1, #16             @ the last group's start
    cmp     r3, #0                  @
    bne     .Lts_sh1                @
    TS_LOOP 0
.Lts_sh1:
    TS_LOOP 1
.Lts_done:
    ldmfd   sp!, { r4-r11, lr }     @
    bx      lr                      @
.Lts_curve_addr:
    .word   tape_curve
    .size   tape_shape_arm, .-tape_shape_arm

#endif /* !CPU_ARM_MICRO */
