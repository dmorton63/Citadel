bits 64
default rel

section .bss
align 8
smoke_kernel_rsp: resq 1

section .text
extern isr_common_stub

global QKRing3SmokeEnter
QKRing3SmokeEnter:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [smoke_kernel_rsp], rsp
    push qword 0x23
    push qword 0x402ff0
    push qword 2
    push qword 0x1b
    push qword 0x400000
    iretq

global QKRing3SmokeSyscall
QKRing3SmokeSyscall:
    push qword 0
    push qword 128
    jmp isr_common_stub

global QKRing3SmokeExit
QKRing3SmokeExit:
    cld
    cmp qword [smoke_kernel_rsp], 0
    je .bad_frame
    cmp qword [rsp], 0x400000 + (QKRing3SmokeAfterExit - QKRing3SmokeCode)
    jne .bad_frame
    cmp qword [rsp + 8], 0x1b
    jne .bad_frame
    mov rax, rbx
    mov rsp, [smoke_kernel_rsp]
    mov qword [smoke_kernel_rsp], 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret
.bad_frame:
    push qword 0
    push qword 129
    jmp isr_common_stub

global QKRing3SmokeCode
global QKRing3SmokeAfterFirst
global QKRing3SmokeAfterSecond
global QKRing3SmokeAfterThird
global QKRing3SmokeCodeEnd
QKRing3SmokeCode:
    mov rbx, 0x1234
    mov rbp, 0x5678
    mov rdi, 0x1111
    mov rsi, 0x2222
    mov qword [rsp], 0x3344
    std
    mov eax, 0x101
    int 0x80
QKRing3SmokeAfterFirst:
    cmp rax, -6
    jne smoke_probe_fail
    cmp rbx, 0x1234
    jne smoke_probe_fail
    cmp rbp, 0x5678
    jne smoke_probe_fail
    cmp rdi, 0x1111
    jne smoke_probe_fail
    cmp rsi, 0x2222
    jne smoke_probe_fail
    cmp qword [rsp], 0x3344
    jne smoke_probe_fail
    pushfq
    pop rax
    test eax, 0x400
    jz smoke_probe_fail
    cld
    mov eax, 0xffff
    int 0x80
QKRing3SmokeAfterSecond:
    cmp rax, -3
    jne smoke_probe_fail
    mov rax, 0x0707
    xor rdi, rdi
    xor rsi, rsi
    xor rdx, rdx
    mov rcx, 1
    int 0x80
QKRing3SmokeAfterThird:
    cmp rax, -14
    jne smoke_probe_fail
    xor ebx, ebx
    jmp smoke_probe_exit
smoke_probe_fail:
    mov ebx, 1
smoke_probe_exit:
    int 0x81
QKRing3SmokeAfterExit:
    ud2
QKRing3SmokeCodeEnd:

section .note.GNU-stack noalloc noexec nowrite progbits
