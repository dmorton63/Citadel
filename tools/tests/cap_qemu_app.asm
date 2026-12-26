bits 64

section .text
global _citadel_app_entry
_citadel_app_entry:
    mov eax, 42
    ret

section .data
    db 0x12, 0x34, 0x56, 0x78

section .bss
    resb 64

section .note.GNU-stack noalloc noexec nowrite progbits
