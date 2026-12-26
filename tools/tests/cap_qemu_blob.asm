bits 64
section .rodata
global QKCapSmokePackage
global QKCapSmokePackageEnd
QKCapSmokePackage:
    incbin "cap_qemu_app.cap"
QKCapSmokePackageEnd:

section .note.GNU-stack noalloc noexec nowrite progbits
