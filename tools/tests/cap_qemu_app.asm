bits 64
default rel

section .text
global _citadel_app_entry
_citadel_app_entry:
    mov rax, rsp
    and eax, 15
    cmp eax, 8
    jne .fail
    cmp dword [rdi], 2
    je .guard_fault
    cmp dword [rdi], 1
    jne .fail
    mov rax, [rdi + 8]
    cmp qword [rax + 8], 0
    jne .fail
    mov rax, [rax]
    cmp dword [rax], 0x2d706163
    jne .fail
    cmp dword [rax + 4], 0x6b6f6d73
    jne .fail
    cmp word [rax + 8], 0x65
    jne .fail
    cmp dword [rdi + 16], 1
    jne .fail
    mov rax, [rdi + 24]
    cmp qword [rax + 8], 0
    jne .fail
    mov rax, [rax]
    cmp dword [rax], 0x45444f4d
    jne .fail
    cmp dword [rax + 4], 0x7365743d
    jne .fail
    cmp word [rax + 8], 0x74
    jne .fail
    mov rax, [rdi + 32]
    cmp word [rax], 0x2f
    jne .fail
    cmp qword [rdi + 40], 0
    jne .fail
    cmp qword [rdi + 48], 0
    jne .fail
    cmp qword [rdi + 56], 0
    jne .fail
    cmp qword [rdi + 64], 0
    jne .fail
    cmp dword [rel app_data], 0x78563412
    jne .fail
    cmp qword [rel app_bss], 0
    jne .fail
    mov qword [rel app_bss], 0x1234
    cmp qword [rel app_bss], 0x1234
    jne .fail
    mov qword [rel app_bss], 0
    mov eax, 42
    ret
.fail:
    mov eax, -1
    ret
.guard_fault:
    mov eax, 0x407fff
    lea r10, [rel .guard_fault_write]
.guard_fault_write:
    mov byte [rax], 0
    ud2

section .data
app_data:
    db 0x12, 0x34, 0x56, 0x78

section .bss
app_bss:
    resb 64

section .note.GNU-stack noalloc noexec nowrite progbits
