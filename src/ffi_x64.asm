; Windows x64 call bridge. Arguments are already converted to their native bit patterns.
; Integer and floating registers receive the same bits; the declared native type chooses one.
.code
bgt_invoke_native PROC FRAME
    push rbx
    .pushreg rbx
    push rsi
    .pushreg rsi
    push rdi
    .pushreg rdi
    sub rsp, 128
    .allocstack 128
    .endprolog
    mov r11, rcx
    mov rsi, rdx
    mov ebx, r8d
    mov rdi, r9
    mov eax, 4
copy_stack:
    cmp eax, ebx
    jae load_registers
    mov r10, [rsi + rax * 8]
    mov [rsp + rax * 8], r10
    inc eax
    jmp copy_stack
load_registers:
    mov rcx, [rsi]
    mov rdx, [rsi + 8]
    mov r8, [rsi + 16]
    mov r9, [rsi + 24]
    movq xmm0, rcx
    movq xmm1, rdx
    movq xmm2, r8
    movq xmm3, r9
    call r11
    movq qword ptr [rdi], xmm0
    add rsp, 128
    pop rdi
    pop rsi
    pop rbx
    ret
bgt_invoke_native ENDP
END
