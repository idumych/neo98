// SPDX-License-Identifier: GPL-2.0-or-later
// tools/direct_bridge.S for Renku OS. The entry and the gate fragment are the
// same; what differs is the FS base of the host. Renku does not enable
// FSGSBASE, so neither RDFSBASE nor WRFSBASE is there, and none is needed:
// the kernel starts every signal handler with the thread's TLS in FS and
// sigreturn loads FS, GS, DS and ES from the signal context
// (arch_setup_signal_frame), so the handler is plain C++
// (neo98_direct_signal in tools/host_direct_cpu_renku.inc). Only the way back
// through a gate loads the host's null FS itself, which leaves its base to
// the processor (Intel clears it), and asks the kernel for the TLS base
// again with THREAD_SET_FS_BASE 0.
#include "direct_bridge.h"
.text
.p2align 4
.global neo98_direct_enter
.type neo98_direct_enter,@function
neo98_direct_enter:
    movq %rsp,DIRECT_HOST_SP(%rdi)
    movq %rbx,DIRECT_HOST_RBX(%rdi)
    movq %rbp,DIRECT_HOST_RBP(%rdi)
    movq %r12,DIRECT_HOST_R12(%rdi)
    movq %r13,DIRECT_HOST_R13(%rdi)
    movq %r14,DIRECT_HOST_R14(%rdi)
    movq %r15,DIRECT_HOST_R15(%rdi)
    movw %ds,DIRECT_HOST_DS(%rdi)
    movw %es,DIRECT_HOST_ES(%rdi)
    movw %fs,DIRECT_HOST_FSS(%rdi)
    movw %gs,DIRECT_HOST_GSS(%rdi)
    movw %ss,DIRECT_HOST_SS(%rdi)
    pushfq
    popq DIRECT_HOST_FLAGS(%rdi)
    fxsave64 DIRECT_HOST_FP(%rdi)
    movq %rdi,%r12
    movq %rdi,neo98_direct_active_frame(%rip)
    pushq 96(%r12)
    pushq 32(%r12)
    pushq 72(%r12)
    pushq 88(%r12)
    pushq 64(%r12)
    movw 80(%r12),%ax
    movw %ax,%es
    movw 104(%r12),%ax
    movw %ax,%ds
    movw 112(%r12),%ax
    movw %ax,%fs
    movw 120(%r12),%ax
    movw %ax,%gs
    fxrstor64 DIRECT_GUEST_FP(%r12)
    movl 0(%r12),%eax
    movl 8(%r12),%ecx
    movl 16(%r12),%edx
    movl 24(%r12),%ebx
    movl 40(%r12),%ebp
    movl 48(%r12),%esi
    movl 56(%r12),%edi
    iretq
.global neo98_direct_enter_end
neo98_direct_enter_end:
.size neo98_direct_enter,.-neo98_direct_enter

// Copied below 4 GiB as in direct_bridge.S.
.p2align 4
.global neo98_direct_gate_start
neo98_direct_gate_start:
    movq $1,DIRECT_EVENT(%r12)
    jmp 1f
.global neo98_direct_gate16_entry
neo98_direct_gate16_entry:
    movq $4,DIRECT_EVENT(%r12)
    movq %r11,DIRECT_EVENT+24(%r12)
1:
    movl %eax,0(%r12)
    movl %ecx,8(%r12)
    movl %edx,16(%r12)
    movl %ebx,24(%r12)
    movl %esp,32(%r12)
    movl %ebp,40(%r12)
    movl %esi,48(%r12)
    movl %edi,56(%r12)
    movq DIRECT_HOST_SP(%r12),%rsp
    pushfq
    popq 72(%r12)
    movw %es,80(%r12)
    movw %ss,96(%r12)
    movw %ds,104(%r12)
    movw %fs,112(%r12)
    movw %gs,120(%r12)
    fxsave64 DIRECT_GUEST_FP(%r12)
    .byte 0x48,0xb8
    .quad 0
    jmp *%rax
.global neo98_direct_gate_end
neo98_direct_gate_end:

// From the gate, and from a signal handler that ended a run (which has put
// the host's segments back already).
.global neo98_direct_finish
.type neo98_direct_finish,@function
neo98_direct_finish:
    pushq DIRECT_HOST_FLAGS(%r12)
    popfq
    movw DIRECT_HOST_DS(%r12),%ax
    movw %ax,%ds
    movw DIRECT_HOST_ES(%r12),%ax
    movw %ax,%es
    movw DIRECT_HOST_FSS(%r12),%ax
    movw %ax,%fs
    movw DIRECT_HOST_GSS(%r12),%ax
    movw %ax,%gs
    movw DIRECT_HOST_SS(%r12),%ax
    movw %ax,%ss
    fxrstor64 DIRECT_HOST_FP(%r12)
    movq DIRECT_HOST_SP(%r12),%rsp
    // _kern_generic_syscall("thread", THREAD_SET_FS_BASE, &zero, 8): the TLS
    // back in the FS base. It keeps RBX, RBP and R12-R15.
    subq $8,%rsp
    leaq .Lthread(%rip),%rdi
    movl $3,%esi
    leaq .Lzero(%rip),%rdx
    movl $8,%ecx
    call _kern_generic_syscall@PLT
    addq $8,%rsp
    movq DIRECT_HOST_RBX(%r12),%rbx
    movq DIRECT_HOST_RBP(%r12),%rbp
    movq DIRECT_HOST_R13(%r12),%r13
    movq DIRECT_HOST_R14(%r12),%r14
    movq DIRECT_HOST_R15(%r12),%r15
    movq DIRECT_HOST_R12(%r12),%r12
    movq $0,neo98_direct_active_frame(%rip)
    ret
.size neo98_direct_finish,.-neo98_direct_finish

.section .rodata
.p2align 3
.Lzero:
    .quad 0
.Lthread:
    .asciz "thread"
// Renku links a program like a shared object: hidden, so the PC-relative
// accesses above need no GOT.
.bss
.p2align 3
.hidden neo98_direct_active_frame
.hidden neo98_direct_active_tid
.global neo98_direct_active_frame
neo98_direct_active_frame:
    .quad 0
.global neo98_direct_active_tid
neo98_direct_active_tid:
    .quad 0
.section .note.GNU-stack,"",@progbits
