/** @file
  Bit-bang SPI panel driver for the ST7789 240x320 RGB565 panel.
**/

#ifndef SPIPANEL_H_
#define SPIPANEL_H_

#include <Uefi.h>

EFI_STATUS
SpiPanelInit (
  VOID
  );

/** Push the whole RAM framebuffer to the panel. */
VOID
SpiPanelFlushNow (
  VOID
  );

VOID
SpiPanelMarkDirty (
  VOID
  );

BOOLEAN
SpiPanelIsDirty (
  VOID
  );

BOOLEAN
SpiPanelIsTxBusy (
  VOID
  );

/** Sequence number of the last completed frame (for log correlation). */
UINT32
SpiPanelGetFlushSeq (
  VOID
  );

/** Push the framebuffer if it is dirty and no transfer is in flight. */
BOOLEAN
SpiPanelFlushIfDirty (
  VOID
  );

VOID *
SpiPanelGetBuffer (
  VOID
  );

VOID
SpiPanelDrawTestPattern (
  VOID
  );

VOID
SpiPanelFillColour (
  IN UINT16  Colour
  );

#endif