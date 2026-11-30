/* Valve Index HMD radio without a SoftDevice, nRF52840: the same image as app_idx.ld, linked where
   Valve's bootloader starts the application when no SoftDevice is in flash (some headsets' second,
   non-Bluetooth radio ships that way: the bootloader reports its application at 0x1000).
     MBR                0x000000-0x000FFF  (forwards interrupts to 0x1000)
     app (this image)   0x001000-0x0DEFFF
     pairing table      0x0DF000           (as app_idx.ld)
     bootloader         0x0E0000-0x0FFFFF  (Valve serial-DFU bootloader + settings, untouched) */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x00001000, LENGTH = 0x000DF000 - 0x00001000
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x0003E000
}
INCLUDE "nrf_common.ld"
