OUTPUT_ARCH( "riscv" )
ENTRY( _entry_physical )
KVA_OFFSET = 0xffffffc000000000;
_entry_physical = _entry - KVA_OFFSET;

PHDRS { text PT_LOAD FLAGS(5); rodata PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); }
SECTIONS
{
  /*
   * OpenSBI owns the firmware area below 0x80200000.
   */
  . = KVA_OFFSET + 0x80200000;

  .text : AT(ADDR(.text) - KVA_OFFSET) {
    KEEP(*(.text.entry))
    *(.text .text.*)
    . = ALIGN(0x1000);
    _trampoline = .;
    *(trampsec)
    . = ALIGN(0x1000);
    ASSERT(. - _trampoline == 0x1000, "error: trampoline larger than one page");
    PROVIDE(etext = .);
  } :text

  .rodata : AT(ADDR(.rodata) - KVA_OFFSET) {
    . = ALIGN(16);
    *(.srodata .srodata.*) /* do not need to distinguish this from .rodata */
    . = ALIGN(16);
    *(.rodata .rodata.*)
    . = ALIGN(4096);
    PROVIDE(erodata = .);
  } :rodata

  .data : AT(ADDR(.data) - KVA_OFFSET) {
    . = ALIGN(16);
    *(.sdata .sdata.*) /* do not need to distinguish this from .data */
    . = ALIGN(16);
    *(.data .data.*)
  } :data

  .bss.stack (NOLOAD) : AT(ADDR(.bss.stack) - KVA_OFFSET) {
    . = ALIGN(16);
    *(.bss.stack)
  } :data

  .bss (NOLOAD) : AT(ADDR(.bss) - KVA_OFFSET) {
    . = ALIGN(8);
    PROVIDE(bss_start = .);
    . = ALIGN(16);
    *(.sbss .sbss.*) /* do not need to distinguish this from .bss */
    . = ALIGN(16);
    *(.bss .bss.*)
    . = ALIGN(8);
    PROVIDE(bss_end = .);
  } :data

  PROVIDE(end = .);
  .init_array : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) }
  ASSERT(SIZEOF(.init_array) == 0, "C kernel has no constructor runtime")
}
