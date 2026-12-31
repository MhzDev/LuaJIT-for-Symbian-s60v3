ENTRY(_E32Startup)
SECTIONS {
  . = 0x8000;
  Image$$ER_RO$$Base = .;
  .text : {
    KEEP(*(.emb_text))
    *(.text .text.*)
    *(.plt)
    *(.got .got.*)
    *(.rodata .rodata.*)
  }
  .ARM.exidx : {
    PROVIDE(".ARM.exidx$$Base" = .);
    KEEP(*(.ARM.exidx*))
    PROVIDE(".ARM.exidx$$Limit" = .);
  }
  .ARM.extab : { KEEP(*(.ARM.extab*)) }
  Image$$ER_RO$$Limit = .;

  . = 0x400000;
  .init_array : {
    PROVIDE("SHT$$INIT_ARRAY$$Base" = .);
    KEEP(*(.init_array*))
    PROVIDE("SHT$$INIT_ARRAY$$Limit" = .);
  }
  .data : { *(.data .data.*) }
  .bss  : { *(.bss .bss.* COMMON) }
}
