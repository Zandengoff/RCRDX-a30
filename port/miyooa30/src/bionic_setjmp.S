/* bionic_setjmp.S -- setjmp/longjmp/sigsetjmp/siglongjmp for the game's code.
 *
 * Why not glibc's: the engine is Android armeabi-v7a and expects bionic's
 * jmp_buf (256 bytes).  We do not care which libc's setjmp saves the floating
 * point state, but the engine's softfp frames rely on d8-d15 being preserved
 * across a longjmp (AAPCS makes them callee-saved), and a setjmp that dropped
 * them would silently corrupt floating-point state in the frame it returns
 * to.  Saving them explicitly is cheap and safe on the A30's Cortex-A7.
 *
 * Layout (only these routines read it; bionic's jmp_buf is 256 bytes):
 *   [0]      magic
 *   [4..44]  r4-r11, sp, lr        (10 words)
 *   [48..]   d8-d15                (8 doublewords)
 *   [112]    fpscr
 *
 * The exported names are rcr_b_* (a30.h); the import table maps bionic's
 * setjmp/longjmp/sigsetjmp/siglongjmp to them.  MIT.
 */
    .syntax unified
    .arch armv7-a
    .fpu neon

    .macro FUNC name
    .section .text.\name, "ax", %progbits
    .global \name
    .type \name, %function
    .align 2
\name:
    .endm

    .set JB_MAGIC, 0x4a4d5042      @ 'JMPB'

FUNC rcr_b_setjmp
    ldr     r1, =JB_MAGIC
    str     r1, [r0]
    add     r1, r0, #4
    stmia   r1, {r4-r11, sp, lr}
    add     r1, r0, #48
    vstmia  r1, {d8-d15}
    vmrs    r2, fpscr
    str     r2, [r0, #112]
    mov     r0, #0
    bx      lr
    .ltorg

FUNC rcr_b_longjmp
    add     r2, r0, #48
    vldmia  r2, {d8-d15}
    ldr     r2, [r0, #112]
    vmsr    fpscr, r2
    add     r2, r0, #4
    ldmia   r2, {r4-r11, sp, lr}
    movs    r0, r1
    moveq   r0, #1                  @ longjmp(env, 0) returns 1
    bx      lr

@ sigsetjmp(env, savemask): no signal masks exist here, so it is setjmp.
FUNC rcr_b_sigsetjmp
    b       rcr_b_setjmp

FUNC rcr_b_siglongjmp
    b       rcr_b_longjmp

@ The routines above use only the stack and registers; they need no executable
@ stack.  (Without this the linker warns for the whole host program.)
    .section .note.GNU-stack, "", %progbits

.section .note.GNU-stack,"",%progbits
