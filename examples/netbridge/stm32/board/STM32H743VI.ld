/* Linker script for STM32H743VIT6: 2 MiB flash, whose last 128 KiB sector is
 * reserved for DeviceSecrets and FlashConfig, so this example must never be
 * flashed with a full-chip erase. AXI SRAM (512 KiB) holds .data/.bss/DMA/heap
 * because DMA on H7 cannot reach DTCM; DTCM (128 KiB, labelled CCMRAM for
 * continuity with the F407 image) holds lwIP's static pools, which the CPU alone
 * touches. ITCM is left free, and so are the D2 banks SRAM1/2/3 (288 KiB) and the
 * D3 bank SRAM4 (64 KiB) - the node needs no more RAM than AXI gives it, so the
 * image does not map them and board_free_dram() counts them as spare. */

ENTRY(Reset_Handler)

_estack = ORIGIN(RAM) + LENGTH(RAM);
/* Region sizes for the RAM and flash report: the map below is the only place a
 * byte count for this part is written down, so the numbers the node publishes
 * cannot drift away from where the image actually lives. FLASH + CONFIG is the
 * whole 2 MiB array; the CONFIG sector holds DeviceSecrets and is not the
 * firmware's to use, which is why the two are separate regions. */
__flash_origin = ORIGIN(FLASH);
__flash_size = LENGTH(FLASH);
__ram_size = LENGTH(RAM);
__ccmram_size = LENGTH(CCMRAM);

MEMORY
{
  FLASH  (rx)  : ORIGIN = 0x08000000, LENGTH = 1920K
  CONFIG (r)   : ORIGIN = 0x081E0000, LENGTH = 128K
  RAM    (rw)  : ORIGIN = 0x24000000, LENGTH = 512K
  CCMRAM (rw)  : ORIGIN = 0x20000000, LENGTH = 128K
}

_config_flash_start = ORIGIN(CONFIG);
_config_flash_size  = LENGTH(CONFIG);

SECTIONS
{
  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } > FLASH

  .text :
  {
    . = ALIGN(4);
    *(.text)
    *(.text*)
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
  } > FLASH

  .init_array :
  {
    . = ALIGN(4);
    __ctors_start__ = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    __ctors_end__ = .;
    . = ALIGN(4);
  } > FLASH

  .ARM.extab :
  {
    *(.ARM.extab* .gnu.linkonce.armextab.*)
  } > FLASH

  .ARM.exidx :
  {
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
  } > FLASH

  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data)
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } > RAM AT > FLASH

  _sidata = LOADADDR(.data);

  /* DTCM is CPU-only, the same role CCMRAM has on the F407. DMA buffers stay
   * in AXI SRAM below. */
  .ccmram (NOLOAD) :
  {
    . = ALIGN(4);
    _sccmram = .;
    *(.ccmram)
    *(.ccmram*)
    *(.bss.memp_memory_*)
    *(.bss.memp_tab_*)
    . = ALIGN(4);
    _eccmram = .;
  } > CCMRAM

  .bss (NOLOAD) :
  {
    . = ALIGN(4);
    _sbss = .;
    *(.bss)
    *(.bss*)
    *(.dma_bss)
    *(.dma_bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
  } > RAM

  ._user_heap_stack (NOLOAD) :
  {
    . = ALIGN(8);
    PROVIDE(end = .);
    PROVIDE(_end = .);
    . = . + 0x2000;
    PROVIDE(__heap_end = .);
    . = . + 0x800;
    . = ALIGN(8);
    /* Everything above this point belongs to no owner: the main/ISR stack grows
     * down from _estack and the rest is spare. board_free_dram() measures against
     * it, so the number in the telemetry frame comes from the map, not a guess. */
    PROVIDE(__spare_base = .);
  } > RAM

  /DISCARD/ :
  {
    *(.comment)
    *(.note.GNU-stack)
  }
}
