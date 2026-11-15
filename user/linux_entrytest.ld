ENTRY(_start)
PHDRS {
  text PT_LOAD FILEHDR PHDRS FLAGS(5);
  data PT_LOAD FLAGS(6);
  spare PT_NULL;
}
SECTIONS {
  . = 0x10000 + SIZEOF_HEADERS;
  .interp : { KEEP(*(.interp)) } :text
  .text : { *(.text .text.*) } :text
  .rodata : { *(.rodata .rodata.* .srodata .srodata.*) } :text
  . = ALIGN(4096);
  .data : { *(.data .data.* .sdata .sdata.* .got .got.*) } :data
  .bss (NOLOAD) : { *(.bss .bss.* .sbss .sbss.*) *(COMMON) } :data
  /DISCARD/ : { *(.comment .note* .eh_frame* .riscv.attributes) }
}
