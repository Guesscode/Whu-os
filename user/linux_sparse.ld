ENTRY(_start)

PHDRS
{
  text PT_LOAD FILEHDR PHDRS FLAGS(5);
  data PT_LOAD FLAGS(6);
  spare PT_NULL;
}

SECTIONS
{
  . = 0x120000000 + SIZEOF_HEADERS;
  .text : { *(.text .text.*) } :text
  .rodata : { *(.rodata .rodata.* .srodata .srodata.*) } :text
  . = 0x120200128;
  .data : { KEEP(*(.sparse_data)) *(.data .data.* .sdata .sdata.*) } :data
  .bss (NOLOAD) : { *(.bss .bss.* .sbss .sbss.*) *(COMMON) } :data
  _image_end = .;
  /* Keep the fixture's two LOADs and spare header identical on both targets;
     RISC-V build attributes describe the object ISA, not a runtime mapping. */
  /DISCARD/ : { *(.comment .note* .eh_frame* .riscv.attributes) }
}
