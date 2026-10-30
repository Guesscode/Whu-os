OUTPUT_ARCH(riscv)
ENTRY(_start)
PHDRS {
  interp PT_INTERP;
  text PT_LOAD FILEHDR PHDRS FLAGS(7);
  dynamic PT_DYNAMIC FLAGS(6);
}
SECTIONS {
  . = SIZEOF_HEADERS;
  .interp : { *(.interp) } :text :interp
  .text : { *(.text*) } :text
  .dynsym : { *(.dynsym) } :text
  .dynstr : { *(.dynstr) } :text
  .hash : { *(.hash) } :text
  .gnu.hash : { *(.gnu.hash) } :text
  .dynamic : { *(.dynamic) } :text :dynamic
}
