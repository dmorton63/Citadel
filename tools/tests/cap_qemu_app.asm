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
    cmp dword [rax + 5], 0x6e656469
    jne .check_network_mode
    cmp dword [rax + 9], 0x79746974
    jne .fail
    cmp byte [rax + 13], 0
    jne .fail
    mov eax, 0x0101
    int 0x80
    ret
.check_network_mode:
    cmp dword [rax + 5], 0x7274656e
    jne .standard_mode
    cmp dword [rax + 9], 0x00766365
    je .network_mode
.standard_mode:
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
.network_mode:
    cmp byte [rax + 4], '='
    jne .fail
    mov dword [rel net_address], 0x0202000a
    mov word [rel net_address + 4], 7000
    mov byte [rel net_request], 'Q'
    mov eax, 0x0701
    xor edi, edi
    mov esi, 2
    xor edx, edx
    lea rcx, [rel net_handle]
    int 0x80
    test rax, rax
    jne .fail

    mov eax, 0x0702
    mov rdi, [rel net_handle]
    lea rsi, [rel net_address]
    mov edx, 6
    int 0x80
    test rax, rax
    jne .fail

    mov eax, 0x0706
    mov rdi, [rel net_handle]
    lea rsi, [rel net_request]
    mov edx, 1
    xor ecx, ecx
    xor r8d, r8d
    int 0x80
    cmp rax, 1
    jne .fail

    mov r12d, 10000000
.receive:
    mov eax, 0x0707
    mov rdi, [rel net_handle]
    lea rsi, [rel net_payload]
    mov edx, 3
    mov ecx, 1
    lea r8, [rel net_metadata]
    int 0x80
    test rax, rax
    jz .receive_again
    cmp rax, -9
    je .receive_again
    cmp rax, 3
    jne .fail
    cmp word [rel net_payload], 0x4548
    jne .fail
    cmp byte [rel net_payload + 2], 'L'
    jne .fail
    cmp qword [rel net_metadata], 3
    jne .fail
    cmp dword [rel net_metadata + 8], 0x0202000a
    jne .fail
    cmp word [rel net_metadata + 12], 7000
    jne .fail
    cmp byte [rel net_metadata + 14], 1
    jne .fail
    cmp byte [rel net_metadata + 15], 0
    jne .fail
    mov eax, 43
    ret
.receive_again:
    pause
    dec r12d
    jnz .receive
    jmp .fail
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
net_handle:
    resq 1
net_metadata:
    resb 16
net_payload:
    resb 3
net_address:
    resb 6
net_request:
    resb 1

section .note.GNU-stack noalloc noexec nowrite progbits
