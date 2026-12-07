/* SPDX-License-Identifier: GPL-2.0-or-later */
.text
#ifdef __aarch64__
.p2align 4
.global gr2_fiber_swap
.hidden gr2_fiber_swap
.type gr2_fiber_swap, %function
.global gr2_fiber_trampoline
.hidden gr2_fiber_trampoline
.type gr2_fiber_trampoline, %function
gr2_fiber_swap:
    sub sp, sp, #176
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mrs x9, fpcr
    mrs x10, fpsr
    stp x9, x10, [sp, #160]
    mov x9, sp
    str x9, [x0]
    mov sp, x1
    ldp x19, x20, [sp, #0]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    ldp x9, x10, [sp, #160]
    msr fpcr, x9
    msr fpsr, x10
    add sp, sp, #176
    ret
.size gr2_fiber_swap, .-gr2_fiber_swap
gr2_fiber_trampoline:
    mov x0, x19
    blr x20
    brk #1
.size gr2_fiber_trampoline, .-gr2_fiber_trampoline
#elif defined(__x86_64__)
.p2align 2
.global gr2_fiber_swap
.global gr2_fiber_trampoline
gr2_fiber_swap:
    push %rbp
    push %rbx
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, (%rdi)
    mov %rsi, %rsp
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbx
    pop %rbp
    ret
gr2_fiber_trampoline:
    mov %r12, %rdi
    sub $8, %rsp
    call *%r13
    ud2
#else
#error Unsupported native fiber target
#endif
.section .note.GNU-stack,"",%progbits
