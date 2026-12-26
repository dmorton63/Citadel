OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_citadel_app_entry)

PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x1000;
    .text : { *(.text) } :text
    . = 0x3000;
    .data : { *(.data) } :data
    .bss : { *(.bss) } :data
    /DISCARD/ : { *(.dynsym .dynstr .hash .gnu.hash .dynamic .note* .eh_frame*) }
}
