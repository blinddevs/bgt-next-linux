// System V (x86-64) counterpart of src/ffi_x64.asm: the call bridge behind
// library.call(). The caller has already turned every argument into its native
// bit pattern; this side decides which slots go in integer registers, which in
// SSE registers and which on the stack, then makes the call.
//
// Frame layout, filled in by ffi_posix.cpp:
//   0   void    *function
//   8   uint64   integerRegisters[6]
//   56  uint64   vectorRegisters[8]
//   120 uint64   stackArguments[64]
//   632 uint64   stackCount
//   640 uint64  *integerResult
//   648 uint64  *vectorResult
	.text
	.globl	bgt_call_stub
	.type	bgt_call_stub, @function
bgt_call_stub:
	push	%rbp
	mov	%rsp, %rbp
	push	%rbx
	push	%r12
	push	%r13
	push	%r14
	push	%r15
	mov	%rdi, %r12		/* frame */

	/* push stack arguments in reverse order */
	mov	632(%r12), %rcx
	test	%rcx, %rcx
	jz	.Lregisters
	mov	%rcx, %r13
.Lstackloop:
	dec	%r13
	mov	120(%r12,%r13,8), %rax
	push	%rax
	test	%r13, %r13
	jnz	.Lstackloop

.Lregisters:
	/* keep the stack 16-byte aligned at the call */
	mov	632(%r12), %rax
	and	$1, %rax
	jz	.Laligned
	sub	$8, %rsp
.Laligned:
	movq	56(%r12), %xmm0
	movq	64(%r12), %xmm1
	movq	72(%r12), %xmm2
	movq	80(%r12), %xmm3
	movq	88(%r12), %xmm4
	movq	96(%r12), %xmm5
	movq	104(%r12), %xmm6
	movq	112(%r12), %xmm7

	mov	8(%r12), %rdi
	mov	16(%r12), %rsi
	mov	24(%r12), %rdx
	mov	32(%r12), %rcx
	mov	40(%r12), %r8
	mov	48(%r12), %r9

	mov	0(%r12), %rax
	call	*%rax

	mov	640(%r12), %rcx
	mov	%rax, (%rcx)
	mov	648(%r12), %rcx
	movq	%xmm0, (%rcx)

	lea	-40(%rbp), %rsp
	pop	%r15
	pop	%r14
	pop	%r13
	pop	%r12
	pop	%rbx
	pop	%rbp
	ret
	.size	bgt_call_stub, .-bgt_call_stub
	.section	.note.GNU-stack,"",@progbits
