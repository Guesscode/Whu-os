OUTPUT_ARCH("loongarch")
ENTRY(_entry)
PHDRS { text PT_LOAD FLAGS(5); rodata PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); }
SECTIONS {
  . = 0x9000000000200000;
  .text : AT(0x200000) {
    KEEP(*(.text.entry))
    *(.text .text.*)
    . = ALIGN(4096);
    _trampoline = .;
    *(trampsec)
    . = ALIGN(4096);
    ASSERT(. - _trampoline == 4096, "trampoline exceeds one page");
    etext = .;
  } :text
  .rodata : AT(ADDR(.rodata)-0x9000000000000000) { *(.rodata .rodata.* .srodata .srodata.*) } :rodata
  . = ALIGN(4096);
  .data : AT(ADDR(.data)-0x9000000000000000) { *(.data .data.* .sdata .sdata.* .got .got.*) } :data
  .bss.stack (NOLOAD) : AT(ADDR(.bss.stack)-0x9000000000000000) { . = ALIGN(4096); *(.bss.stack) } :data
  .bss (NOLOAD) : AT(ADDR(.bss)-0x9000000000000000) {
    . = ALIGN(8); bss_start = .;
    *(.sbss .sbss.* .bss .bss.* COMMON)
    . = ALIGN(8); bss_end = .;
  } :data
  end = .;
  /DISCARD/ : { *(.note.gnu.build-id) *(.comment) *(.eh_frame) }
  .init_array : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) }
  ASSERT(SIZEOF(.init_array) == 0, "C kernel has no constructor runtime")
}
