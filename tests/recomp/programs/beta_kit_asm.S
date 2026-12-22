# SPDX-License-Identifier: GPL-3.0-or-later
  .text
  .macro FUNC name
  .globl \name
  .type \name, @function
  .p2align 4
\name:
  .cfi_startproc
  .endm
  .macro END name
  .cfi_endproc
  .size \name, . - \name
  .endm

FUNC kit_setjmp
  movq (%rsp), %rax
  movq %rax, 0(%rdi)
  leaq 8(%rsp), %rax
  movq %rax, 8(%rdi)
  movq %rbx, 16(%rdi)
  movq %rbp, 24(%rdi)
  movq %r12, 32(%rdi)
  movq %r13, 40(%rdi)
  movq %r14, 48(%rdi)
  movq %r15, 56(%rdi)
  xorl %eax, %eax
  ret
END kit_setjmp

FUNC kit_longjmp
  movl %esi, %eax
  movq 16(%rdi), %rbx
  movq 24(%rdi), %rbp
  movq 32(%rdi), %r12
  movq 40(%rdi), %r13
  movq 48(%rdi), %r14
  movq 56(%rdi), %r15
  movq 8(%rdi), %rsp
  jmpq *0(%rdi)
END kit_longjmp

FUNC kit_switch
  pushq %rbx
  pushq %rbp
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  movq %rsp, (%rdi)
  movq %rsi, %rsp
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %rbp
  popq %rbx
  ret
END kit_switch
  .section .note.GNU-stack,"",@progbits
