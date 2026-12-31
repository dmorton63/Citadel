bits 64
default rel

section .bss
align 8
cap_smoke_kernel_rsp: resq 1

section .text
extern isr_common_stub

global QKCapSmokeEnter
QKCapSmokeEnter:
    mov ecx, 2
    jmp QKCapSmokeEnterWithFlags

global QKCapSmokeEnterWithInterrupts
QKCapSmokeEnterWithInterrupts:
    mov ecx, 0x202

QKCapSmokeEnterWithFlags:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [cap_smoke_kernel_rsp], rsp
    mov rax, rdi
    mov rdi, rdx
    push qword 0x23
    push rsi
    push rcx
    push qword 0x1b
    push rax
    iretq

global QKCapSmokeSyscall
QKCapSmokeSyscall:
    push qword 0
    push qword 128
    jmp isr_common_stub

global QKCapSmokeExit
QKCapSmokeExit:
    cld
    ; These addresses match the diagnostic trampoline and stack in QKBootCapSmoke.cpp.
    cmp qword [cap_smoke_kernel_rsp], 0
    je .bad_frame
    cmp qword [rsp], 0x405002
    jne .bad_frame
    cmp qword [rsp + 8], 0x1b
    jne .bad_frame
    cmp qword [rsp + 24], 0x408ff0
    jne .bad_frame
    cmp qword [rsp + 32], 0x23
    jne .bad_frame
    mov rsp, [cap_smoke_kernel_rsp]
    mov qword [cap_smoke_kernel_rsp], 0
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

global QKCapSmokeTrampoline
global QKCapSmokeTrampolineEnd
QKCapSmokeTrampoline:
    int 0x81
    ud2
QKCapSmokeTrampolineEnd:

section .note.GNU-stack noalloc noexec nowrite progbits
