/* Boot stub, layout "sd" (src/stub.c, src/banks.h; Pro Micro "sd" build: the SoftDevice area is left alone): at 0x27000, above
   the largest S1xx SoftDevice that fits (S140 7.x ends there). A smaller one jumps to its own end, where the installer
   puts a copy of the stub's vector table (src/common/slimevr_flash.hpp, AddSoftDeviceJump).
   Its payload (bank A's image, packed) goes in bank B's place, not beside it: the 40 KB below bank A ran out. A first
   install has nothing in bank B, and the first update overwrites the payload; the stub then finds no payload (its
   magic gone) and boots the newest bank as always. Both "sd" boards install from UF2, which writes any address. */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x00027000, LENGTH = 0x00030000 - 0x00027000
  PAYLOAD (r) : ORIGIN = 0x0008E000, LENGTH = 0x000EC000 - 0x0008E000   /* bank B */
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x3E000
}
ENTRY(stub_main)
SECTIONS
{
  .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
  .text : { *(.text*) *(.rodata*) } > FLASH
  .payload : { KEEP(*(.payload)) } > PAYLOAD
  /DISCARD/ : { *(.data*) *(.bss*) *(.ARM.*) }
  __stack_top = ORIGIN(RAM) + LENGTH(RAM);
}
