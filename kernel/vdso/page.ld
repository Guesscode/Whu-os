PHDRS {
  image PT_LOAD FILEHDR PHDRS FLAGS(5);
  dynamic PT_DYNAMIC FLAGS(4);
}
SECTIONS {
  . = SIZEOF_HEADERS;
  .hash : { *(.hash) } :image
  .gnu.hash : { *(.gnu.hash) }
  .dynsym : { *(.dynsym) }
  .dynstr : { *(.dynstr) }
  .gnu.version : { *(.gnu.version) }
  .gnu.version_d : { *(.gnu.version_d) }
  .dynamic : { *(.dynamic) } :image :dynamic
  .text : { *(.text .text.*) } :image
  .rodata : { *(.rodata .rodata.*) }
  . = ALIGN(8);
  .clock_data : { HIDDEN(vdso_frequency = .); QUAD(0); } :image
  /DISCARD/ : { *(.comment .note* .eh_frame* .riscv.attributes .gnu.attributes) }
}
